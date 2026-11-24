/*
 * \brief  Power cuts on a volatile write cache under lwext4 (host test)
 * \author Ivan Loskutov
 * \date   2026-11-20
 *
 *   power_cut <image> <barriers|each|none> <trials> <seed>
 *
 * <image> is an empty ext4 made as Chacheli makes the store. The device
 * under lwext4 keeps every write in a volatile cache until a flush, as a
 * UFS or VirtIO disk may. The flush policy is the one of the ext4
 * plug-in ('barriers', include/lwext4/write_order.h), a flush after
 * every write ('each', the former policy) or none ('none', to see that
 * the test finds the damage it is meant to find).
 *
 * A trial runs a workload of file operations (create, overwrite, append,
 * write in place, truncate, rename over a file, remove) in a child
 * process and cuts the power at a random write: of the unflushed blocks a
 * random half reaches the medium, the rest is lost. Then lwext4 mounts the
 * medium as the plug-in does (journal replay), unmounts it, and the host's
 * 'e2fsck -fn' must find it clean. And every operation that had returned
 * before the cut must be there: each file has the content the completed
 * operations gave it (the one in flight may have happened or not).
 *
 * Prints one line per failed trial and the counts; exit 0 if none failed.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <map>
#include <random>
#include <string>
#include <vector>

extern "C" {
#include <ext4.h>
#include <ext4_blockdev.h>
#include <ext4_errno.h>
}

#include <lwext4/write_order.h>

using std::string;
using std::vector;

namespace {

enum { BS = 4096 };

enum class Mode { BARRIERS, EACH, NONE };


/*
 * The medium and the volatile cache in front of it
 */
struct Disk
{
	vector<unsigned char>          medium;
	std::map<uint64_t, vector<unsigned char>> cache;   /* unflushed */

	Mode mode;
	Lwext4::Write_order order { };

	uint64_t writes = 0, flushes = 0;
	uint64_t cut_at = 0;          /* write number of the power cut, 0: none */
	std::mt19937_64 rng;
	string out;                   /* where the medium goes at the cut */
	int    report_fd = -1;        /* the completed operations at the cut */
	unsigned completed = 0;

	uint64_t blocks() const { return medium.size()/BS; }

	void flush()
	{
		flushes++;
		for (auto const &c : cache)
			memcpy(&medium[c.first*BS], c.second.data(), BS);
		cache.clear();
	}

	[[noreturn]] void power_cut()
	{
		for (auto const &c : cache)
			if (rng() & 1)
				memcpy(&medium[c.first*BS], c.second.data(), BS);
		FILE *f = fopen(out.c_str(), "wb");
		if (!f || fwrite(medium.data(), 1, medium.size(), f) != medium.size())
			_exit(3);
		fclose(f);
		if (write(report_fd, &completed, sizeof(completed)) != sizeof(completed))
			_exit(3);
		_exit(0);
	}

	bool raw_write(uint64_t nr, size_t count, char const *src)
	{
		for (size_t i = 0; i < count; i++) {
			if (++writes == cut_at)
				power_cut();
			auto &b = cache[nr + i];
			b.assign((unsigned char const *)src + i*BS, (unsigned char const *)src + (i + 1)*BS);
		}
		return true;
	}

	bool write_blocks(uint64_t nr, size_t count, char const *src)
	{
		if (nr + count > blocks()) return false;
		switch (mode) {
		case Mode::NONE:
			return raw_write(nr, count, src);
		case Mode::EACH:
			if (!raw_write(nr, count, src)) return false;
			flush();
			return true;
		case Mode::BARRIERS:
			return order.write(nr, count, src, BS,
				[&] (uint64_t n, size_t c, char const *s) { return raw_write(n, c, s); },
				[&] { flush(); return true; });
		}
		return false;
	}

	bool read_blocks(uint64_t nr, size_t count, char *dst)
	{
		if (nr + count > blocks()) return false;
		for (size_t i = 0; i < count; i++) {
			auto it = cache.find(nr + i);
			memcpy(dst + i*BS, it != cache.end() ? it->second.data()
			                                     : &medium[(nr + i)*BS], BS);
		}
		return true;
	}

	/* the end of an operation of the plug-in */
	void op_end()
	{
		if (mode == Mode::BARRIERS)
			order.flush_pending([&] { flush(); return true; });
	}
};


Disk *disk;

unsigned char block_buf[BS];
ext4_blockdev_iface iface { };
ext4_blockdev       bdev  { };

extern "C" {
	static int bd_open (ext4_blockdev *) { return EOK; }
	static int bd_close(ext4_blockdev *) { return EOK; }
	static int bd_bread(ext4_blockdev *, void *buf, uint64_t nr, uint32_t count) {
		return disk->read_blocks(nr, count, (char *)buf) ? EOK : EIO; }
	static int bd_bwrite(ext4_blockdev *, void const *buf, uint64_t nr, uint32_t count) {
		return disk->write_blocks(nr, count, (char const *)buf) ? EOK : EIO; }
}


void register_disk()
{
	iface.open = bd_open; iface.close = bd_close;
	iface.bread = bd_bread; iface.bwrite = bd_bwrite;
	iface.ph_bsize = BS; iface.ph_bcnt = disk->blocks(); iface.ph_bbuf = block_buf;
	bdev.bdif = &iface; bdev.part_offset = 0; bdev.part_size = disk->medium.size();
	if (ext4_device_register(&bdev, "d") != EOK) { fprintf(stderr, "register\n"); _exit(4); }
}


/* mount as the plug-in does: read-write, journal replay, journal start */
int mount_rw()
{
	int r = ext4_mount("d", "/mp/", false);
	if (r == EOK) r = ext4_recover("/mp/");
	if (r == EOK) r = ext4_journal_start("/mp/");
	return r;
}


void umount_rw()
{
	ext4_cache_flush("/mp/");
	ext4_journal_stop("/mp/");
	ext4_umount("/mp/");
}


/*
 * The workload and its model
 */
using Model = std::map<string, string>;

struct Op { enum Kind { CREATE, APPEND, INPLACE, TRUNCATE, RENAME, REMOVE } kind;
            string a, b; size_t pos, len; unsigned seed; };


string content(unsigned seed, size_t len)
{
	string s(len, 0);
	uint64_t x = seed*0x9e3779b97f4a7c15ULL + 1;
	for (size_t i = 0; i < len; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; s[i] = char(x); }
	return s;
}


vector<Op> workload(unsigned seed)
{
	std::mt19937 rng(seed);
	vector<Op> ops;
	auto path = [&] { return "/mp/d" + std::to_string(rng() % 3) + "/f" + std::to_string(rng() % 8); };
	Model m;
	for (unsigned i = 0; i < 120; i++) {
		Op op { Op::CREATE, path(), "", 0, 0, unsigned(rng()) };
		bool const exists = m.count(op.a);
		unsigned const k = rng() % 10;
		if (!exists || k < 3) { op.kind = Op::CREATE; op.len = rng() % (300*1024); }
		else if (k < 5) { op.kind = Op::APPEND;  op.len = rng() % (100*1024); }
		else if (k < 7) {
			op.kind = Op::INPLACE;
			size_t const size = m[op.a].size();
			if (!size) { op.kind = Op::APPEND; op.len = 1000; }
			else { op.pos = rng() % size; op.len = 1 + rng() % (size - op.pos); }
		}
		else if (k < 8) { op.kind = Op::TRUNCATE; op.len = rng() % (m[op.a].size() + 1); }
		else if (k < 9) { op.kind = Op::RENAME; op.b = path(); if (op.b == op.a) op.kind = Op::REMOVE; }
		else            { op.kind = Op::REMOVE; }

		/* the model of the op */
		string &f = m[op.a];
		switch (op.kind) {
		case Op::CREATE:   f = content(op.seed, op.len); break;
		case Op::APPEND:   f += content(op.seed, op.len); break;
		case Op::INPLACE:  f.replace(op.pos, op.len, content(op.seed, op.len)); break;
		case Op::TRUNCATE: f.resize(op.len); break;
		case Op::RENAME:   m[op.b] = f; m.erase(op.a); break;
		case Op::REMOVE:   m.erase(op.a); break;
		}
		ops.push_back(op);
	}
	return ops;
}


Model model_after(vector<Op> const &ops, unsigned n)
{
	Model m;
	for (unsigned i = 0; i < n && i < ops.size(); i++) {
		Op const &op = ops[i];
		string &f = m[op.a];
		switch (op.kind) {
		case Op::CREATE:   f = content(op.seed, op.len); break;
		case Op::APPEND:   f += content(op.seed, op.len); break;
		case Op::INPLACE:  f.replace(op.pos, op.len, content(op.seed, op.len)); break;
		case Op::TRUNCATE: f.resize(op.len); break;
		case Op::RENAME:   m[op.b] = f; m.erase(op.a); break;
		case Op::REMOVE:   m.erase(op.a); break;
		}
	}
	return m;
}


bool fs_write(ext4_file &f, char const *data, size_t len)
{
	/* the VFS hands the plug-in pieces of at most 64 KiB */
	for (size_t done = 0; done < len; ) {
		size_t const n = (len - done < 65536) ? len - done : 65536;
		size_t w = 0;
		if (ext4_fwrite(&f, data + done, n, &w) != EOK || w != n) return false;
		disk->op_end();
		done += n;
	}
	return true;
}


bool run_op(Op const &op)
{
	ext4_file f;
	switch (op.kind) {
	case Op::CREATE: {
		if (ext4_fopen(&f, op.a.c_str(), "wb") != EOK) return false;
		disk->op_end();
		string const c = content(op.seed, op.len);
		bool const ok = fs_write(f, c.data(), c.size());
		ext4_fclose(&f);
		return ok; }
	case Op::APPEND: {
		if (ext4_fopen(&f, op.a.c_str(), "ab") != EOK) return false;
		string const c = content(op.seed, op.len);
		bool const ok = fs_write(f, c.data(), c.size());
		ext4_fclose(&f);
		return ok; }
	case Op::INPLACE: {
		if (ext4_fopen(&f, op.a.c_str(), "r+b") != EOK) return false;
		ext4_fseek(&f, op.pos, SEEK_SET);
		string const c = content(op.seed, op.len);
		bool const ok = fs_write(f, c.data(), c.size());
		ext4_fclose(&f);
		return ok; }
	case Op::TRUNCATE: {
		if (ext4_fopen(&f, op.a.c_str(), "r+b") != EOK) return false;
		bool const ok = ext4_ftruncate(&f, op.len) == EOK;
		disk->op_end();
		ext4_fclose(&f);
		return ok; }
	case Op::RENAME: {
		if (ext4_inode_exist(op.b.c_str(), EXT4_DE_REG_FILE) == EOK
		 && ext4_fremove(op.b.c_str()) != EOK) return false;
		bool const ok = ext4_frename(op.a.c_str(), op.b.c_str()) == EOK;
		disk->op_end();
		return ok; }
	case Op::REMOVE: {
		bool const ok = ext4_fremove(op.a.c_str()) == EOK;
		disk->op_end();
		return ok; }
	}
	return false;
}


bool run_workload(vector<Op> const &ops)
{
	for (char d = '0'; d < '3'; d++) {
		string const p = string("/mp/d") + d;
		if (ext4_dir_mk(p.c_str()) != EOK) return false;
		disk->op_end();
	}
	for (Op const &op : ops) {
		if (!run_op(op)) { fprintf(stderr, "op failed\n"); return false; }
		disk->completed++;
	}
	return true;
}


string read_all(string const &path, bool &exists)
{
	ext4_file f;
	exists = ext4_fopen(&f, path.c_str(), "rb") == EOK;
	if (!exists) return "";
	string s(ext4_fsize(&f), 0);
	size_t r = 0;
	if (s.size()) ext4_fread(&f, s.data(), s.size(), &r);
	ext4_fclose(&f);
	s.resize(r);
	return s;
}


/* every path of the workload holds what the completed operations left */
string check_content(vector<Op> const &ops, unsigned completed)
{
	Model const done = model_after(ops, completed);

	std::map<string, bool> in_flight;
	if (completed < ops.size()) {
		in_flight[ops[completed].a] = true;
		if (!ops[completed].b.empty()) in_flight[ops[completed].b] = true;
	}

	for (char d = '0'; d < '3'; d++)
		for (char i = '0'; i < '8'; i++) {
			string const p = string("/mp/d") + d + "/f" + i;
			if (in_flight.count(p)) continue;
			bool exists = false;
			string const got = read_all(p, exists);
			auto it = done.find(p);
			bool const want = it != done.end();
			if (exists != want)
				return p + (want ? " missing" : " still there");
			if (want && got != it->second)
				return p + " has other content";
		}
	return "";
}

} /* anonymous namespace */


int main(int argc, char **argv)
{
	if (argc != 5) {
		fprintf(stderr, "usage: power_cut <image> <barriers|each|none> <trials> <seed>\n");
		return 2;
	}
	string const image = argv[1];
	Mode const mode = !strcmp(argv[2], "each") ? Mode::EACH
	                : !strcmp(argv[2], "none") ? Mode::NONE : Mode::BARRIERS;
	unsigned const trials = unsigned(atoi(argv[3]));
	unsigned const seed   = unsigned(atoi(argv[4]));

	vector<unsigned char> templ;
	{
		FILE *f = fopen(image.c_str(), "rb");
		if (!f) { perror(image.c_str()); return 2; }
		unsigned char buf[65536];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), f)) > 0) templ.insert(templ.end(), buf, buf + n);
		fclose(f);
	}

	vector<Op> const ops = workload(seed);

	/* a full run without cut: the number of writes and flushes */
	uint64_t total = 0, flushes = 0;
	{
		int p[2]; if (pipe(p)) return 2;
		pid_t const pid = fork();
		if (pid == 0) {
			close(p[0]);
			disk = new Disk { templ, {}, mode, {}, 0, 0, 0, std::mt19937_64(seed), "", -1, 0 };
			register_disk();
			if (mount_rw() != EOK || !run_workload(ops)) _exit(5);
			umount_rw();
			uint64_t const out[2] { disk->writes, disk->flushes };
			if (write(p[1], out, sizeof(out)) != sizeof(out)) _exit(6);
			_exit(0);
		}
		close(p[1]);
		uint64_t in[2] { };
		bool const got = read(p[0], in, sizeof(in)) == sizeof(in);
		close(p[0]);
		int st = 0; waitpid(pid, &st, 0);
		if (!got) { fprintf(stderr, "workload failed without cut (%d)\n", st); return 1; }
		total = in[0]; flushes = in[1];
	}

	printf("%s: %llu writes, %llu flushes in a full run\n", argv[2],
	       (unsigned long long)total, (unsigned long long)flushes);

	std::mt19937_64 rng(seed*7919 + 1);
	unsigned failed = 0;
	string const cut_image = image + ".cut." + std::to_string(getpid());

	for (unsigned t = 0; t < trials; t++) {
		uint64_t const cut = 1 + rng() % total;

		int p[2]; if (pipe(p)) return 2;
		pid_t const pid = fork();
		if (pid == 0) {
			close(p[0]);
			Disk *d = new Disk { templ, {}, mode, {}, 0, 0, cut, std::mt19937_64(rng()),
			                     cut_image, p[1], 0 };
			disk = d;
			register_disk();
			if (mount_rw() != EOK) _exit(7);
			run_workload(ops);
			_exit(8);   /* the cut lies beyond the workload */
		}
		close(p[1]);
		unsigned completed = 0;
		bool const got = read(p[0], &completed, sizeof(completed)) == sizeof(completed);
		close(p[0]);
		int st = 0; waitpid(pid, &st, 0);
		if (!got) {
			if (WIFEXITED(st) && WEXITSTATUS(st) == 8) continue;
			printf("trial %u (cut at write %llu): workload child failed (%d)\n", t,
			       (unsigned long long)cut, st);
			failed++; continue;
		}

		/* recovery as the plug-in mounts, then the content */
		pid_t const rec = fork();
		if (rec == 0) {
			alarm(30);   /* lwext4 may loop on a damaged volume */
			vector<unsigned char> medium;
			FILE *f = fopen(cut_image.c_str(), "rb");
			unsigned char buf[65536]; size_t n;
			while ((n = fread(buf, 1, sizeof(buf), f)) > 0) medium.insert(medium.end(), buf, buf + n);
			fclose(f);
			Disk *d = new Disk { medium, {}, Mode::EACH, {}, 0, 0, 0, std::mt19937_64(0), "", -1, 0 };
			disk = d;
			register_disk();
			if (mount_rw() != EOK) { printf("trial %u: mount after the cut failed\n", t); _exit(9); }
			string const why = check_content(ops, completed);
			umount_rw();
			f = fopen(cut_image.c_str(), "wb");
			fwrite(d->medium.data(), 1, d->medium.size(), f);
			fclose(f);
			if (!why.empty()) {
				printf("trial %u (cut at write %llu, %u ops done): %s\n", t,
				       (unsigned long long)cut, completed, why.c_str());
				_exit(10);
			}
			_exit(0);
		}
		int rst = 0; waitpid(rec, &rst, 0);
		bool bad = !WIFEXITED(rst) || WEXITSTATUS(rst) != 0;
		if (!WIFEXITED(rst))
			printf("trial %u (cut at write %llu): recovery %s (signal %d)\n", t,
			       (unsigned long long)cut, WTERMSIG(rst) == SIGALRM ? "hung" : "crashed",
			       WTERMSIG(rst));

		string const cmd = "e2fsck -fn " + cut_image + " > " + cut_image + ".fsck 2>&1";
		if (system(cmd.c_str()) != 0) {
			printf("trial %u (cut at write %llu, %u ops done): e2fsck not clean\n", t,
			       (unsigned long long)cut, completed);
			if (!failed) {
				string const keep = "cp " + cut_image + ".fsck " + image + ".first-failure.fsck";
				if (system(keep.c_str())) { }
			}
			bad = true;
		}
		failed += bad;
	}

	if (!getenv("KEEP")) unlink(cut_image.c_str());
	string const fsck = cut_image + ".fsck";
	unlink(fsck.c_str());
	printf("%s: %u trials, %u failed\n", argv[2], trials, failed);
	return failed ? 1 : 0;
}
