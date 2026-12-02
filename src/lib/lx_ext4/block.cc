/*
 * \brief  Genode side of the ext4 port's block device: the Block session
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * Each operation of the Linux disk (lx_block.c) is a job of the Block
 * connection. The connection splits large ones into packets that fit its
 * I/O buffer; the data are copied between the buffer and the bio by the
 * callbacks of the Linux side. Completions are processed when the Linux
 * side asks ('lx_ext4_block_update'), in its block task after the session's
 * signal or right after a submission.
 *
 * A completion can end a bio whose end submits the next one: an update
 * that starts during an update only asks the running one to go on. Jobs
 * are freed after the update, not in their completion callback.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/allocator_avl.h>
#include <base/registry.h>
#include <block_session/connection.h>
#include <lx_kit/env.h>

#include "lx_ext4_internal.h"

using namespace Genode;

namespace Lx_ext4_block {

	struct Job;
	struct Client;

	using Connection = Block::Connection<Job>;
}


struct Lx_ext4_block::Job : Connection::Job
{
	void * const tag;
	bool         done = false;

	Registry<Job>::Element _element;

	Job(Connection &connection, Block::Operation op, void *tag, Registry<Job> &registry)
	:
		Connection::Job(connection, op), tag(tag), _element(registry, *this)
	{ }

	Job(Job const &) = delete;
	Job &operator = (Job const &) = delete;
};


struct Lx_ext4_block::Client
{
	enum { TX_BUF_SIZE = 8*1024*1024 };

	Env  &_env;
	Heap &_heap;

	Allocator_avl _tx_alloc { &_heap };
	Connection    _block;

	Block::Session::Info const info { _block.info() };

	Registry<Job> _jobs { };

	Io_signal_handler<Client> _signal_handler {
		_env.ep(), *this, &Client::_handle_signal };

	unsigned _update_depth = 0;
	bool     _update_again = false;

	void _handle_signal()
	{
		lx_ext4_block_signal();
		Lx_kit::env().scheduler.execute();
	}

	Client(Env &env, Heap &heap, char const *label)
	:
		_env(env), _heap(heap),
		_block(env, &_tx_alloc, TX_BUF_SIZE, Connection::Label(label))
	{
		_block.sigh(_signal_handler);
	}

	void submit(lx_ext4_block_op op, Block::block_number_t block, Block::block_count_t count, void *tag)
	{
		Block::Operation::Type const type =
			(op == LX_EXT4_BLOCK_READ)  ? Block::Operation::Type::READ :
			(op == LX_EXT4_BLOCK_WRITE) ? Block::Operation::Type::WRITE :
			                              Block::Operation::Type::SYNC;

		new (_heap) Job(_block, Block::Operation { .type         = type,
		                                           .block_number = block,
		                                           .count        = count },
		                tag, _jobs);
	}

	/* policy of 'update_jobs' */

	void produce_write_content(Job &job, off_t offset, char *dst, size_t length)
	{
		lx_ext4_block_write_content(job.tag, (unsigned long)offset, dst, length);
	}

	void consume_read_result(Job &job, off_t offset, char const *src, size_t length)
	{
		lx_ext4_block_read_content(job.tag, (unsigned long)offset, src, length);
	}

	void completed(Job &job, bool success)
	{
		job.done = true;
		lx_ext4_block_completed(job.tag, success);
	}

	bool update()
	{
		if (_update_depth) {
			_update_again = true;
			return false;
		}

		bool progress = false;

		_update_depth++;
		do {
			_update_again = false;
			progress |= _block.update_jobs(*this);
		} while (_update_again);
		_update_depth--;

		_jobs.for_each([&] (Job &job) {
			if (job.done)
				destroy(_heap, &job); });

		return progress;
	}
};


static Lx_ext4_block::Client *client;


void lx_ext4_block_construct(Genode::Env &env, char const *label)
{
	static Lx_ext4_block::Client c { env, Lx_kit::env().heap, label };
	client = &c;
}


extern "C" void lx_ext4_block_info(struct lx_ext4_block_info *info)
{
	info->block_count = client->info.block_count;
	info->block_size  = client->info.block_size;
	info->writeable   = client->info.writeable;
}


extern "C" void lx_ext4_block_submit(enum lx_ext4_block_op op, unsigned long long block,
                                     unsigned long count, void *tag)
{
	client->submit(op, block, count, tag);
}


extern "C" void lx_ext4_block_update(void)
{
	client->update();
}


/*
 * Completions waiting without a signal (asked before the kernel waits for
 * one): the block task is unblocked to process them, true if so. Linux code
 * runs in tasks only, not here.
 */
bool lx_ext4_block_poll()
{
	if (!client || !client->_block.tx()->ack_avail())
		return false;

	lx_ext4_block_signal();
	return true;
}
