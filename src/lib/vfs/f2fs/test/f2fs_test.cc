/*
 * \brief  Host test of the f2fs reader: an image against its source tree
 * \author Ivan Loskutov
 * \date   2026-11-21
 *
 *   f2fs_test <image> <source dir>
 *
 * Every file, directory and symbolic link of the source tree must be in the
 * image with the same content (files read in pieces of odd sizes), and the
 * image must have no entry the tree lacks ('lost+found' aside).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <cstdio>
#include <cstring>
#include <string>
#include <set>
#include <vector>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../f2fs.h"

struct File_device : F2fs::Device
{
	int fd;
	File_device(int fd) : fd(fd) { }
	bool read(uint64_t nr, uint8_t *dst) override {
		return pread(fd, dst, F2fs::BLOCK_SIZE, off_t(nr*F2fs::BLOCK_SIZE))
		       == F2fs::BLOCK_SIZE; }
};

static unsigned failed = 0, files = 0, dirs = 0, links = 0;

static void fail(std::string const &path, char const *what)
{
	printf("FAIL %s: %s\n", path.c_str(), what);
	failed++;
}

static std::vector<uint8_t> host_file(std::string const &path)
{
	std::vector<uint8_t> v;
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return v;
	uint8_t b[65536]; size_t n;
	while ((n = fread(b, 1, sizeof(b), f)) > 0) v.insert(v.end(), b, b + n);
	fclose(f);
	return v;
}

static void compare(F2fs::Volume &vol, uint32_t ino, std::string const &host,
                    std::string const &rel)
{
	struct stat st;
	if (lstat(host.c_str(), &st)) { fail(rel, "no host file"); return; }

	F2fs::Inode in { };
	if (!vol.inode(ino, in)) { fail(rel, "no inode"); return; }

	if (S_ISDIR(st.st_mode)) {
		dirs++;
		if (in.type != F2fs::Type::DIRECTORY) { fail(rel, "not a directory"); return; }

		std::set<std::string> host_names, img_names;
		DIR *d = opendir(host.c_str());
		for (dirent *e; (e = readdir(d)); )
			if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
				host_names.insert(e->d_name);
		closedir(d);

		std::vector<std::pair<std::string, uint32_t>> entries;
		vol.for_each_dirent(ino, [&] (char const *n, unsigned l, uint32_t i, uint8_t) {
			std::string name(n, l);
			if (name != "." && name != "..") entries.push_back({ name, i });
			return false; });

		for (auto const &e : entries) img_names.insert(e.first);
		if (rel.empty()) img_names.erase("lost+found");

		if (host_names != img_names) { fail(rel, "other entries"); return; }

		for (auto const &e : entries) {
			if (rel.empty() && e.first == "lost+found") continue;
			if (vol.lookup(ino, e.first.c_str(), e.first.size()) != e.second)
				fail(rel + "/" + e.first, "lookup differs");
			compare(vol, e.second, host + "/" + e.first, rel + "/" + e.first);
		}
		return;
	}

	if (S_ISLNK(st.st_mode)) {
		links++;
		char target[4096]; ssize_t n = readlink(host.c_str(), target, sizeof(target));
		if (in.type != F2fs::Type::SYMLINK) { fail(rel, "not a link"); return; }
		uint8_t buf[4096];
		long r = vol.read(ino, 0, buf, sizeof(buf));
		if (r != n || memcmp(buf, target, size_t(n))) fail(rel, "link target differs");
		return;
	}

	files++;
	if (in.type != F2fs::Type::FILE) { fail(rel, "not a file"); return; }
	std::vector<uint8_t> want = host_file(host);
	if (in.size != want.size()) { fail(rel, "size differs"); return; }

	/* pieces of odd sizes, across block boundaries */
	std::vector<uint8_t> got(want.size());
	size_t const pieces[] = { 1, 4095, 4097, 7, 65536, 12345 };
	size_t pos = 0;
	for (unsigned i = 0; pos < got.size(); i++) {
		size_t const n = pieces[i % 6];
		long r = vol.read(ino, pos, got.data() + pos, n);
		if (r <= 0) { fail(rel, "read failed"); return; }
		pos += size_t(r);
	}
	uint8_t b;
	if (vol.read(ino, want.size(), &b, 1) != 0) fail(rel, "read past the end");
	if (got != want) fail(rel, "content differs");
}

int main(int argc, char **argv)
{
	if (argc != 3) { fprintf(stderr, "usage: f2fs_test <image> <dir>\n"); return 2; }

	int fd = open(argv[1], O_RDONLY);
	if (fd < 0) { perror(argv[1]); return 2; }

	File_device dev(fd);
	static F2fs::Volume vol(dev);
	if (!vol.mount()) { printf("FAIL mount\n"); return 1; }

	compare(vol, vol.root(), argv[2], "");

	if (vol.lookup("/does/not/exist")) fail("/does/not/exist", "found");

	printf("%s: %u files, %u directories, %u links, %u failed\n",
	       failed ? "FAIL" : "PASS", files, dirs, links, failed);
	return failed ? 1 : 0;
}
