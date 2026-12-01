/*
 * \brief  File access of Löffeli: read, write, parse and edit
 * \author Ivan Loskutov
 * \date   2026-10-24
 *
 * Files are read and written with libc (the shell's VFS: /model, /report).
 * Their content is parsed with 'Genode::Node' (HID or XML) and edited with
 * 'Genode::Hid_edit', the way sculpt_manager edits the model
 * (gems/src/app/sculpt_manager/vfs.h, '_edit').
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _FILES_H_
#define _FILES_H_

/* Genode includes */
#include <base/node.h>
#include <os/hid_edit.h>

/* libc includes */
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* local includes */
#include <args.h>

namespace Loeffeli {

	/**
	 * Make directory 'path' and its parents, as 'mkdir -p'
	 */
	static inline bool make_dirs(char const *path)
	{
		char buf[256];
		if (strlen(path) >= sizeof(buf))
			return false;
		strcpy(buf, path);
		for (char *p = buf + 1; ; p++) {
			bool const end = (*p == 0);
			if (*p == '/' || end) {
				*p = 0;
				if (mkdir(buf, 0700) != 0 && errno != EEXIST)
					return false;
				if (end)
					return true;
				*p = '/';
			}
		}
	}

	using Genode::Node;
	using Genode::Span;
	using Genode::Hid_edit;
	using Genode::size_t;

	struct Malloc_allocator;
	class  Buffer;
	struct Stdout_output;

	bool read_file(char const *path, Buffer &);
	bool write_file(char const *path, Span const &);
}


/**
 * 'Genode::Allocator' over libc's malloc, for 'Hid_edit'
 */
struct Loeffeli::Malloc_allocator : Genode::Allocator
{
	Alloc_result try_alloc(size_t num_bytes) override
	{
		void * const ptr = ::malloc(num_bytes);
		if (!ptr)
			return Genode::Alloc_error::OUT_OF_RAM;
		return { *this, { ptr, num_bytes } };
	}

	void _free(Allocation &a) override { ::free(a.ptr); }

	void free(void *ptr, size_t) override { ::free(ptr); }

	bool need_size_for_free() const override { return false; }

	size_t overhead(size_t) const override { return 0; }
};


/**
 * Growing byte buffer, the content of one file
 */
class Loeffeli::Buffer
{
	private:

		char  *_ptr      = nullptr;
		size_t _size     = 0;
		size_t _capacity = 0;

		/* noncopyable */
		Buffer(Buffer const &);
		Buffer &operator = (Buffer const &);

	public:

		Buffer() { }

		~Buffer() { ::free(_ptr); }

		/**
		 * Make room for at least 'n' more bytes
		 *
		 * \return  false if out of memory
		 */
		bool reserve(size_t n)
		{
			if (_size + n <= _capacity)
				return true;

			size_t capacity = _capacity ? _capacity : 4096;
			while (capacity < _size + n)
				capacity *= 2;

			char * const ptr = (char *)::realloc(_ptr, capacity);
			if (!ptr)
				return false;

			_ptr = ptr; _capacity = capacity;
			return true;
		}

		char  *free_space()      { return _ptr + _size; }
		size_t free_bytes() const { return _capacity - _size; }

		void advance(size_t n) { _size += n; }

		void clear() { _size = 0; }

		char const *start() const { return _ptr; }
		size_t      size()  const { return _size; }

		Span span() const { return { _ptr, _size }; }
};


/**
 * Output for 'Genode::print' to stdout
 */
struct Loeffeli::Stdout_output : Genode::Output
{
	void out_char(char c) override { fputc(c, stdout); }

	void out_string(char const *s, size_t n) override
	{
		fwrite(s, 1, strnlen(s, n), stdout);
	}
};


/**
 * Read the file at 'path' into 'buffer'
 *
 * \return  false if the file is missing, empty or cannot be read
 */
inline bool Loeffeli::read_file(char const *path, Buffer &buffer)
{
	buffer.clear();

	int const fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;

	bool ok = true;
	for (;;) {
		if (!buffer.reserve(4096)) { ok = false; break; }

		ssize_t const n = read(fd, buffer.free_space(), buffer.free_bytes());
		if (n < 0) { ok = false; break; }
		if (n == 0) break;

		buffer.advance(size_t(n));
	}
	close(fd);
	return ok && buffer.size() > 0;
}


/**
 * Replace the content of the file at 'path' by 'bytes'
 *
 * \return  false on error
 */
inline bool Loeffeli::write_file(char const *path, Span const &bytes)
{
	int const fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return false;

	bool ok = true;
	for (size_t pos = 0; pos < bytes.num_bytes; ) {
		ssize_t const n = write(fd, bytes.start + pos, bytes.num_bytes - pos);
		if (n <= 0) { ok = false; break; }
		pos += size_t(n);
	}
	return (close(fd) == 0) && ok;
}


namespace Loeffeli {

	/**
	 * Call 'fn' with the 'Node const &' of the file at 'path'
	 *
	 * \param missing  start of the message if the file is missing or empty,
	 *                 e.g., "no report yet: "
	 * \return         false (message on stderr) if the file is missing,
	 *                 empty or not HID/XML
	 */
	template <typename FN>
	bool with_node(char const *path, char const *missing, FN const &fn)
	{
		Buffer buffer { };
		if (!read_file(path, buffer)) {
			failed(missing, path);
			return false;
		}

		Node const node { buffer.span() };
		if (node.has_type("empty")) {
			failed("cannot parse: ", path);
			return false;
		}

		fn(node);
		return true;
	}

	/**
	 * Edit the HID file at 'path' with 'fn' and write back the result
	 *
	 * \param fn  called with the 'Hid_edit &'
	 * \return    false (message on stderr) if the file is missing or empty
	 *            or the edit failed
	 */
	template <typename FN>
	bool edit_hid(char const *path, FN const &fn)
	{
		Buffer buffer { };
		if (!read_file(path, buffer)) {
			failed("no model file: ", path);
			return false;
		}

		/* headroom for added content, as sculpt_manager's '_edit' */
		size_t const headroom = 16*1024;

		Malloc_allocator alloc { };

		Hid_edit edit { alloc, buffer.size() + headroom,
			[&] (Genode::Byte_range_ptr const &dst) {
				memcpy(dst.start, buffer.start(), buffer.size());
				return buffer.size(); } };

		fn(edit);

		bool ok = false;
		edit.with_result(
			[&] (Span const &s) { ok = write_file(path, s); },
			[&] (Genode::Buffer_error) { },
			[&] (Genode::Alloc_error)  { });

		if (!ok)
			failed("failed to edit ", path);
		return ok;
	}
}

#endif /* _FILES_H_ */
