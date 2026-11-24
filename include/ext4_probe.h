/*
 * \brief  What the first block of a partition says about an ext2/3/4 volume
 * \author Ivan Loskutov
 * \date   2026-10-01
 *
 * Reads nothing but the superblock (1024 bytes at offset 1024 of the
 * volume) and never writes. It is the one place that decides whether a
 * volume may be mounted read-write by the ext4 plug-in: the plug-in, the
 * store's selector and the format tool ask the same code, so they agree.
 *
 * Read-write needs a journal, because the point of the plug-in is a file
 * system that survives a power cut, and a set of features lwext4 handles
 * when writing. What was found by cutting the power at every block write
 * of a store workload on the host:
 *
 *   metadata_csum       lwext4 leaves directory blocks with a wrong
 *                       checksum (e2fsck: "passes checks but fails
 *                       checksum")                             refused
 *   metadata_csum_seed  read (csum_seed.patch), comes with
 *                       metadata_csum                          refused
 *   meta_bg             "unstable" by lwext4's own changelog    refused
 *   mmp, journal_dev, inline_data, encrypt, casefold, ...       refused
 *   no journal (ext2, or ext4 made without one)                 refused
 *
 * A volume that is refused for read-write can still be mounted read-only
 * if lwext4 reads its features (metadata_csum is read, not verified).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__EXT4_PROBE_H_
#define _INCLUDE__EXT4_PROBE_H_

#include <base/output.h>
#include <base/stdint.h>
#include <util/string.h>

namespace Genode_pixel { struct Ext4_superblock; }


struct Genode_pixel::Ext4_superblock
{
	using uint8_t  = Genode::uint8_t;
	using uint16_t = Genode::uint16_t;
	using uint32_t = Genode::uint32_t;
	using uint64_t = Genode::uint64_t;

	enum { OFFSET = 1024, SIZE = 1024, MAGIC = 0xef53 };

	/* feature bits (ext4 disk layout) */
	enum Compat : uint32_t {
		HAS_JOURNAL = 0x4, EXT_ATTR = 0x8, RESIZE_INODE = 0x10, DIR_INDEX = 0x20,
		ORPHAN_FILE = 0x1000 };

	enum Incompat : uint32_t {
		FILETYPE = 0x2, RECOVER = 0x4, JOURNAL_DEV = 0x8, META_BG = 0x10,
		EXTENTS = 0x40, BIT64 = 0x80, MMP = 0x100, FLEX_BG = 0x200,
		CSUM_SEED = 0x2000 };

	enum Ro_compat : uint32_t {
		SPARSE_SUPER = 0x1, LARGE_FILE = 0x2, HUGE_FILE = 0x8, GDT_CSUM = 0x10,
		DIR_NLINK = 0x20, EXTRA_ISIZE = 0x40, METADATA_CSUM = 0x400 };

	/* what lwext4 mounts at all, see ext4_types.h of the port */
	enum : uint32_t {
		INCOMPAT_MOUNTABLE  = FILETYPE | RECOVER | META_BG | EXTENTS | BIT64 | MMP | FLEX_BG
		                    | CSUM_SEED,
		RO_COMPAT_WRITEABLE = SPARSE_SUPER | LARGE_FILE | HUGE_FILE | GDT_CSUM
		                    | DIR_NLINK | EXTRA_ISIZE | METADATA_CSUM };

	/* what the plug-in writes to */
	enum : uint32_t {
		INCOMPAT_RW  = FILETYPE | RECOVER | EXTENTS | BIT64 | FLEX_BG,
		RO_COMPAT_RW = SPARSE_SUPER | LARGE_FILE | HUGE_FILE | GDT_CSUM
		             | DIR_NLINK | EXTRA_ISIZE };

	bool     present        = false;     /* the magic number is there */
	uint32_t block_size     = 0;
	uint64_t blocks         = 0;
	uint32_t compat         = 0;
	uint32_t incompat       = 0;
	uint32_t ro_compat      = 0;
	uint32_t journal_inode  = 0;
	uint32_t journal_device = 0;
	uint16_t state          = 0;
	char     label[17]      { };

	static uint32_t _le32(char const *p)
	{
		auto b = [&] (unsigned i) { return (uint32_t)(uint8_t)p[i]; };
		return b(0) | b(1) << 8 | b(2) << 16 | b(3) << 24;
	}

	static uint16_t _le16(char const *p) { return (uint16_t)(_le32(p) & 0xffff); }

	/**
	 * \param first  the first 2048 bytes of the volume
	 */
	static Ext4_superblock from_bytes(char const *first)
	{
		char const * const sb = first + OFFSET;

		Ext4_superblock r { };
		if (_le16(sb + 0x38) != MAGIC)
			return r;

		uint32_t const log_block_size = _le32(sb + 0x18);
		if (log_block_size > 6)
			return r;

		r.present        = true;
		r.block_size     = 1024u << log_block_size;
		r.state          = _le16(sb + 0x3a);
		r.compat         = _le32(sb + 0x5c);
		r.incompat       = _le32(sb + 0x60);
		r.ro_compat      = _le32(sb + 0x64);
		r.journal_inode  = _le32(sb + 0xe0);
		r.journal_device = _le32(sb + 0xe4);
		r.blocks         = _le32(sb + 0x04);
		if (r.incompat & BIT64)
			r.blocks |= (uint64_t)_le32(sb + 0x150) << 32;

		Genode::memcpy(r.label, sb + 0x78, 16);
		r.label[16] = 0;
		return r;
	}

	bool has_journal()    const { return present && (compat & HAS_JOURNAL) && journal_inode; }
	bool needs_recovery() const { return present && (incompat & RECOVER); }

	bool label_equal(char const *other) const
	{
		return present && !Genode::strcmp(label, other);
	}

	/**
	 * Why lwext4 cannot mount the volume at all, nullptr if it can
	 */
	char const *mount_refusal(Genode::size_t device_block_size) const
	{
		if (!present)                       return "no ext2/3/4 superblock";
		if (incompat & ~INCOMPAT_MOUNTABLE) return "an incompatible feature lwext4 does not know";
		if (block_size < device_block_size || block_size % device_block_size)
			return "file-system blocks smaller than the device's";
		return nullptr;
	}

	/**
	 * Why the volume is not written to, nullptr if it can be mounted
	 * read-write with journal
	 */
	char const *read_write_refusal(Genode::size_t device_block_size) const
	{
		if (char const * const why = mount_refusal(device_block_size))
			return why;

		if (!has_journal())                 return "no journal";
		if (journal_device)                 return "journal on another device";
		if (ro_compat & METADATA_CSUM)      return "feature metadata_csum (lwext4 writes wrong "
		                                           "directory checksums)";
		if (incompat & META_BG)             return "feature meta_bg";
		if (incompat & MMP)                 return "feature mmp";
		if (incompat & ~INCOMPAT_RW)        return "an incompatible feature not verified for writing";
		if (ro_compat & ~RO_COMPAT_RW)      return "a read-only-compatible feature lwext4 does not write";
		return nullptr;
	}

	void print(Genode::Output &out) const
	{
		if (!present) {
			Genode::print(out, "no ext2/3/4 superblock");
			return;
		}
		Genode::print(out, has_journal() ? "ext4" : "ext2/4 without journal", " \"",
		              Genode::Cstring(label), "\", ", blocks, " blocks of ", block_size,
		              " bytes, features ", Genode::Hex(compat), "/", Genode::Hex(incompat),
		              "/", Genode::Hex(ro_compat),
		              needs_recovery() ? ", journal to be replayed" : "");
	}
};

#endif /* _INCLUDE__EXT4_PROBE_H_ */
