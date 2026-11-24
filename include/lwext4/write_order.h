/*
 * \brief  Where lwext4's writes need a flush of the device in between
 * \author Ivan Loskutov
 * \date   2026-11-20
 *
 * lwext4 has no notion of a flush: it writes the journal records of a
 * transaction, its commit block, the blocks in place (checkpoint) and the
 * new start of the log (the journal superblock), and relies on the device
 * keeping that order. A device with a volatile write cache does not keep
 * it unless it is flushed in between. The orders that matter are the ones
 * of JBD2, which Linux enforces with flushes at the same points:
 *
 * - everything before a commit block (records, revokes, file content
 *   written in place) is on the medium before the commit block,
 * - the commit block before what follows it (the checkpoint),
 * - everything before a journal superblock (the checkpoint) before the
 *   superblock, which moves the start of the log,
 * - the journal superblock before what follows it (records that reuse
 *   the freed part of the log).
 *
 * So the device is flushed before and after each write of a commit block
 * or a journal superblock, and not after other writes. Both are told by
 * their header: the JBD2 magic and the block type (records that happen to
 * start with the magic are escaped in the journal; file content that does
 * costs one flush more, nothing else). Writes are cut into 4 KiB pieces
 * for this, the block size of the file systems here.
 *
 * What an operation wrote without a commit (file content over blocks the
 * file has, no metadata changed) is flushed by 'flush_pending' when the
 * operation ends.
 *
 * Header-only and free of Genode includes, so the same code runs in the
 * host test src/lib/lwext4/test (power cuts on a volatile cache).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _INCLUDE__LWEXT4__WRITE_ORDER_H_
#define _INCLUDE__LWEXT4__WRITE_ORDER_H_

namespace Lwext4 { class Write_order; }


class Lwext4::Write_order
{
	public:

		using size_t   = decltype(sizeof(0));
		using uint64_t = unsigned long long;

		enum { PIECE = 4096 };

		enum : unsigned {
			JOURNAL_MAGIC  = 0xc03b3998,
			JOURNAL_COMMIT = 2,
			JOURNAL_SB_V1  = 3,
			JOURNAL_SB_V2  = 4,
		};

		static unsigned be32(unsigned char const *p)
		{
			return unsigned(p[0]) << 24 | unsigned(p[1]) << 16
			     | unsigned(p[2]) << 8  | unsigned(p[3]);
		}

		/* a commit block or a journal superblock */
		static bool barrier(unsigned char const *piece)
		{
			if (be32(piece) != JOURNAL_MAGIC) return false;
			unsigned const type = be32(piece + 4);
			return type == JOURNAL_COMMIT || type == JOURNAL_SB_V1
			    || type == JOURNAL_SB_V2;
		}

	private:

		bool _unflushed = false;   /* written since the last flush */

	public:

		/**
		 * Write 'count' blocks of 'bs' bytes from 'src' to block 'nr'
		 *
		 * \param write_fn  'bool (uint64_t nr, size_t count, char const *)'
		 * \param flush_fn  'bool ()', the device's flush
		 */
		bool write(uint64_t nr, size_t count, char const *src, size_t bs,
		           auto const &write_fn, auto const &flush_fn)
		{
			size_t const per_piece = (bs < PIECE) ? PIECE/bs : 1;

			auto is_barrier = [&] (size_t i) {
				return barrier((unsigned char const *)src + i*bs); };

			auto flush = [&] {
				if (!flush_fn()) return false;
				_unflushed = false;
				return true;
			};

			size_t i = 0;
			while (i < count) {

				size_t const n = (count - i < per_piece) ? count - i : per_piece;

				if (is_barrier(i)) {
					if (_unflushed && !flush())             return false;
					if (!write_fn(nr + i, n, src + i*bs))   return false;
					_unflushed = true;
					if (!flush())                           return false;
					i += n;
					continue;
				}

				/* up to the next barrier, piece by piece */
				size_t j = i + n;
				while (j < count && !is_barrier(j))
					j = (count - j < per_piece) ? count : j + per_piece;

				if (!write_fn(nr + i, j - i, src + i*bs)) return false;
				_unflushed = true;
				i = j;
			}
			return true;
		}

		/**
		 * Flush what was written since the last flush, at the end of an
		 * operation
		 */
		bool flush_pending(auto const &flush_fn)
		{
			if (!_unflushed) return true;
			if (!flush_fn()) return false;
			_unflushed = false;
			return true;
		}

		/**
		 * The device was flushed by other means ('sync')
		 */
		void flushed() { _unflushed = false; }
};

#endif /* _INCLUDE__LWEXT4__WRITE_ORDER_H_ */
