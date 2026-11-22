/*
 * \brief  VirtIO MMIO block driver for Qemu test scenarios
 * \author Ivan Loskutov
 * \date   2026-10-01
 *
 * Genode has no VirtIO block driver; the storage tests of this repository
 * need a disk that keeps its content between two runs of Qemu
 * (run/mueslios_qemu). The driver is as simple as the queue helper of
 * os/include/virtio allows: one request at a time, one device block per
 * request, the data copied through the queue's buffers, completion awaited
 * by polling the used ring (no interrupt). Slow, and only meant for tests.
 *
 * The Block sessions are served by genode_c_api/block.cc, the session
 * front end of the DDE Linux drivers and so of pixel_ufs: policies
 * ('+ policy | label: ... | device: vda | writeable: yes'), the read-only
 * enforcement and the constrained view of a session forwarded by
 * part_block (offset, num_blocks) are the code that runs on the phone.
 *
 * Device: the first VirtIO device of type "block" (virtdev_rom names it
 * "block0"). The block size is the device's logical block size
 * (logical_block_size=4096 on the Qemu command line), 512 or 4096 bytes.
 *
 * A SYNC request of a session becomes a VirtIO FLUSH. Two options for
 * power-cut tests:
 *
 *   + config | stats_every: 500 | volatile_cache: yes | seed: 1234
 *
 *   stats_every     log the numbers of reads, writes and flushes after
 *                   every that many flushes: who syncs how often
 *   volatile_cache  a write cache as a disk has one, simulated. A write is
 *                   acknowledged when it is in the cache (128 blocks);
 *                   blocks leave the cache for the device in random order,
 *                   one now and then and when the cache is full; a FLUSH
 *                   writes them all, then flushes the device. When Qemu is
 *                   killed, what is still in the cache is lost: a random
 *                   part of everything written since the last flush, later
 *                   writes possibly on disk, earlier ones not. Without the
 *                   option a killed Qemu loses nothing it was handed, which
 *                   is a disk without write cache.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/attached_ram_dataspace.h>
#include <base/attached_rom_dataspace.h>
#include <base/component.h>
#include <base/heap.h>
#include <base/log.h>
#include <dma_session/connection.h>
#include <platform_session/connection.h>
#include <platform_session/device.h>
#include <virtio/mmio_device.h>
#include <virtio/queue.h>

#include <genode_c_api/block.h>

/* genode_block.cc */
extern "C" void genode_block_announce_device_with_block_size(const char *,
                                                             unsigned long long,
                                                             unsigned);

namespace Virtio_block {

	using namespace Genode;

	struct Main;

	static constexpr char const *DEVICE_NAME = "vda";
}


/*
 * Packet buffer of a session, shared with the client
 */

struct genode_shared_dataspace : Genode::Attached_ram_dataspace
{
	using Genode::Attached_ram_dataspace::Attached_ram_dataspace;
};

namespace {

	Genode::Env       *env_ptr   = nullptr;
	Genode::Allocator *alloc_ptr = nullptr;

	extern "C" genode_shared_dataspace *alloc_shared_dataspace(unsigned long size)
	{
		return new (*alloc_ptr)
			genode_shared_dataspace(env_ptr->ram(), env_ptr->rm(), size);
	}

	extern "C" void free_shared_dataspace(genode_shared_dataspace *ds)
	{
		Genode::destroy(*alloc_ptr, ds);
	}
}


Genode::addr_t genode_shared_dataspace_local_address(genode_shared_dataspace *ds)
{
	return (Genode::addr_t)ds->local_addr<char>();
}


Genode::Dataspace_capability genode_shared_dataspace_capability(genode_shared_dataspace *ds)
{
	return ds->cap();
}


struct genode_block_session_context { Virtio_block::Main &main; };


struct Virtio_block::Main
{
	Env &_env;

	Heap _heap { _env.ram(), _env.rm() };

	Attached_rom_dataspace _config { _env, "config" };

	Platform::Connection _platform        { _env };
	Platform::Device     _platform_device { _platform, Platform::Device::Type { "block" } };
	Virtio::Device       _device          { _platform_device };
	Dma::Connection      _dma             { _env };

	/* VirtIO 1.0, section 5.2 */
	enum Feature : uint64_t {
		F_BLK_SIZE  = 1ull << 6,
		F_FLUSH     = 1ull << 9,
		F_VERSION_1 = 1ull << 32,
	};

	enum Type   : uint32_t { T_IN = 0, T_OUT = 1, T_FLUSH = 4 };
	enum Status : uint8_t  { S_OK = 0 };

	struct Header
	{
		uint32_t type;
		uint32_t reserved;
		uint64_t sector;      /* in units of 512 bytes */
	} __attribute__((packed));

	struct Status_reply { uint8_t status; } __attribute__((packed));

	/* the device writes the data, directly followed by the status */
	template <unsigned N>
	struct Read_reply { uint8_t data[N]; uint8_t status; } __attribute__((packed));

	struct Queue_traits
	{
		static const bool device_write_only = false;
		static const bool has_data_payload  = true;
	};

	using Queue = Virtio::Queue<Header, Queue_traits>;

	/* a buffer holds header + one block, or one block + status */
	enum { REQUEST_VQ = 0, QUEUE_SIZE = 8, BUFFER_SIZE = 8192 };

	Queue _vq { _dma, QUEUE_SIZE, BUFFER_SIZE };

	uint64_t _features    = 0;
	uint32_t _block_size  = 512;
	uint64_t _block_count = 0;

	struct Init_failed : Exception { };

	void _init_device()
	{
		using Status = Virtio::Device::Status;

		auto fail = [&] (char const *msg) {
			error(msg);
			_device.set_status(Status::FAILED);
			throw Init_failed();
		};

		uint8_t status = Status::RESET;
		if (!_device.set_status(status)) fail("device reset failed");

		status |= Status::ACKNOWLEDGE;
		if (!_device.set_status(status)) fail("device does not acknowledge");

		status |= Status::DRIVER;
		if (!_device.set_status(status)) fail("device refuses the driver");

		uint64_t const offered = (uint64_t)_device.get_features(1) << 32
		                       | _device.get_features(0);
		if (!(offered & F_VERSION_1)) fail("device is not VirtIO 1.0 (legacy)");

		_features = F_VERSION_1 | (offered & (F_BLK_SIZE | F_FLUSH));
		_device.set_features(0, (uint32_t)_features);
		_device.set_features(1, (uint32_t)(_features >> 32));

		status |= Status::FEATURES_OK;
		if (!_device.set_status(status)) fail("device rejects the features");

		if (_device.get_max_queue_size(REQUEST_VQ) < QUEUE_SIZE)
			fail("request queue too small");
		if (!_device.configure_queue(REQUEST_VQ, _vq.description()))
			fail("request queue not accepted");

		status |= Status::DRIVER_OK;
		if (!_device.set_status(status)) fail("device does not start");

		/* config space: capacity in 512-byte sectors at 0, blk_size at 20 */
		uint64_t const sectors = (uint64_t)_device.read_config<uint32_t>(4) << 32
		                       | _device.read_config<uint32_t>(0);
		if (_features & F_BLK_SIZE)
			_block_size = _device.read_config<uint32_t>(20);

		if (_block_size != 512 && _block_size != 4096)
			fail("unsupported block size");

		_block_count = sectors / (_block_size / 512);
	}

	/*
	 * Requests
	 */

	bool _stalled = false;

	void _wait_for_device()
	{
		_device.notify_buffers_available(REQUEST_VQ);

		/* Qemu completes the request from another host thread */
		for (unsigned long i = 0; !_vq.has_used_buffers(); i++) {
			if (i == 4000ul*1000*1000) {
				if (!_stalled) error("device does not complete a request");
				_stalled = true;
				return;
			}
		}
		(void)_device.read_isr();
	}

	uint64_t _sector(uint64_t block) const { return block * (_block_size / 512); }

	template <unsigned N>
	bool _read_block(uint64_t block, char *dst)
	{
		Header const header { T_IN, 0, _sector(block) };

		return _vq.write_data_read_reply<Read_reply<N>>(header,
			[&] { _wait_for_device(); },
			[&] (Read_reply<N> const &reply) {
				if (reply.status != S_OK) return false;
				memcpy(dst, reply.data, N);
				return true; });
	}

	bool _write_block(uint64_t block, char const *src)
	{
		Header const header { T_OUT, 0, _sector(block) };

		return _vq.write_data_read_reply<Status_reply>(header, src, _block_size,
			[&] { _wait_for_device(); },
			[&] (Status_reply const &reply) { return reply.status == S_OK; });
	}

	bool _flush()
	{
		if (!(_features & F_FLUSH)) return true;

		Header const header { T_FLUSH, 0, 0 };

		return _vq.write_data_read_reply<Status_reply>(header,
			[&] { _wait_for_device(); },
			[&] (Status_reply const &reply) { return reply.status == S_OK; });
	}

	/*
	 * Options of the power-cut test, see the top of the file
	 */

	unsigned const _stats_every = _config.node().attribute_value("stats_every", 0u);

	unsigned long _reads = 0, _writes = 0, _flushes = 0;

	void _count_flush()
	{
		_flushes++;
		if (_stats_every && _flushes % _stats_every == 0)
			log("virtio_mmio_block: ", _reads, " blocks read, ", _writes,
			    " blocks written, ", _flushes, " flushes");
	}

	struct Cache
	{
		enum { ENTRIES = 128, BLOCK = 4096 };

		struct Entry { bool used; uint64_t block; char data[BLOCK]; };

		Entry entries[ENTRIES] { };

		uint64_t rng;

		Cache(uint64_t seed) : rng(seed*0x9e3779b97f4a7c15ull + 0x2545f4914f6cdd1dull) { }

		unsigned random(unsigned n)
		{
			rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
			return (unsigned)((rng >> 16) % n);
		}

		Entry *lookup(uint64_t block)
		{
			for (Entry &e : entries)
				if (e.used && e.block == block) return &e;
			return nullptr;
		}

		Entry *unused()
		{
			for (Entry &e : entries)
				if (!e.used) return &e;
			return nullptr;
		}

		/* a used entry picked at random, nullptr if the cache is empty */
		Entry *any()
		{
			unsigned const start = random(ENTRIES);
			for (unsigned i = 0; i < ENTRIES; i++) {
				Entry &e = entries[(start + i) % ENTRIES];
				if (e.used) return &e;
			}
			return nullptr;
		}
	};

	Constructible<Cache> _cache { };

	bool _write_out(Cache::Entry &e)
	{
		e.used = false;
		return _write_block(e.block, e.data);
	}

	bool _cached_write(uint64_t block, char const *src)
	{
		Cache::Entry *e = _cache->lookup(block);
		if (!e) e = _cache->unused();
		if (!e) {
			e = _cache->any();
			if (!_write_out(*e)) return false;
		}
		e->used  = true;
		e->block = block;
		memcpy(e->data, src, Cache::BLOCK);

		/* the device writes when it likes: now and then some block */
		if (_cache->random(4) == 0)
			if (Cache::Entry * const victim = _cache->any())
				if (!_write_out(*victim)) return false;
		return true;
	}

	bool _cached_flush()
	{
		while (Cache::Entry * const e = _cache->any())
			if (!_write_out(*e)) return false;
		return _flush();
	}

	bool _execute(genode_block_request const &req)
	{
		if (_stalled) return false;

		if (req.op == GENODE_BLOCK_SYNC) {
			_count_flush();
			return _cache.constructed() ? _cached_flush() : _flush();
		}

		if (req.op != GENODE_BLOCK_READ && req.op != GENODE_BLOCK_WRITE)
			return false;

		/* the session front end confines a session, not the device */
		if (req.blk_nr >= _block_count || req.blk_cnt > _block_count - req.blk_nr)
			return false;

		for (uint64_t i = 0; i < req.blk_cnt; i++) {
			char * const ptr   = (char *)req.addr + i*_block_size;
			uint64_t const blk = req.blk_nr + i;

			if (req.op == GENODE_BLOCK_WRITE) _writes++; else _reads++;

			if (_cache.constructed()) {
				if (req.op == GENODE_BLOCK_WRITE) {
					if (!_cached_write(blk, ptr)) return false;
					continue;
				}
				if (Cache::Entry const * const e = _cache->lookup(blk)) {
					memcpy(ptr, e->data, Cache::BLOCK);
					continue;
				}
			}

			bool const ok = (req.op == GENODE_BLOCK_WRITE) ? _write_block(blk, ptr)
			              : (_block_size == 4096)           ? _read_block<4096>(blk, ptr)
			              :                                   _read_block<512>(blk, ptr);
			if (!ok) return false;
		}
		return true;
	}

	static int _handle_session(genode_block_session_context *ctx,
	                           genode_block_session         *session)
	{
		for (;;) {
			genode_block_request * const req = genode_block_request_by_session(session);
			if (!req) break;

			genode_block_ack_request(session, req, ctx->main._execute(*req));
		}
		return 1;
	}

	void _handle_requests()
	{
		genode_block_session_context ctx { *this };
		genode_block_session_for_each_by_name(DEVICE_NAME, &ctx, _handle_session);
		genode_block_notify_peers();
	}

	Signal_handler<Main> _request_handler { _env.ep(), *this, &Main::_handle_requests };

	void _handle_config()
	{
		_config.update();
		genode_block_apply_config(_config.node());
	}

	Signal_handler<Main> _config_handler { _env.ep(), *this, &Main::_handle_config };

	Main(Env &env) : _env(env)
	{
		env_ptr   = &_env;
		alloc_ptr = &_heap;

		_init_device();

		genode_block_init(genode_env_ptr(_env), genode_allocator_ptr(_heap),
		                  genode_signal_handler_ptr(_request_handler),
		                  alloc_shared_dataspace, free_shared_dataspace);

		_config.sigh(_config_handler);
		_handle_config();

		log("virtio_mmio_block: ", _block_count, " blocks of ", _block_size, " bytes",
		    (_features & F_FLUSH) ? ", flush" : "");

		if (_config.node().attribute_value("volatile_cache", false)) {
			if (_block_size == Cache::BLOCK) {
				_cache.construct(_config.node().attribute_value("seed", 1ull));
				log("virtio_mmio_block: SIMULATED volatile write cache of ",
				    (unsigned)Cache::ENTRIES, " blocks: what is not flushed can be lost");
			} else
				error("virtio_mmio_block: the simulated write cache needs 4096-byte blocks");
		}

		genode_block_announce_device_with_block_size(DEVICE_NAME, _block_count,
		                                             _block_size == 4096 ? 12 : 9);
	}
};


void Component::construct(Genode::Env &env) { static Virtio_block::Main main(env); }
