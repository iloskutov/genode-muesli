/*
 * \brief  Bandwidth and operation rate of a file system
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * Runs on the file system mounted at "/" of the component's VFS, e.g., an
 * ext4 plug-in on a Block session, and logs one line per test:
 *
 *   fs_bench: <test> <chunk> <MiB/s or ops/s> <ms>
 *
 * cold_read   reads /cold.bin (put on the volume before, never touched in
 *             this run) sequentially, in chunks of 1 MiB
 * write       writes a new file of file_mib sequentially in chunks of
 *             4 KiB, 64 KiB, 1 MiB, then fsync: the time includes the fsync
 * read        reads that file back in the same chunks (the file system's
 *             cache may hold it)
 * rand_read   4 KiB at random offsets of /cold.bin, RANDOM_OPS reads
 * rand_write  4 KiB at random offsets of a file_mib file, RANDOM_OPS
 *             writes, then fsync
 * create      FILES files of 4 KiB in a new directory, then fsync of a
 *             file in it (commits the directory's journal transaction)
 * stat        stat of each
 * unlink      unlink of each, then the same fsync
 *
 * Ends with "fs_bench: done", or "fs_bench: FAIL <what>" at the first error.
 *
 * The argument "mib=<n>" sets file_mib (default 256), for small volumes,
 * "only=<test>" runs just that test (cold_read, write, rand_read,
 * rand_write, metadata; 'write' with its read-back), for profiles.
 *
 * With the argument "prepare", it only writes /cold.bin (file_mib of
 * pseudo-random bytes, then fsync) and ends with "fs_bench: prepared": for
 * a volume made on the device, read cold by the next run in a new process.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static unsigned file_mib = 256;  /* argument "mib=<n>" */

enum : unsigned {
	RANDOM_OPS = 8192,
	FILES      = 2000,
	MIB        = 1024*1024,
};

static unsigned char *buffer;

static uint64_t now_us()
{
	struct timespec ts { };
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec*1000000 + (uint64_t)ts.tv_nsec/1000;
}

[[noreturn]] static void fail(char const *what, char const *path)
{
	printf("fs_bench: FAIL %s %s (errno %d)\n", what, path, errno);
	exit(1);
}

static void report_bw(char const *test, unsigned chunk, uint64_t bytes, uint64_t us)
{
	double const mibs = us ? ((double)bytes / (double)MIB) / ((double)us / 1000000) : 0;
	printf("fs_bench: %-10s %5uK %9.1f MiB/s %7llu ms\n",
	       test, chunk / 1024, mibs, (unsigned long long)(us / 1000));
}

static void report_ops(char const *test, unsigned ops, uint64_t us)
{
	double const rate = us ? (double)ops / ((double)us / 1000000) : 0;
	printf("fs_bench: %-10s %6s %9.0f ops/s  %7llu ms\n",
	       test, "-", rate, (unsigned long long)(us / 1000));
}

/* xorshift, the same sequence in every run */
static uint64_t rand_state = 0xc0ffee;
static uint64_t next_rand()
{
	rand_state ^= rand_state << 13;
	rand_state ^= rand_state >> 7;
	rand_state ^= rand_state << 17;
	return rand_state;
}

static void read_file(char const *path, unsigned chunk, char const *test)
{
	int const fd = open(path, O_RDONLY);
	if (fd < 0) fail("open", path);

	uint64_t total = 0;
	uint64_t const start = now_us();
	for (;;) {
		ssize_t const n = read(fd, buffer, chunk);
		if (n < 0) fail("read", path);
		if (n == 0) break;
		total += (uint64_t)n;
	}
	uint64_t const us = now_us() - start;
	close(fd);

	if (total == 0) fail("empty", path);
	report_bw(test, chunk, total, us);
}

static void write_file(char const *path, unsigned chunk)
{
	int const fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
	if (fd < 0) fail("create", path);

	uint64_t const bytes = (uint64_t)file_mib * MIB;
	uint64_t const start = now_us();
	for (uint64_t done = 0; done < bytes; done += chunk) {
		buffer[0] = (unsigned char)(done / chunk);
		if (write(fd, buffer, chunk) != (ssize_t)chunk) fail("write", path);
	}
	if (fsync(fd) < 0) fail("fsync", path);
	uint64_t const us = now_us() - start;
	close(fd);

	report_bw("write", chunk, bytes, us);
}

static void random_read(char const *path)
{
	int const fd = open(path, O_RDONLY);
	if (fd < 0) fail("open", path);

	struct stat st { };
	if (fstat(fd, &st) < 0) fail("fstat", path);
	uint64_t const blocks = (uint64_t)st.st_size / 4096;
	if (!blocks) fail("too small", path);

	uint64_t const start = now_us();
	for (unsigned i = 0; i < RANDOM_OPS; i++) {
		off_t const offset = (off_t)((next_rand() % blocks) * 4096);
		if (pread(fd, buffer, 4096, offset) != 4096) fail("pread", path);
	}
	uint64_t const us = now_us() - start;
	close(fd);

	report_bw("rand_read", 4096, (uint64_t)RANDOM_OPS * 4096, us);
}

static void random_write(char const *path)
{
	int const fd = open(path, O_RDWR);
	if (fd < 0) fail("open", path);

	uint64_t const blocks = (uint64_t)file_mib * MIB / 4096;

	uint64_t const start = now_us();
	for (unsigned i = 0; i < RANDOM_OPS; i++) {
		off_t const offset = (off_t)((next_rand() % blocks) * 4096);
		if (pwrite(fd, buffer, 4096, offset) != 4096) fail("pwrite", path);
	}
	if (fsync(fd) < 0) fail("fsync", path);
	uint64_t const us = now_us() - start;
	close(fd);

	report_bw("rand_write", 4096, (uint64_t)RANDOM_OPS * 4096, us);
}

/*
 * Make the directory's changes durable: the libc has neither fsync of a
 * directory nor 'sync'. The fsync of a changed file in it commits the
 * journal transaction that holds the directory's changes too (ext4). The
 * file must change: the fsync of an unchanged one commits nothing.
 */
static void sync_dir(char const *dir)
{
	static unsigned char generation;
	char path[64];
	snprintf(path, sizeof(path), "%s/.sync", dir);
	int const fd = open(path, O_CREAT | O_WRONLY, 0644);
	if (fd < 0) fail("create", path);
	generation++;
	if (pwrite(fd, &generation, 1, 0) != 1) fail("write", path);
	if (fsync(fd) < 0) fail("fsync", path);
	close(fd);
}

static void metadata()
{
	char const *dir = "/many";
	if (mkdir(dir, 0755) < 0) fail("mkdir", dir);

	char path[64];

	uint64_t start = now_us();
	for (unsigned i = 0; i < FILES; i++) {
		snprintf(path, sizeof(path), "%s/f%05u", dir, i);
		int const fd = open(path, O_CREAT | O_WRONLY, 0644);
		if (fd < 0) fail("create", path);
		if (write(fd, buffer, 4096) != 4096) fail("write", path);
		close(fd);
	}
	sync_dir(dir);
	report_ops("create", FILES, now_us() - start);

	start = now_us();
	for (unsigned i = 0; i < FILES; i++) {
		snprintf(path, sizeof(path), "%s/f%05u", dir, i);
		struct stat st { };
		if (stat(path, &st) < 0 || st.st_size != 4096) fail("stat", path);
	}
	report_ops("stat", FILES, now_us() - start);

	start = now_us();
	for (unsigned i = 0; i < FILES; i++) {
		snprintf(path, sizeof(path), "%s/f%05u", dir, i);
		if (unlink(path) < 0) fail("unlink", path);
	}
	sync_dir(dir);
	report_ops("unlink", FILES, now_us() - start);
}

static void prepare()
{
	char const *path = "/cold.bin";
	int const fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
	if (fd < 0) fail("create", path);

	uint64_t *words = (uint64_t *)buffer;
	for (unsigned i = 0; i < file_mib; i++) {
		for (unsigned w = 0; w < MIB/sizeof(uint64_t); w++)
			words[w] = next_rand();
		if (write(fd, buffer, MIB) != (ssize_t)MIB) fail("write", path);
	}
	if (fsync(fd) < 0) fail("fsync", path);
	close(fd);

	printf("fs_bench: prepared\n");
}

int main(int argc, char **argv)
{
	/* a line as soon as a test ends, not at the exit */
	setvbuf(stdout, nullptr, _IOLBF, 0);

	buffer = (unsigned char *)malloc(MIB);
	if (!buffer) fail("malloc", "-");
	memset(buffer, 0xa5, MIB);

	bool prepare_only = false;
	char const *only = nullptr;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "prepare") == 0)   prepare_only = true;
		if (strncmp(argv[i], "mib=", 4) == 0)  file_mib = (unsigned)atoi(argv[i] + 4);
		if (strncmp(argv[i], "only=", 5) == 0) only = argv[i] + 5;
	}

	auto run = [&] (char const *test) { return !only || strcmp(only, test) == 0; };

	if (prepare_only) {
		prepare();
		return 0;
	}

	if (run("cold_read")) read_file("/cold.bin", MIB, "cold_read");

	static unsigned const chunks[] = { 4096, 64*1024, MIB };
	if (run("write") || run("rand_write"))
		for (unsigned chunk : chunks) {
			if (!run("write") && chunk != MIB) continue;
			write_file("/bench.bin", chunk);
			if (run("write")) read_file("/bench.bin", chunk, "read");
		}

	if (run("rand_read"))  random_read("/cold.bin");
	if (run("rand_write")) random_write("/bench.bin");

	if (run("metadata")) metadata();

	if ((run("write") || run("rand_write")) && unlink("/bench.bin") < 0)
		fail("unlink", "/bench.bin");

	printf("fs_bench: done\n");
	return 0;
}
