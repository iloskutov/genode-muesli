/*
 * \brief  Host test of csum_seed.patch: lwext4 on a volume with the feature
 *         metadata_csum_seed whose UUID changed after mkfs
 * \author Ivan Loskutov
 * \date   2026-11-23
 *
 *   csum_seed <image> ro|rw
 *
 * 'ro' reads every file of the root and of 'sub' and prints their number
 * and bytes; 'rw' first writes 300 files into 'new' and removes 'b.txt'
 * with the journal, then reads as 'ro' does. The Makefile compares the
 * bytes with the source tree and runs 'e2fsck -fn' after 'rw': the
 * checksums lwext4 wrote must start from the superblock's seed.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <ext4.h>
#include <ext4_errno.h>
#include <file_dev.h>
#include <stdio.h>
#include <string.h>

static int fail(char const *what, int r)
{
	printf("FAIL %s: %d\n", what, r);
	return 1;
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: csum_seed <image> ro|rw\n");
		return 2;
	}
	int const rw = !strcmp(argv[2], "rw");

	file_dev_name_set(argv[1]);
	int r = ext4_device_register(file_dev_get(), "d");
	if (r != EOK) return fail("register", r);
	r = ext4_mount("d", "/mp/", !rw);
	if (r != EOK) return fail("mount", r);

	if (rw) {
		r = ext4_recover("/mp/");
		if (r != EOK && r != ENOTSUP) return fail("recover", r);
		r = ext4_journal_start("/mp/");
		if (r != EOK) return fail("journal start", r);

		r = ext4_dir_mk("/mp/new");
		if (r != EOK) return fail("mkdir", r);
		for (int i = 0; i < 300; i++) {
			char path[64], data[5000];
			snprintf(path, sizeof(path), "/mp/new/file_%03d", i);
			memset(data, 'a' + i % 26, sizeof(data));

			ext4_file f;
			size_t    written;
			if ((r = ext4_fopen(&f, path, "wb")) != EOK) return fail(path, r);
			r = ext4_fwrite(&f, data, (size_t)(i*37 % 5000), &written);
			ext4_fclose(&f);
			if (r != EOK) return fail(path, r);
		}
		r = ext4_fremove("/mp/b.txt");
		if (r != EOK) return fail("remove", r);

		r = ext4_journal_stop("/mp/");
		if (r != EOK) return fail("journal stop", r);
	}

	unsigned files = 0;
	unsigned long long bytes = 0;
	char const * const dirs[] = { "/mp/", "/mp/sub/", "/mp/new/" };
	for (unsigned d = 0; d < sizeof(dirs)/sizeof(dirs[0]); d++) {
		ext4_dir dir;
		if (ext4_dir_open(&dir, dirs[d]) != EOK)
			continue;
		ext4_direntry const *e;
		while ((e = ext4_dir_entry_next(&dir))) {
			if (e->inode_type != EXT4_DE_REG_FILE)
				continue;
			char path[300], buf[8192];
			snprintf(path, sizeof(path), "%s%.*s", dirs[d], e->name_length, e->name);

			ext4_file f;
			size_t    n;
			if ((r = ext4_fopen(&f, path, "rb")) != EOK) return fail(path, r);
			while ((r = ext4_fread(&f, buf, sizeof(buf), &n)) == EOK && n)
				bytes += n;
			ext4_fclose(&f);
			if (r != EOK) return fail(path, r);
			files++;
		}
		ext4_dir_close(&dir);
	}

	r = ext4_umount("/mp/");
	if (r != EOK) return fail("umount", r);
	ext4_device_unregister("d");

	printf("%s: %u files, %llu bytes\n", argv[2], files, bytes);
	return 0;
}
