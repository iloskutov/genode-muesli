/*
 * \brief  Reader of the f2fs file system, read-only
 * \author Ivan Loskutov
 * \date   2026-11-21
 *
 * Reads files, directories and symbolic links of an f2fs as of its last
 * checkpoint: the superblock, the newer valid checkpoint pack, the NAT
 * (with the NAT journal of the checkpoint) and the nodes it names. Writes
 * after the last checkpoint that only a roll-forward recovery would find
 * (fsync'ed nodes) are not seen: Android checkpoints at a clean shutdown.
 *
 * Not supported, refused: encrypted and compressed files, block sizes other
 * than 4 KiB, file systems on several devices, packed SSA. Case-folded
 * names are read as stored.
 *
 * Independent of Genode but for the integer types (the host test builds it
 * with F2FS_HOST_TEST, 'test/'): the device reads 4-KiB blocks, nothing is
 * allocated.
 *
 * The layout is that of Linux's 'include/linux/f2fs_fs.h' and
 * 'fs/f2fs/f2fs.h' (6.18).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _F2FS_H_
#define _F2FS_H_

#ifdef F2FS_HOST_TEST
#include <stdint.h>
#include <stddef.h>
#else
#include <base/stdint.h>
namespace F2fs {
	using Genode::uint8_t; using Genode::uint16_t; using Genode::uint32_t;
	using Genode::uint64_t; using Genode::size_t;
}
#endif

/* MüesliOS includes */
#include <mueslios/crc.h>

namespace F2fs {

	enum : uint32_t {
		BLOCK_SIZE  = 4096,
		SUPER_MAGIC = 0xf2f52010,
		SUPER_OFFSET = 1024,

		/* checkpoint flags */
		CP_UMOUNT_FLAG           = 0x1,
		CP_COMPACT_SUM_FLAG      = 0x4,
		CP_FASTBOOT_FLAG         = 0x20,
		CP_LARGE_NAT_BITMAP_FLAG = 0x400,

		/* features */
		FEATURE_ENCRYPT                = 0x1,
		FEATURE_BLKZONED               = 0x2,
		FEATURE_EXTRA_ATTR             = 0x8,
		FEATURE_FLEXIBLE_INLINE_XATTR  = 0x40,
		FEATURE_PACKED_SSA             = 0x10000,

		/* i_inline */
		INLINE_XATTR  = 0x01,
		INLINE_DATA   = 0x02,
		INLINE_DENTRY = 0x04,
		EXTRA_ATTR    = 0x20,

		/* i_flags */
		COMPR_FL   = 0x00000004,
		ENCRYPT_FL = 0x00000800,

		DEF_ADDRS_PER_INODE        = 923,
		DEF_NIDS_PER_INODE         = 5,
		ADDRS_PER_BLOCK            = 1018,
		NIDS_PER_BLOCK             = 1018,
		DEFAULT_INLINE_XATTR_ADDRS = 50,
		I_ADDR_OFFSET              = 360,  /* offset of i_addr in the inode */
		I_NID_OFFSET               = I_ADDR_OFFSET + 4*DEF_ADDRS_PER_INODE,

		NAT_ENTRY_SIZE      = 9,
		NAT_ENTRY_PER_BLOCK = BLOCK_SIZE / NAT_ENTRY_SIZE,  /* 455 */
		SUM_JOURNAL_SIZE    = 507,
		NAT_JOURNAL_ENTRIES = 38,
		ENTRIES_IN_SUM      = 512,
		SUMMARY_SIZE        = 7,

		SLOT_LEN          = 8,
		SIZE_OF_DIR_ENTRY = 11,
		NR_DENTRY_IN_BLOCK = 214,
		DENTRY_BITMAP_SIZE = 27,
		DENTRY_RESERVED    = 3,

		NULL_ADDR     = 0,
		NEW_ADDR      = 0xffffffff,
		COMPRESS_ADDR = 0xfffffffe,

		NAME_LEN = 255,
	};

	enum class Type { NONE, FILE, DIRECTORY, SYMLINK, OTHER };

	struct Device
	{
		virtual ~Device() { }

		/**
		 * Read the 4-KiB block 'nr' into 'dst'
		 */
		virtual bool read(uint64_t nr, uint8_t *dst) = 0;
	};

	struct Inode
	{
		uint32_t ino;
		Type     type;
		uint16_t mode;
		uint64_t size;
		uint64_t mtime;
	};

	class Volume;

	static inline uint16_t le16(uint8_t const *p) {
		return uint16_t(p[0] | p[1] << 8); }

	static inline uint32_t le32(uint8_t const *p) {
		return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16
		     | uint32_t(p[3]) << 24; }

	static inline uint64_t le64(uint8_t const *p) {
		return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32; }

	/* f2fs_crc32: CRC-32 (little endian), seed F2FS_SUPER_MAGIC, no final xor */
	static inline uint32_t crc32(uint8_t const *p, size_t n)
	{
		return Mueslios::Crc::update(Mueslios::Crc::CRC32, SUPER_MAGIC, p, n);
	}
}


class F2fs::Volume
{
	private:

		Device &_dev;

		/* superblock */
		uint32_t _log_blocks_per_seg = 0;
		uint32_t _blocks_per_seg     = 0;
		uint32_t _cp_blkaddr  = 0;
		uint32_t _nat_blkaddr = 0;
		uint32_t _root_ino    = 0;
		uint32_t _feature     = 0;
		uint32_t _cp_payload  = 0;
		uint64_t _block_count = 0;

		/* checkpoint */
		uint8_t  _cp[BLOCK_SIZE] { };
		uint32_t _nat_bitmap_offset = 0;
		uint32_t _nat_bitmap_size   = 0;

		/* NAT journal of the checkpoint */
		struct Nat_journal_entry { uint32_t nid, block_addr; };
		Nat_journal_entry _nat_journal[NAT_JOURNAL_ENTRIES] { };
		unsigned          _nat_journal_count = 0;

		/* the block buffers: [0] node, [1] indirect node, [2] data */
		uint8_t _buf[3][BLOCK_SIZE] { };
		uint64_t _buf_nr[3] { ~0ULL, ~0ULL, ~0ULL };

		bool _mounted = false;

		/* the copy of a directory's block for 'for_each_dirent' */
		uint8_t _dir_buf[BLOCK_SIZE] { };

		/* the other checkpoint pack */
		uint8_t _cp_other[BLOCK_SIZE] { };

		bool _read(unsigned slot, uint64_t nr)
		{
			if (_buf_nr[slot] == nr)
				return true;
			if (nr >= _block_count || !_dev.read(nr, _buf[slot])) {
				_buf_nr[slot] = ~0ULL;
				return false;
			}
			_buf_nr[slot] = nr;
			return true;
		}

		bool _superblock(uint8_t const *b)
		{
			uint8_t const *sb = b + SUPER_OFFSET;
			if (le32(sb) != SUPER_MAGIC)
				return false;

			uint32_t const log_blocksize = le32(sb + 16);
			_log_blocks_per_seg = le32(sb + 20);
			_block_count        = le64(sb + 36);
			_cp_blkaddr         = le32(sb + 76);
			_nat_blkaddr        = le32(sb + 84);
			_root_ino           = le32(sb + 96);
			_cp_payload         = le32(sb + 1664);
			_feature            = le32(sb + 2180);

			if (log_blocksize != 12 || _log_blocks_per_seg > 16)
				return false;

			_blocks_per_seg = 1u << _log_blocks_per_seg;

			/* a second device is named in devs[0].path */
			if (sb[2201] != 0)
				return false;

			if (_feature & (FEATURE_BLKZONED | FEATURE_PACKED_SSA))
				return false;

			return true;
		}

		/**
		 * Version of a valid checkpoint pack starting at 'start', 0 if invalid
		 */
		uint64_t _cp_version(uint32_t start, uint8_t *cp)
		{
			if (!_dev.read(start, cp))
				return 0;

			uint32_t const crc_offset = le32(cp + 164);
			if (crc_offset < 192 || crc_offset > BLOCK_SIZE - 4
			 || le32(cp + crc_offset) != crc32(cp, crc_offset))
				return 0;

			uint64_t const version = le64(cp);
			uint32_t const total   = le32(cp + 136);
			if (total < 2 || total > _blocks_per_seg)
				return 0;

			/* the last block of the pack is a copy with the same version */
			uint8_t last[BLOCK_SIZE];
			if (!_dev.read(start + total - 1, last) || le64(last) != version
			 || le32(last + crc_offset) != crc32(last, crc_offset))
				return 0;

			return version;
		}

		bool _checkpoint()
		{
			uint8_t *other = _cp_other;

			uint64_t const v1 = _cp_version(_cp_blkaddr, _cp);
			uint64_t const v2 = _cp_version(_cp_blkaddr + _blocks_per_seg, other);

			uint32_t start = _cp_blkaddr;
			if (!v1 && !v2)
				return false;
			if (v2 > v1) {
				for (unsigned i = 0; i < BLOCK_SIZE; i++) _cp[i] = other[i];
				start = _cp_blkaddr + _blocks_per_seg;
			}

			uint32_t const flags        = le32(_cp + 132);
			uint32_t const total        = le32(_cp + 136);
			uint32_t const start_sum    = le32(_cp + 140);
			uint32_t const sit_bm_size  = le32(_cp + 156);
			uint32_t const nat_bm_size  = le32(_cp + 160);

			/* the NAT version bitmap (__bitmap_ptr) */
			if (flags & CP_LARGE_NAT_BITMAP_FLAG)
				_nat_bitmap_offset = 192 + 4;
			else if (_cp_payload > 0)
				_nat_bitmap_offset = 192;
			else
				_nat_bitmap_offset = 192 + sit_bm_size;
			_nat_bitmap_size = nat_bm_size;

			if (_nat_bitmap_offset + _nat_bitmap_size > BLOCK_SIZE)
				return false;

			/* the NAT journal of the hot data summary */
			uint8_t sum[BLOCK_SIZE];
			uint8_t const *journal = nullptr;
			if (flags & CP_COMPACT_SUM_FLAG) {
				if (!_dev.read(start + start_sum, sum)) return false;
				journal = sum;
			} else {
				bool const node_sums = flags & (CP_UMOUNT_FLAG | CP_FASTBOOT_FLAG);
				uint32_t const base  = node_sums ? 6 : 3;
				if (!_dev.read(start + total - (base + 1) + 0, sum)) return false;
				journal = sum + ENTRIES_IN_SUM*SUMMARY_SIZE;
			}

			_nat_journal_count = le16(journal);
			if (_nat_journal_count > NAT_JOURNAL_ENTRIES)
				return false;

			for (unsigned i = 0; i < _nat_journal_count; i++) {
				uint8_t const *e = journal + 2 + i*(4 + NAT_ENTRY_SIZE);
				_nat_journal[i] = { .nid        = le32(e),
				                    .block_addr = le32(e + 4 + 5) };
			}
			return true;
		}

		bool _nat_bit(uint32_t nr) const
		{
			if (nr/8 >= _nat_bitmap_size) return false;
			return _cp[_nat_bitmap_offset + nr/8] & (0x80 >> (nr % 8));
		}

		/**
		 * Block address of node 'nid', 0 if none
		 */
		uint32_t _node_addr(uint32_t nid)
		{
			for (unsigned i = 0; i < _nat_journal_count; i++)
				if (_nat_journal[i].nid == nid)
					return _nat_journal[i].block_addr;

			uint32_t const block_off = nid / NAT_ENTRY_PER_BLOCK;
			uint32_t const seg_off   = block_off >> _log_blocks_per_seg;
			uint64_t addr = _nat_blkaddr
			              + (uint64_t(seg_off) << _log_blocks_per_seg << 1)
			              + (block_off & (_blocks_per_seg - 1));
			if (_nat_bit(block_off))
				addr += _blocks_per_seg;

			uint8_t nat[BLOCK_SIZE];
			if (!_dev.read(addr, nat))
				return 0;

			return le32(nat + (nid % NAT_ENTRY_PER_BLOCK)*NAT_ENTRY_SIZE + 5);
		}

		/**
		 * Read node 'nid' into buffer 'slot', checking its footer
		 */
		bool _node(unsigned slot, uint32_t nid)
		{
			uint32_t const addr = _node_addr(nid);
			if (addr == NULL_ADDR || addr == NEW_ADDR || !_read(slot, addr))
				return false;

			/* footer: nid, ino, flag, cp_ver, next_blkaddr */
			return le32(_buf[slot] + BLOCK_SIZE - 24) == nid;
		}

		struct Layout
		{
			uint8_t  inline_flags;
			uint32_t flags;
			unsigned extra;        /* addresses taken by the extra attributes */
			unsigned xattr;        /* addresses taken by inline xattrs */
		};

		Layout _layout(uint8_t const *n) const
		{
			Layout l { .inline_flags = n[3], .flags = le32(n + 80),
			           .extra = 0, .xattr = 0 };

			if (l.inline_flags & EXTRA_ATTR)
				l.extra = le16(n + I_ADDR_OFFSET) / 4;

			if (_feature & FEATURE_FLEXIBLE_INLINE_XATTR) {
				if (l.inline_flags & EXTRA_ATTR)
					l.xattr = le16(n + I_ADDR_OFFSET + 2);
			} else if (l.inline_flags & (INLINE_XATTR | INLINE_DENTRY))
				l.xattr = DEFAULT_INLINE_XATTR_ADDRS;

			return l;
		}

		static Type _type(uint16_t mode)
		{
			switch (mode & 0170000) {
			case 0100000: return Type::FILE;
			case 0040000: return Type::DIRECTORY;
			case 0120000: return Type::SYMLINK;
			}
			return Type::OTHER;
		}

		/**
		 * Address of the data block 'index' of the inode in buffer 0
		 *
		 * Uses buffer 1 for direct and indirect nodes and reads the inode
		 * into buffer 0 again. Returns NULL_ADDR for a hole.
		 */
		uint32_t _data_addr(uint32_t ino, uint64_t index)
		{
			if (!_node(0, ino)) return NULL_ADDR;

			Layout const l = _layout(_buf[0]);
			/* the inline xattrs take the last addresses (addrs_per_page) */
			uint64_t const in_inode = DEF_ADDRS_PER_INODE - l.extra - l.xattr;

			if (index < in_inode)
				return le32(_buf[0] + I_ADDR_OFFSET + 4*(l.extra + index));

			index -= in_inode;

			uint32_t nids[DEF_NIDS_PER_INODE];
			for (unsigned i = 0; i < DEF_NIDS_PER_INODE; i++)
				nids[i] = le32(_buf[0] + I_NID_OFFSET + 4*i);

			auto direct = [&] (uint32_t nid, uint64_t i) -> uint32_t {
				if (!nid || !_node(1, nid)) return NULL_ADDR;
				return le32(_buf[1] + 4*i); };

			auto indirect = [&] (uint32_t nid, uint64_t i) -> uint32_t {
				if (!nid || !_node(1, nid)) return 0;
				return le32(_buf[1] + 4*i); };

			/* two direct nodes */
			for (unsigned d = 0; d < 2; d++) {
				if (index < ADDRS_PER_BLOCK) return direct(nids[d], index);
				index -= ADDRS_PER_BLOCK;
			}

			/* two indirect nodes */
			uint64_t const per_ind = uint64_t(NIDS_PER_BLOCK)*ADDRS_PER_BLOCK;
			for (unsigned d = 2; d < 4; d++) {
				if (index < per_ind)
					return direct(indirect(nids[d], index / ADDRS_PER_BLOCK),
					              index % ADDRS_PER_BLOCK);
				index -= per_ind;
			}

			/* the double-indirect node */
			if (index < per_ind*NIDS_PER_BLOCK) {
				uint32_t const ind = indirect(nids[4], index / per_ind);
				index %= per_ind;
				return direct(indirect(ind, index / ADDRS_PER_BLOCK),
				              index % ADDRS_PER_BLOCK);
			}
			return NULL_ADDR;
		}

		/**
		 * Call 'fn(name, len, ino, file_type)' for the dentries of a slot array
		 */
		static bool _dentries(uint8_t const *bitmap, uint8_t const *dentry,
		                      uint8_t const *names, unsigned max, auto const &fn)
		{
			for (unsigned i = 0; i < max; ) {
				if (!(bitmap[i/8] & (1u << (i % 8)))) { i++; continue; }

				uint8_t const *d   = dentry + i*SIZE_OF_DIR_ENTRY;
				uint32_t const ino = le32(d + 4);
				unsigned const len = le16(d + 8);
				unsigned const slots = (len + SLOT_LEN - 1) / SLOT_LEN;

				if (!len || len > NAME_LEN || i + slots > max)
					return true;   /* corrupt, end the block */

				if (fn((char const *)(names + i*SLOT_LEN), len, ino, d[10]))
					return false;

				i += slots;
			}
			return true;
		}

	public:

		Volume(Device &dev) : _dev(dev) { }

		bool mount()
		{
			uint8_t b[BLOCK_SIZE];

			_block_count = ~0ULL;
			if (!_dev.read(0, b) || !_superblock(b)) {
				/* the backup superblock is in block 1 */
				if (!_dev.read(1, b) || !_superblock(b))
					return false;
			}
			_mounted = _checkpoint();
			return _mounted;
		}

		uint32_t root() const { return _root_ino; }

		bool inode(uint32_t ino, Inode &out)
		{
			if (!_mounted || !_node(0, ino))
				return false;

			uint8_t const *n = _buf[0];

			/* an inode's footer names itself as 'ino' */
			if (le32(n + BLOCK_SIZE - 20) != ino)
				return false;

			uint16_t const mode = le16(n);
			out = Inode { .ino   = ino,
			              .type  = _type(mode),
			              .mode  = mode,
			              .size  = le64(n + 16),
			              .mtime = le64(n + 48) };
			return true;
		}

		/**
		 * Call 'fn(name, len, ino, file_type)' for each entry of directory
		 * 'dir' (with "." and ".."), until 'fn' returns true
		 */
		bool for_each_dirent(uint32_t dir, auto const &fn)
		{
			Inode d { };
			if (!inode(dir, d) || d.type != Type::DIRECTORY)
				return false;

			Layout const l = _layout(_buf[0]);

			if (l.inline_flags & INLINE_DENTRY) {
				unsigned const max_inline =
					4*(DEF_ADDRS_PER_INODE - l.extra - l.xattr - 1);
				unsigned const nr = max_inline*8 / ((SIZE_OF_DIR_ENTRY + SLOT_LEN)*8 + 1);
				unsigned const bitmap_size = (nr + 7) / 8;
				unsigned const reserved = max_inline
				                        - ((SIZE_OF_DIR_ENTRY + SLOT_LEN)*nr + bitmap_size);

				/* a copy: 'fn' may use the buffers */
				uint8_t *data = _dir_buf;
				uint8_t const *src = _buf[0] + I_ADDR_OFFSET + 4*(l.extra + 1);
				for (unsigned i = 0; i < max_inline; i++) data[i] = src[i];

				uint8_t const *dentry = data + bitmap_size + reserved;
				_dentries(data, dentry, dentry + nr*SIZE_OF_DIR_ENTRY, nr, fn);
				return true;
			}

			uint64_t const blocks = (d.size + BLOCK_SIZE - 1) / BLOCK_SIZE;
			for (uint64_t b = 0; b < blocks; b++) {
				uint32_t const addr = _data_addr(dir, b);
				if (addr == NULL_ADDR || addr == NEW_ADDR || addr == COMPRESS_ADDR)
					continue;

				uint8_t *data = _dir_buf;
				if (!_dev.read(addr, data))
					return false;

				uint8_t const *dentry = data + DENTRY_BITMAP_SIZE + DENTRY_RESERVED;
				if (!_dentries(data, dentry,
				               dentry + NR_DENTRY_IN_BLOCK*SIZE_OF_DIR_ENTRY,
				               NR_DENTRY_IN_BLOCK, fn))
					return true;
			}
			return true;
		}

		/**
		 * Inode number of the entry 'name' (of 'len' bytes) in 'dir', 0 if none
		 */
		uint32_t lookup(uint32_t dir, char const *name, size_t len)
		{
			uint32_t found = 0;
			for_each_dirent(dir, [&] (char const *n, unsigned l, uint32_t ino, uint8_t) {
				if (l != len) return false;
				for (unsigned i = 0; i < l; i++)
					if (n[i] != name[i]) return false;
				found = ino;
				return true;
			});
			return found;
		}

		/**
		 * Inode number of 'path' (absolute, symbolic links are not followed),
		 * 0 if none
		 */
		uint32_t lookup(char const *path)
		{
			uint32_t ino = _root_ino;
			while (*path) {
				while (*path == '/') path++;
				if (!*path) break;

				size_t len = 0;
				while (path[len] && path[len] != '/') len++;

				ino = lookup(ino, path, len);
				if (!ino) return 0;
				path += len;
			}
			return ino;
		}

		/**
		 * Read up to 'n' bytes at 'offset' of the file or link 'ino'
		 *
		 * \return  number of bytes read, -1 on an error or a file that is
		 *          encrypted or compressed
		 */
		long read(uint32_t ino, uint64_t offset, uint8_t *dst, size_t n)
		{
			Inode f { };
			if (!inode(ino, f) || f.type == Type::DIRECTORY)
				return -1;

			Layout const l = _layout(_buf[0]);
			if (l.flags & (ENCRYPT_FL | COMPR_FL))
				return -1;

			if (offset >= f.size) return 0;
			if (n > f.size - offset) n = size_t(f.size - offset);

			if (l.inline_flags & INLINE_DATA) {
				uint64_t const max_inline =
					4*(DEF_ADDRS_PER_INODE - l.extra - l.xattr - 1);
				if (offset + n > max_inline) return -1;
				uint8_t const *src = _buf[0] + I_ADDR_OFFSET + 4*(l.extra + 1);
				for (size_t i = 0; i < n; i++) dst[i] = src[offset + i];
				return long(n);
			}

			size_t done = 0;
			while (done < n) {
				uint64_t const pos   = offset + done;
				uint64_t const index = pos / BLOCK_SIZE;
				size_t   const in    = size_t(pos % BLOCK_SIZE);
				size_t   const count = (n - done < BLOCK_SIZE - in)
				                     ? n - done : BLOCK_SIZE - in;

				uint32_t const addr = _data_addr(ino, index);
				if (addr == COMPRESS_ADDR)
					return -1;

				if (addr == NULL_ADDR || addr == NEW_ADDR) {
					for (size_t i = 0; i < count; i++) dst[done + i] = 0;
				} else {
					if (!_read(2, addr)) return -1;
					for (size_t i = 0; i < count; i++) dst[done + i] = _buf[2][in + i];
				}
				done += count;
			}
			return long(done);
		}
};

#endif /* _F2FS_H_ */
