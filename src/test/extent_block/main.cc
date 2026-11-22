/*
 * \brief  Test of extent_block: every block of the store written and read
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * Writes block n of its Block session with the pattern of
 * tool/extent_header ('store_block': n and a marker, repeated), in
 * requests of several sizes with several in flight, so that requests
 * cross the extents of the file; then reads all of it back and compares.
 * A request past the end must fail. The host checks afterwards that the
 * blocks landed at the file's place and nowhere else
 * ('extent_header verify').
 *
 *   + config | blocks: 0      all blocks of the session (default)
 *
 * Output: "test-extent_block: PASS (...)" or "... FAIL (...)".
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/allocator_avl.h>
#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <block_session/connection.h>

namespace Test {

	using namespace Genode;

	struct Job;
	struct Main;

	using Connection = Block::Connection<Job>;
}


struct Test::Job : Connection::Job
{
	using Connection::Job::Job;
};


struct Test::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	Allocator_avl _tx_alloc { &_heap };

	Connection _block { _env, &_tx_alloc, 1024*1024, "store" };

	Block::Session::Info const _info = _block.info();

	size_t const _bs = _info.block_size;

	uint64_t const _blocks = min(_config.node().attribute_value("blocks", uint64_t(0))
	                             ? _config.node().attribute_value("blocks", uint64_t(0))
	                             : _info.block_count, _info.block_count);

	Io_signal_handler<Main> _io { _env.ep(), *this, &Main::_handle_io };

	void _handle_io() { }

	enum : unsigned { PARALLEL = 8 };

	Constructible<Job> _jobs[PARALLEL] { };

	bool     _job_ok[PARALLEL] { };
	bool     _job_done[PARALLEL] { };
	uint64_t _mismatches = 0;

	/* the content of a failed read is passed on too, not compared */
	bool _compare = true;

	static constexpr uint64_t MARK = 0x73746f7265217e7eull;

	unsigned _index(Job const &job) const
	{
		for (unsigned i = 0; i < PARALLEL; i++)
			if (_jobs[i].constructed() && &*_jobs[i] == &job)
				return i;
		return 0;
	}

	/*
	 * Update_jobs_policy
	 */

	void produce_write_content(Job &job, off_t offset, char *dst, size_t length)
	{
		uint64_t const first = job.operation().block_number + offset/_bs;
		for (size_t i = 0; i < length/sizeof(uint64_t); i += 2) {
			uint64_t *p = (uint64_t *)dst + i;
			p[0] = first + (i*sizeof(uint64_t))/_bs;
			p[1] = MARK;
		}
	}

	void consume_read_result(Job &job, off_t offset, char const *src, size_t length)
	{
		if (!_compare)
			return;

		uint64_t const first = job.operation().block_number + offset/_bs;
		for (size_t i = 0; i < length/sizeof(uint64_t); i += 2) {
			uint64_t const *p = (uint64_t const *)src + i;
			uint64_t const n  = first + (i*sizeof(uint64_t))/_bs;
			if (p[0] != n || p[1] != MARK) {
				if (_mismatches < 5)
					error("block ", n, " reads ", Hex(p[0]), " ", Hex(p[1]));
				_mismatches++;
				return;
			}
		}
	}

	void completed(Job &job, bool success)
	{
		unsigned const i = _index(job);
		_job_ok[i]   = success;
		_job_done[i] = true;
	}

	/**
	 * Run 'type' over the blocks [0, _blocks), sizes cycling through
	 * 'SIZES', PARALLEL jobs in flight
	 *
	 * \return  number of failed jobs
	 */
	unsigned _pass(Block::Operation::Type type)
	{
		static size_t const SIZES[] = { 1, 7, 64, 200, 3, 129 };
		unsigned size_i = 0, failed = 0;
		uint64_t next = 0;

		for (;;) {
			bool busy = false;
			for (unsigned i = 0; i < PARALLEL; i++) {
				if (_jobs[i].constructed() && _job_done[i]) {
					if (!_job_ok[i]) {
						if (failed < 5)
							error(Block::Operation::type_name(type), " ",
							      _jobs[i]->operation(), " failed");
						failed++;
					}
					_jobs[i].destruct();
				}
				if (!_jobs[i].constructed() && next < _blocks) {
					size_t const n = size_t(min(uint64_t(SIZES[size_i++ % 6]), _blocks - next));
					_job_done[i] = false;
					_jobs[i].construct(_block, Block::Operation {
						.type = type, .block_number = next, .count = n });
					next += n;
				}
				busy |= _jobs[i].constructed();
			}
			if (!busy)
				return failed;
			if (!_block.update_jobs(*this))
				_env.ep().wait_and_dispatch_one_io_signal();
		}
	}

	/**
	 * \return  true if a read of the block past the end failed
	 */
	bool _past_end_refused()
	{
		_compare     = false;
		_job_done[0] = false;
		_jobs[0].construct(_block, Block::Operation {
			.type = Block::Operation::Type::READ,
			.block_number = _info.block_count, .count = 1 });
		while (!_job_done[0])
			if (!_block.update_jobs(*this))
				_env.ep().wait_and_dispatch_one_io_signal();
		_jobs[0].destruct();
		_compare = true;
		return !_job_ok[0];
	}

	Main(Env &env) : _env(env)
	{
		_block.sigh(_io);

		log("test-extent_block: ", _info.block_count, " blocks of ", _bs,
		    " bytes, ", _info.writeable ? "writeable" : "read-only",
		    ", testing ", _blocks);

		if (!_info.writeable || _bs % 16) {
			log("test-extent_block: FAIL (store not writeable)");
			return;
		}

		unsigned const write_failed = _pass(Block::Operation::Type::WRITE);
		unsigned const read_failed  = _pass(Block::Operation::Type::READ);
		bool     const refused      = _past_end_refused();

		if (!write_failed && !read_failed && !_mismatches && refused)
			log("test-extent_block: PASS (", _blocks, " blocks written and read back)");
		else
			log("test-extent_block: FAIL (", write_failed, " writes and ", read_failed,
			    " reads failed, ", _mismatches, " blocks wrong, past end ",
			    refused ? "refused" : "accepted", ")");
	}
};


void Component::construct(Genode::Env &env) { static Test::Main main(env); }
