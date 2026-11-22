/*
 * \brief  Block service for the logical partitions of an Android "super"
 * \author Ivan Loskutov
 * \date   2026-10-27
 *
 * Reads the logical-partition metadata of super (include/mueslios/
 * lp_metadata.h) through its own Block session and serves each logical
 * partition by name, read-only. Like part_block, it does not move a block
 * itself: a client's session is forwarded to the parent with a constrained
 * view ('offset', 'num_blocks', 'writeable=no') of the device, so the
 * route of super_block's Block sessions must lead to the driver of the
 * whole device, and 'super_start' / 'super_length' (device blocks, the
 * 'start' and 'length' of super in part_block's partitions report) say
 * where super is.
 *
 *   + config | super_start: 300000 | super_length: 2200000 | slot: 0
 *     + report | partitions: yes
 *     + policy | label: vendor_fs -> | partition: vendor_a
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <base/service.h>
#include <block_session/block_session.h>
#include <os/reporter.h>
#include <os/session_policy.h>
#include <parent/parent.h>

/* part_block's synchronous read */
#include <block.h>

#include <mueslios/lp_metadata.h>

namespace Block { class Main; }

namespace Lp = Mueslios::Lp;


class Block::Main
{
	private:

		Main(Main const &);
		Main &operator = (Main const &);

		Env &_env;

		Attached_rom_dataspace _config           { _env, "config" };
		Attached_rom_dataspace _session_requests { _env, "session_requests" };

		Heap _heap { _env.ram(), _env.rm() };

		Constructible<Expanding_reporter> _reporter { };

		struct Sync_read_handler : Sync_read::Handler
		{
			Env &_env;

			Allocator_avl    _block_alloc;
			Block_connection _block;

			Io_signal_handler<Sync_read_handler> _io_sigh;

			void _dummy_handle() { }

			Sync_read_handler(Env &env, Heap &heap)
			:
				_env         { env },
				_block_alloc { &heap },
				_block       { env, &_block_alloc, 64u << 10, "metadata" },
				_io_sigh     { env.ep(), *this, &Sync_read_handler::_dummy_handle }
			{
				_block.sigh(_io_sigh);
			}

			Session::Info info() const { return _block.info(); }

			Block_connection & connection() override { return _block; }

			void block_for_io() override {
				_env.ep().wait_and_dispatch_one_io_signal(); }
		};

		using Name = String<Lp::NAME_LEN + 1>;

		static constexpr unsigned MAX_PARTITIONS = 128u;

		struct Partition
		{
			Name     name;
			Lp::u32  attributes;
			Lp::View view;           /* bytes, relative to super */
			Lp::Servable servable;
		};

		uint64_t const _super_start  = _config.node().attribute_value("super_start",  0ULL);
		uint64_t const _super_length = _config.node().attribute_value("super_length", 0ULL);
		unsigned const _slot         = _config.node().attribute_value("slot", 0U);

		size_t    _block_size = 0;
		Partition _partitions[MAX_PARTITIONS] { };
		unsigned  _count = 0;

		using Error_string = String<96>;
		Error_string _error { };

		/**
		 * Copy 'len' bytes at byte 'offset' of super to 'dst'
		 *
		 * One block per read: part_block's Sync_read keeps only the last
		 * piece of a read that the connection delivers in several (e.g.
		 * 32 KiB from the UFS driver)
		 */
		bool _read(Sync_read_handler &handler, uint64_t offset, uint8_t *dst,
		           size_t len)
		{
			size_t const bs = _block_size;

			while (len) {
				uint64_t const first = offset / bs;
				size_t   const skip  = size_t(offset % bs);
				size_t   const want  = min(len, bs - skip);
				size_t   const count = 1;

				Sync_read read(handler, _heap, _super_start + first, count);
				if (!read.success() || read.buffer().num_bytes < skip + want)
					return false;

				memcpy(dst, read.buffer().start + skip, want);
				dst += want; offset += want; len -= want;
			}
			return true;
		}

		void _parse()
		{
			Sync_read_handler handler(_env, _heap);
			_block_size = handler.info().block_size;

			if (!_super_length) {
				_error = "config lacks 'super_length'";
				return;
			}

			uint8_t *geo_buf = (uint8_t *)_heap.alloc(Lp::GEOMETRY_SIZE);
			Lp::Geometry geo;
			Lp::Error    e = Lp::Error::NONE;
			if (!_read(handler, Lp::GEOMETRY_OFFSET, geo_buf, Lp::GEOMETRY_SIZE))
				_error = "read error (geometry)";
			else
				e = geo.parse(geo_buf, Lp::GEOMETRY_SIZE);
			_heap.free(geo_buf, Lp::GEOMETRY_SIZE);

			if (_error.length() > 1) return;
			if (e != Lp::Error::NONE) { _error = Lp::string(e); return; }

			if (_slot >= geo.metadata_slot_count) {
				_error = Error_string("slot ", _slot, " beyond the ",
				                      geo.metadata_slot_count, " metadata slots");
				return;
			}

			size_t const len = geo.metadata_max_size;
			uint8_t *md_buf = (uint8_t *)_heap.alloc(len);
			if (!_read(handler, geo.slot_offset(_slot), md_buf, len)) {
				_error = "read error (metadata)";
				_heap.free(md_buf, len);
				return;
			}

			Lp::Metadata md;
			e = md.parse(md_buf, len);
			if (e != Lp::Error::NONE) {
				_error = Lp::string(e);
				_heap.free(md_buf, len);
				return;
			}

			uint64_t const super_bytes = _super_length*_block_size;

			md.for_each_partition([&] (Lp::Partition const &p) {
				if (_count == MAX_PARTITIONS) {
					warning("more than ", MAX_PARTITIONS, " partitions, '",
					        Cstring(p.name), "' left out");
					return;
				}
				Partition &part = _partitions[_count++];
				part.name       = Name(Cstring(p.name));
				part.attributes = p.attributes;
				part.servable   = md.servable(p, _block_size, part.view);

				/* a range beyond super is never served */
				if (part.servable == Lp::Servable::YES
				 && part.view.offset + part.view.size > super_bytes)
					part.servable = Lp::Servable::OTHER_DEVICE;
			});

			_heap.free(md_buf, len);
		}

		void _report()
		{
			bool report = false;
			_config.node().with_optional_sub_node("report", [&] (Node const &node) {
				report = node.attribute_value("partitions", false); });

			if (!report) return;

			_reporter.construct(_env, "partitions", "partitions");
			_reporter->generate([&] (Generator &g) {
				g.attribute("type", "super");
				g.attribute("slot", _slot);
				if (_error.length() > 1) {
					g.attribute("error", _error);
					return;
				}
				g.tabular([&] {
					for (unsigned i = 0; i < _count; i++) {
						Partition const &p = _partitions[i];
						g.node("partition", [&] {
							g.attribute("name", p.name);
							g.attribute("attributes", String<16>(Hex(p.attributes)));
							if (p.servable == Lp::Servable::YES) {
								g.attribute("start",  _super_start + p.view.offset/_block_size);
								g.attribute("length", p.view.size/_block_size);
								g.attribute("block_size", _block_size);
							} else
								g.attribute("not_served", Lp::string(p.servable));
						});
					}
				});
			});
		}

		/* index of the served partition named by 'policy', or -1 */
		long _partition(Node const &policy) const
		{
			Name const name = policy.attribute_value("partition", Name());
			for (unsigned i = 0; i < _count; i++)
				if (_partitions[i].name == name
				 && _partitions[i].servable == Lp::Servable::YES)
					return long(i);
			return -1L;
		}

		struct Forwarded_session : Parent::Server
		{
			Parent::Client _parent_client { };

			Id_space<Parent::Client>::Element client_id;
			Id_space<Parent::Server>::Element server_id;

			long const partition;

			Forwarded_session(Id_space<Parent::Client> &client_space,
			                  Id_space<Parent::Server> &server_space,
			                  Parent::Server::Id server_id, long partition)
			:
				client_id { _parent_client, client_space },
				server_id { *this, server_space, server_id },
				partition { partition }
			{ }
		};

		/* one session per partition, as part_block */
		Constructible<Forwarded_session> _sessions[MAX_PARTITIONS] { };

		Id_space<Parent::Server> _server_id_space { };

		using Request_result = Env::Session_result;

		Request_result _request_session(Parent::Client::Id  const &id,
		                                Session_state::Args const &args,
		                                Affinity            const  affinity,
		                                long                const  partition)
		{
			size_t const tx_buf_size =
				Arg_string::find_arg(args.string(), "tx_buf_size").ulong_value(0);

			Ram_quota const ram_quota = ram_quota_from_args(args.string());
			if (!tx_buf_size || tx_buf_size > ram_quota.value)
				return Session_error::INSUFFICIENT_RAM;

			Cap_quota const cap_quota = cap_quota_from_args(args.string());
			if (Session::CAP_QUOTA > cap_quota.value)
				return Session_error::INSUFFICIENT_CAPS;

			Partition const &p = _partitions[partition];

			char argbuf[Parent::Session_args::MAX_SIZE];
			copy_cstring(argbuf, args.string(), sizeof(argbuf));

			Arg_string::set_arg(argbuf, sizeof(argbuf), "offset",
			                    _super_start + p.view.offset/_block_size);
			Arg_string::set_arg(argbuf, sizeof(argbuf), "num_blocks",
			                    p.view.size/_block_size);
			Arg_string::set_arg(argbuf, sizeof(argbuf), "writeable", false);

			return _env.try_session(Block::Session::service_name(), id, argbuf, affinity);
		}

		void _handle_session_request(Node const &request);

		void _handle_session_requests()
		{
			_session_requests.update();
			_session_requests.node().for_each_sub_node([&] (Node const &request) {
				_handle_session_request(request); });
		}

		Signal_handler<Main> _session_request_handler {
			_env.ep(), *this, &Main::_handle_session_requests };

	public:

		Main(Env &env) : _env(env)
		{
			_parse();
			if (_error.length() > 1)
				error("super: ", _error);
			else
				for (unsigned i = 0; i < _count; i++)
					log("super: ", _partitions[i].name, ": ",
					    Cstring(Lp::string(_partitions[i].servable)));
			_report();

			_session_requests.sigh(_session_request_handler);
			_env.parent().announce("Block");
			_handle_session_requests();
		}
};


void Block::Main::_handle_session_request(Node const &request)
{
	if (!request.has_attribute("id"))
		return;

	Parent::Server::Id const server_id { request.attribute_value("id", 0UL) };

	auto deny = [&] {
		_env.parent().session_response(server_id, Parent::Session_response::DENIED); };

	if (request.has_type("create")) {
		request.with_sub_node("args", [&] (Node const &node) {

			Session_state::Args const args { Node::Quoted_content(node) };
			Affinity const affinity = Affinity::from_node(request);
			Session_label const label = label_from_args(args.string());

			with_matching_policy(label, _config.node(),
				[&] (Node const &policy) {
					long const partition = _partition(policy);
					if (partition < 0 || _sessions[partition].constructed()) {
						error("'", label, "': partition ",
						      policy.attribute_value("partition", Name()),
						      partition < 0 ? " not served" : " already in use");
						deny();
						return;
					}

					_sessions[partition].construct(_env.id_space(),
					                               _server_id_space, server_id,
					                               partition);

					_request_session(_sessions[partition]->client_id.id(), args,
					                 affinity, partition).with_result(
						[&] (Genode::Session_capability cap) {
							_env.parent().deliver_session_cap(server_id, cap); },
						[&] (Session_error err) {
							_sessions[partition].destruct();
							using SR = Parent::Session_response;
							_env.parent().session_response(server_id,
								err == Session_error::INSUFFICIENT_RAM  ? SR::INSUFFICIENT_RAM  :
								err == Session_error::INSUFFICIENT_CAPS ? SR::INSUFFICIENT_CAPS :
								                                          SR::DENIED);
						});
				},
				[&] {
					error("no policy defined for '", label, "'");
					deny();
				});
		}, [] { });
	}
	else if (request.has_type("upgrade")) {

		size_t const ram_quota = request.attribute_value("ram_quota", 0UL);
		size_t const cap_quota = request.attribute_value("cap_quota", 0UL);

		_server_id_space.apply<Forwarded_session>(server_id,
			[&] (Forwarded_session &session) {
				String<64> const args("ram_quota=", ram_quota, ", "
				                      "cap_quota=", cap_quota);
				_env.upgrade(session.client_id.id(), args.string());
				_env.parent().session_response(server_id, Parent::Session_response::OK);
			});
	}
	else if (request.has_type("close")) {

		_server_id_space.apply<Forwarded_session>(server_id,
			[&] (Forwarded_session &session) {
				_env.close(session.client_id.id());
				long const partition = session.partition;
				_sessions[partition].destruct();
				_env.parent().session_response(server_id, Parent::Session_response::CLOSED);
			});
	}
}


void Component::construct(Genode::Env &env) { static Block::Main main(env); }
