/*
 * \brief  Müesli's storage as one Block session: the extents of the one
 *         extent header in Android's userdata
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * The block adapter of Müesli's storage. It takes one
 * Block session to a partition (from part_block) and serves the Block
 * session 'store' on top of it:
 *
 *   + config | partition: userdata
 *     + report | partitions: yes
 *     + policy | label_prefix: chacheli | writeable: no
 *     + default-policy | writeable: yes
 *
 * 'partition' is the label of the session to the partition. It is
 * scanned for the extent header (include/mueslios/extent_header.h): one
 * block at every 2 MiB, all of the partition. Exactly one valid header
 * must be there; none or more than one, and 'store' is not served (the
 * log names the blocks). 'store' is then the header's extents without the
 * header area, so the header can never be written through it.
 *
 * Two modes, told apart by the header alone: 'file', the reservation file
 * of dual boot, and 'whole', Müesli only, a header at block 0 with one
 * extent over all of the partition.
 *
 * Every request is mapped onto the extents and split where an extent
 * ends; no request reaches a block outside them. One client at a time,
 * as part_block grants one session per partition. TRIM is acknowledged
 * without effect, SYNC goes to the partition.
 *
 * The report 'partitions' has part_block's form, with the one entry
 * 'store' if it is served:
 *
 *   partitions | type: extents | device_blocks: 27262976
 *   + partition | number: 1 | name: store | start: 0 | length: 10485248
 *     | block_size: 4096 | mode: file | header: 1048576 | generation: 3
 *
 * and 'state: missing' with a 'reason' on the top node if not.
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <base/attached_ram_dataspace.h>
#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <block/request_stream.h>
#include <block_session/connection.h>
#include <os/reporter.h>
#include <os/session_policy.h>
#include <root/root.h>

/* MüesliOS includes */
#include <mueslios/extent_header.h>

namespace Extent_block {

	using namespace Genode;

	namespace Eh = Mueslios::Extent_header;

	struct Job;
	struct Slot;
	struct Main;

	using Backend = Block::Connection<Job>;
}


/**
 * A client request in progress, acknowledged once all its jobs completed
 */
struct Extent_block::Slot
{
	bool           used        = false;
	Block::Request request     { };
	unsigned       outstanding = 0;
	bool           success     = true;
};


struct Extent_block::Job : Backend::Job
{
	Slot *slot;   /* nullptr: no client (scan, or the client left) */
	char *buf;    /* data of the job, nullptr once the client left */
	bool  done = false;
	bool  ok   = false;

	Job(Backend &backend, Block::Operation op, Slot *slot, char *buf)
	: Backend::Job(backend, op), slot(slot), buf(buf) { }

	Job(Job const &) = delete;
	Job &operator = (Job const &) = delete;
};


struct Extent_block::Main : Rpc_object<Typed_root<Block::Session>>
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	using Name = String<64>;

	Name const _partition = _config.node().attribute_value("partition", Name());

	/*
	 * The partition
	 */

	enum : size_t { BACKEND_TX = 1024*1024 };

	Allocator_avl _tx_alloc { &_heap };

	Backend _backend { _env, &_tx_alloc, BACKEND_TX, _partition.string() };

	Block::Session::Info const _device = _backend.info();

	enum : unsigned { MAX_JOBS = 64, MAX_SLOTS = 16 };

	/* jobs of the client, of the scan, and of a client that left */
	Constructible<Job> _jobs[MAX_JOBS] { };

	unsigned _in_flight = 0;

	void _for_each_job(auto const &fn)
	{
		for (Constructible<Job> &job : _jobs)
			if (job.constructed())
				fn(job);
	}

	/*
	 * The served device in the order of the extents, without the header
	 * area
	 */
	struct Piece
	{
		uint64_t first;     /* block of the served device */
		uint64_t start;     /* block of the partition */
		uint64_t length;
	};

	Piece   *_pieces     = nullptr;
	unsigned _num_pieces = 0;
	uint64_t _blocks     = 0;   /* of the served device */

	Eh::Header _header { };

	/* Müesli only: the header at block 0, one extent over the partition */
	bool _whole() const
	{
		return _header.self == 0 && _header.count == 1
		    && _header.file_blocks == _device.block_count;
	}

	/* the scan drives the backend itself, '_handle_io' leaves it alone */
	bool _scanning = true;

	using Reason = String<128>;

	Reason _missing { };

	/*
	 * The client
	 */

	Slot _slots[MAX_SLOTS] { };

	Expanding_reporter _reporter { _env, "partitions", "partitions" };

	void _handle_io();

	Io_signal_handler<Main> _io_handler { _env.ep(), *this, &Main::_handle_io };

	Signal_handler<Main> _request_handler { _env.ep(), *this, &Main::_handle_io };

	/*
	 * Update_jobs_policy of the backend
	 */

	void produce_write_content(Job &job, off_t offset, char *dst, size_t length)
	{
		if (job.buf) memcpy(dst, job.buf + offset, length);
		else         for (size_t i = 0; i < length; i++) dst[i] = 0;
	}

	void consume_read_result(Job &job, off_t offset, char const *src, size_t length)
	{
		if (job.buf) memcpy(job.buf + offset, src, length);
	}

	void completed(Job &job, bool success)
	{
		job.done = true;
		job.ok   = success;
	}

	/**
	 * Drive the backend, account and free the completed jobs
	 */
	void _update_backend()
	{
		_backend.update_jobs(*this);

		_for_each_job([&] (Constructible<Job> &job) {
			if (!job->done)
				return;
			if (job->slot) {
				job->slot->success &= job->ok;
				job->slot->outstanding--;
			}
			_in_flight--;
			job.destruct();
		});
	}

	/**
	 * New job, the caller made sure that one is free ('_in_flight')
	 */
	Constructible<Job> &_submit(Block::Operation op, Slot *slot, char *buf)
	{
		for (Constructible<Job> &job : _jobs)
			if (!job.constructed()) {
				job.construct(_backend, op, slot, buf);
				_in_flight++;
				return job;
			}
		error("no free job");
		sleep_forever();
	}

	/**
	 * Block 'n' of the device read synchronously into 'dst'
	 */
	bool _read_sync(uint64_t block, size_t count, char *dst)
	{
		Constructible<Job> &job = _submit({ .type         = Block::Operation::Type::READ,
		                                    .block_number = block,
		                                    .count        = count }, nullptr, dst);
		bool ok = false;
		for (;;) {
			_backend.update_jobs(*this);
			if (job->done) { ok = job->ok; break; }
			_env.ep().wait_and_dispatch_one_io_signal();
		}
		_in_flight--;
		job.destruct();
		return ok;
	}

	void _scan();
	bool _with_list(uint64_t block, Eh::Header const &, auto const &fn);
	bool _valid(uint64_t block, Eh::Header const &);
	void _take(uint64_t block, Eh::Header const &);
	void _report();

	/**
	 * Index of the piece that holds block 'b' of the served device
	 */
	unsigned _piece_of(uint64_t b) const
	{
		unsigned lo = 0, hi = _num_pieces;
		while (hi - lo > 1) {
			unsigned const mid = (lo + hi)/2;
			if (_pieces[mid].first <= b) lo = mid; else hi = mid;
		}
		return lo;
	}

	using Response = Block::Request_stream::Response;

	Response _accept(Block::Request const &, char *payload);

	struct Session_component : Rpc_object<Block::Session>,
	                           private Block::Request_stream
	{
		Main &_main;

		using Block::Request_stream::with_requests;
		using Block::Request_stream::with_content;
		using Block::Request_stream::try_acknowledge;
		using Block::Request_stream::wakeup_client_if_needed;

		Session_component(Main &main, Dataspace_capability ds,
		                  Block::Session::Info info, Block::Constrained_view view)
		:
			Request_stream(main._env.rm(), ds, main._env.ep(), main._request_handler,
			               info, view),
			_main(main)
		{
			_main._env.ep().manage(*this);
		}

		~Session_component() { _main._env.ep().dissolve(*this); }

		Info info() const override { return Request_stream::info(); }

		Capability<Tx> tx_cap() override { return Request_stream::tx_cap(); }

		/**
		 * \return  true if a request was taken or acknowledged
		 */
		bool process()
		{
			bool progress = false;

			with_requests([&] (Block::Request request) {
				Response response = Response::RETRY;
				if (Block::Operation::has_payload(request.operation.type))
					with_content(request, [&] (void *ptr, size_t) {
						response = _main._accept(request, (char *)ptr); });
				else
					response = _main._accept(request, nullptr);

				if (response != Response::RETRY)
					progress = true;
				return response;
			});

			try_acknowledge([&] (Block::Request_stream::Ack &ack) {
				for (Slot &slot : _main._slots) {
					if (!slot.used || slot.outstanding)
						continue;
					slot.request.success = slot.success;
					ack.submit(slot.request);
					slot.used = false;
					progress  = true;
					return;
				}
			});

			wakeup_client_if_needed();
			return progress;
		}
	};

	/*
	 * Root interface
	 */

	Constructible<Attached_ram_dataspace> _client_ds { };
	Constructible<Session_component>      _client    { };

	Root::Result session(Root::Session_args const &, Affinity const &) override;

	void upgrade(Capability<Session>, Root::Upgrade_args const &) override { }

	void close(Capability<Session>) override;

	Main(Env &env);

	Main(Main const &) = delete;
	Main &operator = (Main const &) = delete;
};


Extent_block::Main::Response
Extent_block::Main::_accept(Block::Request const &request, char *payload)
{
	using Type = Block::Operation::Type;

	Slot *slot = nullptr;
	for (Slot &s : _slots)
		if (!s.used) { slot = &s; break; }

	Block::Operation const op = request.operation;

	bool const payload_op = (op.type == Type::READ || op.type == Type::WRITE);

	/* checked by the request stream against the served size, again here */
	bool const in_range = op.count && op.block_number < _blocks
	                   && op.count <= _blocks - op.block_number;

	/* jobs of the request: one per extent it touches */
	unsigned pieces = 1;
	if (payload_op && in_range) {
		pieces = 0;
		uint64_t const end = op.block_number + op.count;
		for (unsigned i = _piece_of(op.block_number);
		     i < _num_pieces && _pieces[i].first < end && pieces <= MAX_JOBS; i++)
			pieces++;
	}

	/* a request that does not fit in at once waits */
	if (!slot || (pieces <= MAX_JOBS && _in_flight + pieces > MAX_JOBS))
		return Response::RETRY;

	*slot = Slot { .used = true, .request = request, .outstanding = 0, .success = true };

	if (payload_op && (!in_range || pieces > MAX_JOBS)) {
		if (in_range)
			error("request ", op, " touches more than ", unsigned(MAX_JOBS),
			      " extents, refused");
		slot->success = false;
		return Response::ACCEPTED;
	}

	switch (op.type) {

	case Type::TRIM:
		return Response::ACCEPTED;

	case Type::SYNC:
		slot->outstanding = 1;
		_submit({ .type = Type::SYNC, .block_number = 0, .count = 0 }, slot, nullptr);
		return Response::ACCEPTED;

	case Type::READ:
	case Type::WRITE:
		break;

	default:
		slot->success = false;
		return Response::ACCEPTED;
	}

	size_t const bs = _device.block_size;

	/* pieces up to the end of an extent */
	uint64_t b    = op.block_number;
	uint64_t left = op.count;
	for (unsigned i = _piece_of(b); left && i < _num_pieces; i++) {
		Piece const &p = _pieces[i];
		uint64_t const off = b - p.first;
		uint64_t const n   = min(left, p.length - off);
		uint64_t const at  = p.start + off;

		/* never past the extent or the partition */
		if (off >= p.length || at + n > p.start + p.length
		 || at + n > _device.block_count) {
			error("request ", op, " maps outside the extents, refused");
			slot->success = false;
			break;
		}

		slot->outstanding++;
		_submit({ .type = op.type, .block_number = at, .count = size_t(n) },
		        slot, payload + (b - op.block_number)*bs);
		b    += n;
		left -= n;
	}

	if (left)
		slot->success = false;

	return Response::ACCEPTED;
}


void Extent_block::Main::_handle_io()
{
	if (_scanning)
		return;

	for (bool progress = true; progress; ) {
		progress = false;
		_update_backend();
		if (_client.constructed())
			progress |= _client->process();
		progress |= _backend.update_jobs(*this);
	}
	_update_backend();
}


Extent_block::Main::Root::Result
Extent_block::Main::session(Root::Session_args const &args, Affinity const &)
{
	if (!_num_pieces)
		return Session_error::DENIED;

	if (_client.constructed()) {
		warning("denied '", label_from_args(args.string()), "': store in use");
		return Session_error::DENIED;
	}

	size_t const tx_buf_size = Arg_string::find_arg(args.string(),
	                                                "tx_buf_size").aligned_size();
	if (tx_buf_size > ram_quota_from_args(args.string()).value)
		return Session_error::INSUFFICIENT_RAM;

	_config.update();

	return with_matching_policy(label_from_args(args.string()), _config.node(),

		[&] (Node const &policy) -> Root::Result {

			Block::Constrained_view view =
				Block::Constrained_view::from_args(args.string());
			view.writeable = view.writeable && policy.attribute_value("writeable", false);

			Block::Session::Info const info {
				.block_size  = _device.block_size,
				.block_count = _blocks,
				.align_log2  = log2(_device.block_size, 0u),
				.writeable   = _device.writeable };

			_client_ds.construct(_env.ram(), _env.rm(), tx_buf_size);
			_client.construct(*this, _client_ds->cap(), info, view);
			return { _client->cap() };
		},
		[&] () -> Root::Result { return Session_error::DENIED; });
}


void Extent_block::Main::close(Capability<Session> cap)
{
	if (!_client.constructed() || !(_client->cap() == cap))
		return;

	/* jobs not yet submitted are dropped, the others finish without data */
	_for_each_job([&] (Constructible<Job> &job) {
		if (!job->slot)
			return;
		if (job->pending()) {
			_in_flight--;
			job.destruct();
			return;
		}
		job->slot = nullptr;
		job->buf  = nullptr;
	});

	for (Slot &slot : _slots)
		slot = Slot { };

	_client.destruct();
	_client_ds.destruct();
}


/**
 * Call 'fn' with the extent list of the header at 'block', if readable
 */
bool Extent_block::Main::_with_list(uint64_t block, Eh::Header const &h,
                                    auto const &fn)
{
	size_t const n     = Eh::list_blocks(h);
	size_t const bytes = n*Eh::BLOCK_SIZE;

	char *list = (char *)_heap.alloc(bytes);
	bool const ok = _read_sync(block + 1, n, list);
	if (ok)
		fn((uint8_t const *)list);
	_heap.free(list, bytes);
	return ok;
}


bool Extent_block::Main::_valid(uint64_t block, Eh::Header const &h)
{
	uint32_t *order = (uint32_t *)_heap.alloc(h.count*sizeof(uint32_t));

	char const *reason = "extent list not readable";
	_with_list(block, h, [&] (uint8_t const *list) {
		reason = Eh::check_list(h, list, _device.block_count, order); });

	_heap.free(order, h.count*sizeof(uint32_t));

	if (reason)
		warning("header at block ", block, " not valid: ", reason);
	return !reason;
}


/**
 * Serve the file of the valid header at 'block': without its header area
 */
void Extent_block::Main::_take(uint64_t block, Eh::Header const &h)
{
	_pieces = (Piece *)_heap.alloc(h.count*sizeof(Piece));

	bool const ok = _with_list(block, h, [&] (uint8_t const *list) {
		uint64_t file = 0;
		for (uint32_t i = 0; i < h.count; i++) {
			Eh::Extent const e = Eh::extent_from_list(list, i);
			uint64_t const skip = (file < Eh::AREA_BLOCKS)
			                    ? min(e.length, Eh::AREA_BLOCKS - file) : 0;
			if (e.length > skip)
				_pieces[_num_pieces++] = Piece { .first  = file + skip - Eh::AREA_BLOCKS,
				                                 .start  = e.start + skip,
				                                 .length = e.length - skip };
			file += e.length;
		}
	});

	if (!ok) {
		_heap.free(_pieces, h.count*sizeof(Piece));
		_pieces     = nullptr;
		_num_pieces = 0;
		_missing    = "extent list not readable";
		return;
	}
	_blocks = h.file_blocks - Eh::AREA_BLOCKS;
	_header = h;
}


/**
 * Find the one valid extent header of the partition
 */
void Extent_block::Main::_scan()
{
	if (_device.block_size != Eh::BLOCK_SIZE) {
		_missing = Reason("block size ", _device.block_size, ", not ", size_t(Eh::BLOCK_SIZE));
		return;
	}

	uint64_t const steps = _device.block_count/Eh::AREA_BLOCKS;

	enum : unsigned { PARALLEL = 32 };
	static char bufs[PARALLEL][Eh::BLOCK_SIZE];
	Constructible<Job> *job[PARALLEL] { };

	struct Found { uint64_t block; Eh::Header header; };
	enum : unsigned { MAX_FOUND = 8 };
	Found    found[MAX_FOUND] { };
	unsigned num_found = 0, valid = 0;

	uint64_t next = 0;
	for (;;) {
		bool busy = false;
		for (unsigned k = 0; k < PARALLEL; k++) {

			if (job[k] && (*job[k])->done) {
				uint64_t const block = (*job[k])->operation().block_number;
				Eh::Header h { };
				if (!(*job[k])->ok)
					warning("scan: block ", block, " not readable");
				else if (Eh::header_from_block((uint8_t const *)bufs[k], h)) {
					if (h.self != block)
						warning("scan: header at block ", block, " names block ",
						        h.self, ", ignored");
					else if (num_found < MAX_FOUND)
						found[num_found++] = { block, h };
					else
						num_found++;
				}
				_in_flight--;
				job[k]->destruct();
				job[k] = nullptr;
			}

			if (!job[k] && next < steps) {
				job[k] = &_submit({ .type         = Block::Operation::Type::READ,
				                    .block_number = next*Eh::AREA_BLOCKS,
				                    .count        = 1 }, nullptr, bufs[k]);
				next++;
			}
			busy |= (job[k] != nullptr);
		}
		if (!busy)
			break;
		if (!_backend.update_jobs(*this))
			_env.ep().wait_and_dispatch_one_io_signal();
	}

	log("scan: ", steps, " blocks read, ", num_found, " header(s)");

	if (num_found > MAX_FOUND) {
		_missing = Reason(num_found, " headers");
		return;
	}

	/* check the extent lists, more than one valid: none is taken */
	unsigned valid_index[MAX_FOUND] { };
	for (unsigned i = 0; i < num_found; i++)
		if (_valid(found[i].block, found[i].header))
			valid_index[valid++] = i;

	if (valid == 1) {
		Found const &f = found[valid_index[0]];
		_take(f.block, f.header);
		if (_num_pieces)
			log("store: ", _whole() ? "whole" : "file", ", header at block ", f.block, ", generation ",
			    _header.generation, ", ", _header.count, " extents, ",
			    _blocks, " blocks");
		return;
	}

	if (valid == 0)
		_missing = num_found ? Reason("no valid header") : Reason("no header");
	else {
		for (unsigned i = 0; i < valid; i++)
			error("valid header at block ", found[valid_index[i]].block);
		_missing = Reason(valid, " valid headers");
	}
}


void Extent_block::Main::_report()
{
	_reporter.generate([&] (Generator &g) {
		g.attribute("type", "extents");
		g.attribute("device_blocks", _device.block_count);
		if (!_num_pieces) {
			g.attribute("state", "missing");
			g.attribute("reason", _missing);
			return;
		}
		g.node("partition", [&] {
			g.attribute("number",     1);
			g.attribute("name",       "store");
			g.attribute("start",      0);
			g.attribute("length",     _blocks);
			g.attribute("block_size", _device.block_size);
			g.attribute("mode",       _whole() ? "whole" : "file");
			g.attribute("header",     _header.self);
			g.attribute("generation", _header.generation);
		});
	});
}


Extent_block::Main::Main(Env &env) : _env(env)
{
	_backend.sigh(_io_handler);

	_scan();

	_scanning = false;

	if (!_num_pieces)
		warning("store: not served (", _missing, ")");

	_report();

	_env.parent().announce(_env.ep().manage(*this));
}


void Component::construct(Genode::Env &env)
{
	static Extent_block::Main main(env);
}
