/*
 * \brief  The partitions Chacheli knows and what they hold
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * The known partitions are the 'partition' nodes of Chacheli's config
 * /model/manager, served by its 'block_server' (default part_block):
 *
 *   config | block_server: extent_block
 *   + partition store | format: yes
 *
 * Each idle one (found by name in the server's report /report/<server>/
 * partitions, not formatting or used) is probed: Chacheli opens the Block
 * session 'probe -> <P>' (read-only by the server's policy), checks that
 * its size is the one of the report, reads the first 4096 bytes, closes
 * the session at once (the server grants one session per partition) and
 * looks for an ext2/3/4 superblock (include/ext4_probe.h). A denied probe
 * session (no policy, partition in use) or a session of another size
 * leaves the file system 'unknown', Chacheli goes on. The result is the
 * report 'storage' (/report/chacheli/storage):
 *
 *   storage | used: ram
 *   + partition store | number: 1 | blocks: 10485248 | block_size: 4096
 *     | fs: ext4 | label: MUESLI | format: yes | state: idle
 *   + partition nosuch | fs: unknown | format: no | state: missing
 *
 * (one line per partition). 'number', 'blocks' and 'block_size' are the
 * report's entry, absent for a partition the server does not have. 'fs': 'ext4'
 * (a superblock of ext2/3/4), 'none' (no known superblock) or 'unknown'
 * (not probed, session denied, or the read failed); 'label' only if the
 * volume has one.
 * 'state': 'idle', 'missing' (not in the GPT), 'formatting', 'used'.
 * 'used' names the partition that holds the storage in use, or 'ram'
 * (also before the choice at boot).
 *
 * A format ('start_format', 'end_format') is allowed for an idle
 * partition with 'format: yes' that was probed.
 *
 * A partition is used ('start_use', 'end_use') if it is idle and holds an
 * ext4 volume "MUESLI" and no other one is used. From 'start_use' on its
 * state is 'used' (its session belongs to the file-system child), 'used'
 * of the report names it once 'end_use' reports the storage ready.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _STORAGE_H_
#define _STORAGE_H_

/* Genode includes */
#include <base/allocator_avl.h>
#include <base/node.h>
#include <block_session/client.h>
#include <os/reporter.h>

/* MüesliOS includes */
#include <ext4_probe.h>

namespace Chacheli {

	using namespace Genode;

	class Storage;
}


class Chacheli::Storage : Noncopyable
{
	public:

		using Name    = String<64>;
		using Label   = String<17>;
		using Message = String<128>;

		enum class Fs    { NONE, EXT4, UNKNOWN };
		enum class State { IDLE, MISSING, FORMATTING, USED };

	private:

		struct Partition
		{
			Name     name;
			bool     format;
			unsigned number;      /* GPT entry, 0 if not in the GPT */
			uint64_t blocks;
			size_t   block_size;
			Fs       fs;
			Label    label;
			State    state;
		};

		static constexpr unsigned MAX_PARTITIONS = 8;

		Partition _partitions[MAX_PARTITIONS] { };
		unsigned  _count = 0;

		Env       &_env;
		Allocator &_alloc;

		Name _used { "ram" };

		Expanding_reporter _reporter;

		/* only there to unblock 'wait_and_dispatch_one_io_signal' */
		Io_signal_handler<Storage> _io_handler {
			_env.ep(), *this, &Storage::_handle_io };

		void _handle_io() { }

		/*
		 * A 16 KiB packet buffer was denied by virtio_mmio_block (via
		 * part_block), 128 KiB is granted
		 */
		enum : size_t { TX_BUF_SIZE = 128*1024, PROBE_BYTES = 4096 };
		enum : uint8_t { POISON = 0xdb };

		static char const *_fs_name(Fs fs)
		{
			switch (fs) {
			case Fs::NONE:    return "none";
			case Fs::EXT4:    return "ext4";
			case Fs::UNKNOWN: return "unknown";
			}
			return "";
		}

		static char const *_state_name(State state)
		{
			switch (state) {
			case State::IDLE:       return "idle";
			case State::MISSING:    return "missing";
			case State::FORMATTING: return "formatting";
			case State::USED:       return "used";
			}
			return "";
		}

		/**
		 * Volume label as printable ASCII: the generator drops an attribute
		 * with a control character or '|', other bytes may not be UTF-8
		 */
		static Label _printable(char const *label)
		{
			char buf[Label::capacity()] { };
			for (size_t i = 0; i + 1 < sizeof(buf) && label[i]; i++) {
				uint8_t const c = uint8_t(label[i]);
				buf[i] = (c < 0x20 || c >= 0x7f || c == '|') ? '?' : char(c);
			}
			return Label(Cstring(buf));
		}

		/**
		 * Read the first 'PROBE_BYTES' of the session into 'dst'
		 *
		 * \return  false if the read failed or was acknowledged without
		 *          data (the first block is all poison)
		 */
		bool _read(Block::Session_client &block, char *dst)
		{
			using Packet = Block::Packet_descriptor;

			size_t const block_size = block.info().block_size;
			if (!block_size || PROBE_BYTES % block_size)
				return false;

			Packet payload { };
			try { payload = block.alloc_packet(PROBE_BYTES); }
			catch (...) { return false; }

			Packet const p { payload, Packet::READ, 0, PROBE_BYTES/block_size };
			char * const content = block.tx()->packet_content(p);
			for (size_t i = 0; i < PROBE_BYTES; i++)
				content[i] = char(POISON);

			block.tx_channel()->sigh_ack_avail(_io_handler);
			block.tx()->submit_packet(p);
			while (!block.tx()->ack_avail())
				_env.ep().wait_and_dispatch_one_io_signal();

			Packet const ack = block.tx()->get_acked_packet();
			bool const ok = ack.succeeded();
			if (ok)
				memcpy(dst, block.tx()->packet_content(ack), PROBE_BYTES);
			block.tx()->release_packet(ack);

			if (!ok)
				return false;

			for (size_t i = 0; i < block_size; i++)
				if (uint8_t(dst[i]) != POISON)
					return true;
			return false;
		}

		/**
		 * Read the first 'PROBE_BYTES' of partition 'name' into 'dst'
		 *
		 * The session is requested with 'try_session': 'Env::session'
		 * would stop Chacheli for ever on a denial (no policy for the
		 * label, partition in use). It is closed before the return.
		 *
		 * \param denied  set if the session was denied
		 */
		bool _read_first(Partition const &p, char *dst, bool &denied)
		{
			Name const &name = p.name;

			Parent::Client parent_client { };
			Id_space<Parent::Client>::Element const id { parent_client,
			                                              _env.id_space() };

			Ram_quota ram  { 14*1024 + TX_BUF_SIZE };
			Cap_quota caps { Block::Session::CAP_QUOTA };

			Capability<Block::Session> cap { };
			for (unsigned attempt = 0; attempt < 16; attempt++) {
				String<Parent::Session_args::MAX_SIZE> const args(
					"label=\"", Session_label("probe -> ", name), "\", "
					"ram_quota=", ram, ", cap_quota=", caps, ", "
					"tx_buf_size=", size_t(TX_BUF_SIZE));

				Env::Session_result const result =
					_env.try_session(Block::Session::service_name(), id.id(),
					                 Parent::Session_args(args.string()), Affinity());

				if (result == Session_error::INSUFFICIENT_RAM)  { ram.value  += 4096; continue; }
				if (result == Session_error::INSUFFICIENT_CAPS) { caps.value += 4;    continue; }

				result.with_result(
					[&] (Session_capability c) { cap = static_cap_cast<Block::Session>(c); },
					[&] (Session_error)        { });
				break;
			}

			if (!cap.valid()) {
				warning("storage: no probe session for '", name, "'");
				denied = true;
				return false;
			}

			bool ok = false;
			{
				Allocator_avl         tx_alloc { &_alloc };
				Block::Session_client block    { cap, tx_alloc, _env.rm() };

				/* the session is the partition of the report */
				Block::Session::Info const info = block.info();
				if (info.block_count != p.blocks || info.block_size != p.block_size)
					warning("storage: '", name, "' has ", info.block_count, " blocks of ",
					        info.block_size, " bytes, the report ", p.blocks,
					        " of ", p.block_size);
				else
					ok = _read(block, dst);
			}
			_env.close(id.id());
			return ok;
		}

		/**
		 * \return  false if the probe session was denied
		 */
		bool _probe(Partition &p)
		{
			p.fs    = Fs::UNKNOWN;
			p.label = { };

			bool denied = false;
			static char first[PROBE_BYTES];
			if (!_read_first(p, first, denied))
				return !denied;

			using Genode_pixel::Ext4_superblock;
			Ext4_superblock const sb = Ext4_superblock::from_bytes(first);

			p.fs = sb.present ? Fs::EXT4 : Fs::NONE;
			if (sb.present)
				p.label = _printable(sb.label);
			return true;
		}

		void _report()
		{
			_reporter.generate([&] (Generator &g) {
				g.attribute("used", _used);
				for (unsigned i = 0; i < _count; i++) {
					Partition const &p = _partitions[i];
					g.node("partition", [&] {
						g.attribute("name", p.name);
						if (p.number) {
							g.attribute("number",     p.number);
							g.attribute("blocks",     p.blocks);
							g.attribute("block_size", p.block_size);
						}
						g.attribute("fs", _fs_name(p.fs));
						if (p.label.length() > 1)
							g.attribute("label", p.label);
						g.attribute("format", p.format ? "yes" : "no");
						g.attribute("state", _state_name(p.state));
					});
				}
			});
		}

	public:

		Storage(Env &env, Allocator &alloc)
		:
			_env(env), _alloc(alloc), _reporter(env, "storage", "storage")
		{
			_report();
		}

		/**
		 * Take the known partitions of 'manager' (/model/manager), find
		 * them in 'gpt' (the block server's report) and probe the idle ones
		 *
		 * A partition that was 'formatting' or 'used' keeps that state
		 * and its file system: its session is open elsewhere.
		 */
		void apply(Node const &manager, Node const &gpt)
		{
			Partition previous[MAX_PARTITIONS] { };
			unsigned const previous_count = _count;
			for (unsigned i = 0; i < _count; i++)
				previous[i] = _partitions[i];

			auto busy = [&] (Name const &name, auto const &fn)
			{
				for (unsigned i = 0; i < previous_count; i++)
					if (previous[i].name == name
					 && (previous[i].state == State::FORMATTING
					  || previous[i].state == State::USED))
						fn(previous[i]);
			};

			_count = 0;
			manager.for_each_sub_node("partition", [&] (Node const &node) {

				Name const name = node.attribute_value("name", Name());
				if (name.length() <= 1)
					return;

				if (_count == MAX_PARTITIONS) {
					warning("storage: more than ", MAX_PARTITIONS,
					        " partitions, '", name, "' left out");
					return;
				}

				Partition &p = _partitions[_count++];
				p = { .name       = name,
				      .format     = node.attribute_value("format", false),
				      .number     = 0,
				      .blocks     = 0,
				      .block_size = 0,
				      .fs         = Fs::UNKNOWN,
				      .label      = { },
				      .state      = State::MISSING };

				gpt.for_each_sub_node("partition", [&] (Node const &entry) {
					if (p.number || entry.attribute_value("name", Name()) != name)
						return;
					p.number     = entry.attribute_value("number", 0u);
					p.blocks     = entry.attribute_value("length", uint64_t(0));
					p.block_size = entry.attribute_value("block_size", size_t(0));
					if (p.number)
						p.state = State::IDLE;
				});

				busy(name, [&] (Partition const &old) {
					p.fs    = old.fs;
					p.label = old.label;
					p.state = old.state; });

				/* taken over at the start ('adopt'), never probed */
				if (name == _used && p.state == State::IDLE) {
					p.fs    = Fs::EXT4;
					p.label = "MUESLI";
					p.state = State::USED;
				}
			});

			probe();
		}

		/**
		 * Mark partition 'name' as formatting
		 *
		 * \return  why it cannot be formatted, invalid if it can
		 */
		Message start_format(Name const &name)
		{
			for (unsigned i = 0; i < _count; i++) {
				Partition &p = _partitions[i];
				if (p.name != name)
					continue;

				if (!p.format)                 break;
				if (p.state == State::MISSING) return { "not in the partition table: ", name };
				if (p.state == State::USED)
					return { "in use: ", name, " (leave it with 'use ram' first)" };
				if (p.state != State::IDLE)    return { "in use: ", name };
				if (p.fs == Fs::UNKNOWN)       return { "not probed (first block not read): ", name };

				p.state = State::FORMATTING;
				_report();
				return { };
			}
			return { "not formattable: ", name };
		}

		/**
		 * The format of 'name' ended, probe it again
		 *
		 * \return  false if the probe session was denied
		 */
		bool end_format(Name const &name)
		{
			for (unsigned i = 0; i < _count; i++)
				if (_partitions[i].name == name
				 && _partitions[i].state == State::FORMATTING)
					_partitions[i].state = State::IDLE;
			return probe(name);
		}

		/**
		 * Mark partition 'name' as used
		 *
		 * \return  why it cannot be used, invalid if it can
		 */
		Message start_use(Name const &name)
		{
			for (unsigned i = 0; i < _count; i++) {
				Partition &p = _partitions[i];
				if (p.name != name)
					continue;

				if (p.state == State::MISSING) return { "not in the partition table: ", name };
				if (p.state != State::IDLE)    return { "in use: ", name };
				if (p.fs != Fs::EXT4 || p.label != "MUESLI")
					return { "no ext4 volume \"MUESLI\" on ", name };
				if (_used != "ram")            return { "storage in use: ", _used };

				p.state = State::USED;
				_report();
				return { };
			}
			return { "not a known partition: ", name };
		}

		/**
		 * The storage on partition 'name' is ready ('ok') or given up
		 *
		 * Given up, the partition is idle again with the file system
		 * found before, the storage in use is "ram".
		 */
		void end_use(Name const &name, bool ok)
		{
			for (unsigned i = 0; i < _count; i++)
				if (_partitions[i].name == name && !ok)
					_partitions[i].state = State::IDLE;

			_used = ok ? name : Name("ram");
			_report();
		}

		/**
		 * The partition in use, or "ram"
		 */
		Name used() const { return _used; }

		/**
		 * Take over partition 'name' as used (a restarted Chacheli whose
		 * file-system child runs): 'apply' marks it used, it is not probed
		 */
		void adopt(Name const &name)
		{
			_used = name;
			_report();
		}

		/**
		 * First idle partition with an ext4 volume "MUESLI", in the order
		 * of /model/manager (Sculpt's 'detect_default_target' by label),
		 * empty if there is none
		 */
		Name boot_candidate() const
		{
			for (unsigned i = 0; i < _count; i++) {
				Partition const &p = _partitions[i];
				if (p.state == State::IDLE && p.fs == Fs::EXT4 && p.label == "MUESLI")
					return p.name;
			}
			return { };
		}

		/**
		 * Probe partition 'name' again if it is idle
		 *
		 * \return  false if the probe session was denied
		 */
		bool probe(Name const &name)
		{
			bool granted = true;
			for (unsigned i = 0; i < _count; i++)
				if (_partitions[i].name == name
				 && _partitions[i].state == State::IDLE)
					granted = _probe(_partitions[i]);

			_report();
			return granted;
		}

		/**
		 * Probe the idle partitions again, e.g., after a format
		 */
		void probe()
		{
			for (unsigned i = 0; i < _count; i++)
				if (_partitions[i].state == State::IDLE)
					_probe(_partitions[i]);

			_report();
		}
};

#endif /* _STORAGE_H_ */
