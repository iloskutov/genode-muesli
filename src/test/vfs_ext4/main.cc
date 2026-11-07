/*
 * \brief  Read every file of a file system twice, in small and large pieces
 * \author Ivan Loskutov
 * \date   2026-11-07
 *
 * Walks the tree below "/", reads each regular file in pieces of 4 KiB and
 * of 1 MiB, and logs its size and CRC-32 (zlib's). The two reads must give
 * the same bytes, and as many as 'stat' reports. A symlink is logged with
 * its target and not followed. Ends with "vfs_ext4: PASS" or "vfs_ext4: FAIL".
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint32_t crc_table[256];

static void crc_init()
{
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t c = i;
		for (int k = 0; k < 8; k++)
			c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
		crc_table[i] = c;
	}
}

static uint32_t crc_update(uint32_t crc, unsigned char const *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		crc = crc_table[(crc ^ p[i]) & 0xff] ^ (crc >> 8);
	return crc;
}

enum { SMALL = 4096, LARGE = 1024*1024 };

static unsigned char *buffer;

static unsigned long long files, bytes, failures;


struct Read { bool ok; unsigned long long size; uint32_t crc; };

static Read read_file(char const *path, size_t piece)
{
	int const fd = open(path, O_RDONLY);
	if (fd < 0)
		return { false, 0, 0 };

	Read r { true, 0, 0xffffffffu };
	for (;;) {
		ssize_t const n = read(fd, buffer, piece);
		if (n < 0) { r.ok = false; break; }
		if (n == 0) break;
		r.crc   = crc_update(r.crc, buffer, (size_t)n);
		r.size += (unsigned long long)n;
	}
	r.crc ^= 0xffffffffu;
	close(fd);
	return r;
}


static void check_file(char const *path, struct stat const &st)
{
	Read const small = read_file(path, SMALL);
	Read const large = read_file(path, LARGE);

	bool const ok = small.ok && large.ok
	             && small.size == (unsigned long long)st.st_size
	             && large.size == small.size && large.crc == small.crc;

	if (ok)
		printf("%s size=%llu crc=%08x\n", path, small.size, small.crc);
	else {
		printf("%s FAIL stat=%lld 4K: ok=%d size=%llu crc=%08x"
		       " 1M: ok=%d size=%llu crc=%08x\n", path, (long long)st.st_size,
		       small.ok, small.size, small.crc, large.ok, large.size, large.crc);
		failures++;
	}
	files++;
	bytes += small.size;
}


static void walk(char const *dir_path)
{
	DIR *dir = opendir(dir_path);
	if (!dir) {
		printf("%s FAIL opendir\n", dir_path);
		failures++;
		return;
	}

	while (struct dirent *e = readdir(dir)) {

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;

		char path[1024];
		snprintf(path, sizeof(path), "%s%s%s", dir_path,
		         strcmp(dir_path, "/") ? "/" : "", e->d_name);

		struct stat st { };
		if (lstat(path, &st) != 0) {
			printf("%s FAIL lstat\n", path);
			failures++;
			continue;
		}

		if (S_ISDIR(st.st_mode))
			walk(path);
		else if (S_ISLNK(st.st_mode)) {
			char target[1024] { };
			ssize_t const n = readlink(path, target, sizeof(target) - 1);
			printf("%s -> %s\n", path, n >= 0 ? target : "(readlink failed)");
		}
		else if (S_ISREG(st.st_mode))
			check_file(path, st);
	}
	closedir(dir);
}


int main(int, char **)
{
	crc_init();
	buffer = (unsigned char *)malloc(LARGE);

	walk("/");

	printf("vfs_ext4: %llu files, %llu bytes, %llu failed\n", files, bytes, failures);
	printf("vfs_ext4: %s\n", (failures || !files) ? "FAIL" : "PASS");
	return 0;
}
