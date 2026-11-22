/*
 * \brief  Android logical-partition metadata ("super" partition, liblp)
 * \author Ivan Loskutov
 * \date   2026-10-27
 *
 * Layout of a super partition (all numbers little endian):
 *
 *   byte 0     4096 reserved bytes
 *   byte 4096  geometry (struct of 52 bytes in a 4096-byte block), and
 *   byte 8192  its backup copy
 *   byte 12288 metadata slot 0, slot 1, ... (each 'metadata_max_size'
 *              bytes), then the backup copies of all slots
 *
 * A metadata slot is a header (128 bytes in version 10.0/10.1, 256 in
 * 10.2) followed by four tables (partitions, extents, groups, block
 * devices) placed by the header's table descriptors. Geometry, header
 * and tables carry SHA-256 checksums. The slot of A/B slot 'a' is 0.
 *
 * Header-only and free of Genode and libc includes (host tests).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__MUESLIOS__LP_METADATA_H_
#define _INCLUDE__MUESLIOS__LP_METADATA_H_

#include <mueslios/sha256.h>

namespace Mueslios::Lp {

	using u8  = unsigned char;
	using u16 = unsigned short;
	using u32 = unsigned int;
	using u64 = unsigned long long;

	enum : u64 {
		SECTOR_SIZE     = 512,
		RESERVED_BYTES  = 4096,
		GEOMETRY_SIZE   = 4096,
		GEOMETRY_OFFSET = RESERVED_BYTES,
		METADATA_OFFSET = RESERVED_BYTES + 2*GEOMETRY_SIZE,
	};

	enum : u32 {
		GEOMETRY_MAGIC   = 0x616c4467,
		HEADER_MAGIC     = 0x414c5030,
		MAJOR_VERSION    = 10,
		MINOR_MAX        = 2,
		GEOMETRY_STRUCT  = 52,
		HEADER_V1_0_SIZE = 128,
		HEADER_V1_2_SIZE = 256,
		PARTITION_ENTRY  = 52,
		EXTENT_ENTRY     = 24,
		NAME_LEN         = 36,

		ATTR_READONLY      = 1u << 0,
		ATTR_SLOT_SUFFIXED = 1u << 1,
		ATTR_UPDATED       = 1u << 2,
		ATTR_DISABLED      = 1u << 3,

		TARGET_LINEAR = 0,
		TARGET_ZERO   = 1,
	};

	static inline u16 le16(u8 const *p) { return u16(p[0] | (p[1] << 8)); }
	static inline u32 le32(u8 const *p) {
		return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) | (u32(p[3]) << 24); }
	static inline u64 le64(u8 const *p) { return u64(le32(p)) | (u64(le32(p + 4)) << 32); }

	enum class Error {
		NONE, SHORT_BUFFER, GEOMETRY_MAGIC, GEOMETRY_CHECKSUM, GEOMETRY_VALUES,
		HEADER_MAGIC, HEADER_VERSION, HEADER_SIZE, HEADER_CHECKSUM,
		TABLES_SIZE, TABLES_CHECKSUM, TABLE_BOUNDS, EXTENT_INDEX };

	static inline char const *string(Error e)
	{
		switch (e) {
		case Error::NONE:              return "ok";
		case Error::SHORT_BUFFER:      return "buffer too short";
		case Error::GEOMETRY_MAGIC:    return "no geometry magic";
		case Error::GEOMETRY_CHECKSUM: return "geometry checksum mismatch";
		case Error::GEOMETRY_VALUES:   return "geometry values invalid";
		case Error::HEADER_MAGIC:      return "no metadata header magic";
		case Error::HEADER_VERSION:    return "unsupported metadata version";
		case Error::HEADER_SIZE:       return "metadata header size invalid";
		case Error::HEADER_CHECKSUM:   return "metadata header checksum mismatch";
		case Error::TABLES_SIZE:       return "metadata tables size invalid";
		case Error::TABLES_CHECKSUM:   return "metadata tables checksum mismatch";
		case Error::TABLE_BOUNDS:      return "metadata table out of bounds";
		case Error::EXTENT_INDEX:      return "partition extents out of bounds";
		}
		return "?";
	}

	/**
	 * True if 'len' bytes at 'data' hash to 'expected' when the 32 bytes at
	 * 'sum_offset' (the stored checksum) are taken as zero
	 */
	static inline bool checksum_ok(u8 const *data, u32 len, u32 sum_offset,
	                               u8 const *expected)
	{
		static u8 const zero[Sha256::DIGEST_SIZE] { };
		Sha256 sha;
		sha.update(data, sum_offset);
		sha.update(zero, sizeof(zero));
		sha.update(data + sum_offset + sizeof(zero), len - sum_offset - sizeof(zero));
		u8 digest[Sha256::DIGEST_SIZE];
		sha.finish(digest);
		for (unsigned i = 0; i < Sha256::DIGEST_SIZE; i++)
			if (digest[i] != expected[i]) return false;
		return true;
	}

	struct Geometry;
	struct Extent;
	struct Partition;
	class  Metadata;
	struct View;

	enum class Servable {
		YES, EMPTY, UPDATED, DISABLED, NOT_LINEAR, OTHER_DEVICE, FRAGMENTED,
		UNALIGNED };

	static inline char const *string(Servable s)
	{
		switch (s) {
		case Servable::YES:          return "served";
		case Servable::EMPTY:        return "no extents";
		case Servable::UPDATED:      return "update in flight (attribute 'updated')";
		case Servable::DISABLED:     return "disabled";
		case Servable::NOT_LINEAR:   return "extent of a type other than linear";
		case Servable::OTHER_DEVICE: return "extent on another block device";
		case Servable::FRAGMENTED:   return "extents not contiguous";
		case Servable::UNALIGNED:    return "extents not aligned to the block size";
		}
		return "?";
	}
}


struct Mueslios::Lp::Geometry
{
	u32 metadata_max_size   = 0;
	u32 metadata_slot_count = 0;
	u32 logical_block_size  = 0;

	/**
	 * Parse the geometry block ('len' bytes read at GEOMETRY_OFFSET)
	 */
	Error parse(u8 const *buf, u64 len)
	{
		if (len < GEOMETRY_STRUCT)       return Error::SHORT_BUFFER;
		if (le32(buf) != GEOMETRY_MAGIC) return Error::GEOMETRY_MAGIC;

		u32 const struct_size = le32(buf + 4);
		if (struct_size < GEOMETRY_STRUCT || struct_size > len)
			return Error::GEOMETRY_VALUES;
		if (!checksum_ok(buf, struct_size, 8, buf + 8))
			return Error::GEOMETRY_CHECKSUM;

		metadata_max_size   = le32(buf + 40);
		metadata_slot_count = le32(buf + 44);
		logical_block_size  = le32(buf + 48);

		if (!metadata_max_size || metadata_max_size % SECTOR_SIZE
		 || !metadata_slot_count || !logical_block_size
		 || logical_block_size % SECTOR_SIZE)
			return Error::GEOMETRY_VALUES;

		return Error::NONE;
	}

	/**
	 * Byte offset of the primary copy of metadata slot 'slot'
	 */
	u64 slot_offset(unsigned slot) const {
		return METADATA_OFFSET + u64(slot)*metadata_max_size; }
};


struct Mueslios::Lp::Extent
{
	u64 num_sectors;
	u32 target_type;
	u64 target_data;    /* first sector on the block device */
	u32 target_source;  /* index of the block device, 0 = super itself */
};


struct Mueslios::Lp::Partition
{
	char name[NAME_LEN + 1];
	u32  attributes;
	u32  first_extent;
	u32  num_extents;
};


/**
 * The device range of a partition, in bytes relative to the start of super
 */
struct Mueslios::Lp::View
{
	u64 offset = 0;
	u64 size   = 0;
};


class Mueslios::Lp::Metadata
{
	private:

		u8 const *_tables = nullptr;
		u32 _partitions_offset = 0, _partitions_count = 0, _partition_size = 0;
		u32 _extents_offset    = 0, _extents_count    = 0, _extent_size    = 0;

		static bool _table_ok(u32 offset, u32 count, u32 entry, u32 min_entry,
		                      u32 tables_size)
		{
			if (count && entry < min_entry) return false;
			u64 const end = u64(offset) + u64(count)*entry;
			return end <= tables_size;
		}

	public:

		/**
		 * Parse one metadata slot ('len' bytes read at the slot offset)
		 *
		 * The buffer must stay valid as long as the object is used.
		 */
		Error parse(u8 const *buf, u64 len)
		{
			if (len < HEADER_V1_0_SIZE)    return Error::SHORT_BUFFER;
			if (le32(buf) != HEADER_MAGIC) return Error::HEADER_MAGIC;

			u16 const major = le16(buf + 4), minor = le16(buf + 6);
			if (major != MAJOR_VERSION || minor > MINOR_MAX)
				return Error::HEADER_VERSION;

			u32 const header_size = le32(buf + 8);
			u32 const expected    = (minor >= 2) ? HEADER_V1_2_SIZE : HEADER_V1_0_SIZE;
			if (header_size != expected || header_size > len)
				return Error::HEADER_SIZE;
			if (!checksum_ok(buf, header_size, 12, buf + 12))
				return Error::HEADER_CHECKSUM;

			u32 const tables_size = le32(buf + 44);
			if (u64(header_size) + tables_size > len)
				return Error::TABLES_SIZE;

			Sha256 sha;
			sha.update(buf + header_size, tables_size);
			u8 digest[Sha256::DIGEST_SIZE];
			sha.finish(digest);
			for (unsigned i = 0; i < Sha256::DIGEST_SIZE; i++)
				if (digest[i] != buf[48 + i]) return Error::TABLES_CHECKSUM;

			u8 const *d = buf + 80;  /* table descriptors */
			_partitions_offset = le32(d +  0);
			_partitions_count  = le32(d +  4);
			_partition_size    = le32(d +  8);
			_extents_offset    = le32(d + 12);
			_extents_count     = le32(d + 16);
			_extent_size       = le32(d + 20);

			if (!_table_ok(_partitions_offset, _partitions_count, _partition_size,
			               PARTITION_ENTRY, tables_size)
			 || !_table_ok(_extents_offset, _extents_count, _extent_size,
			               EXTENT_ENTRY, tables_size))
				return Error::TABLE_BOUNDS;

			_tables = buf + header_size;

			for (u32 i = 0; i < _partitions_count; i++) {
				Partition const p = partition(i);
				if (u64(p.first_extent) + p.num_extents > _extents_count)
					return Error::EXTENT_INDEX;
			}
			return Error::NONE;
		}

		u32 partition_count() const { return _partitions_count; }

		Partition partition(u32 i) const
		{
			u8 const *e = _tables + _partitions_offset + u64(i)*_partition_size;
			Partition p { };
			for (unsigned c = 0; c < NAME_LEN && e[c]; c++)
				p.name[c] = char(e[c]);
			p.attributes   = le32(e + 36);
			p.first_extent = le32(e + 40);
			p.num_extents  = le32(e + 44);
			return p;
		}

		Extent extent(u32 i) const
		{
			u8 const *e = _tables + _extents_offset + u64(i)*_extent_size;
			return Extent { .num_sectors   = le64(e),
			                .target_type   = le32(e + 8),
			                .target_data   = le64(e + 12),
			                .target_source = le32(e + 20) };
		}

		/**
		 * Call 'fn(Partition const &)' for each partition
		 */
		void for_each_partition(auto const &fn) const
		{
			for (u32 i = 0; i < _partitions_count; i++)
				fn(partition(i));
		}

		/**
		 * Whether partition 'p' can be served as one read-only range of
		 * super with blocks of 'block_size' bytes, and the range
		 *
		 * Consecutive linear extents that are contiguous on the device
		 * count as one range.
		 */
		Servable servable(Partition const &p, u64 block_size, View &view) const
		{
			if (p.attributes & ATTR_UPDATED)  return Servable::UPDATED;
			if (p.attributes & ATTR_DISABLED) return Servable::DISABLED;
			if (!p.num_extents)               return Servable::EMPTY;

			u64 start = 0, sectors = 0;
			for (u32 i = 0; i < p.num_extents; i++) {
				Extent const x = extent(p.first_extent + i);
				if (x.target_type != TARGET_LINEAR) return Servable::NOT_LINEAR;
				if (x.target_source != 0)            return Servable::OTHER_DEVICE;
				if (i == 0)
					start = x.target_data;
				else if (x.target_data != start + sectors)
					return Servable::FRAGMENTED;
				sectors += x.num_sectors;
			}

			view.offset = start*SECTOR_SIZE;
			view.size   = sectors*SECTOR_SIZE;

			if (!block_size || view.offset % block_size || view.size % block_size)
				return Servable::UNALIGNED;

			return Servable::YES;
		}
};

#endif /* _INCLUDE__MUESLIOS__LP_METADATA_H_ */
