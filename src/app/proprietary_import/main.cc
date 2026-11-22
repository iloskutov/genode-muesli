/*
 * \brief  Copy a proprietary bundle into MüesliOS' storage
 * \author Ivan Loskutov
 * \date   2026-10-27
 *
 *   proprietary_import <bundle> <target> <device>
 *   proprietary_import --rollback <target>
 *
 * <bundle> is a tar made on the PC by repos/muesli/tool/proprietary_bundle,
 * <target> is
 * /data/proprietary, <device> the phone's model ('panther'). The first
 * entry 'MANIFEST' names the format, the device, the build and every file
 * with its size, mode and sha256:
 *
 *   format 1
 *   device panther
 *   vendor_fingerprint <...>
 *   system_fingerprint <...>
 *   recipe <name> <sha256>
 *   tested yes|no
 *   by_hand <path>
 *   file <sha256> <size> <mode> <path>
 *
 * A bundle of another device or format is refused before anything is
 * written. The files go to <target>.new, each checked against its size
 * and hash, all of the manifest's and no other; then <target>.new becomes
 * <target> and the former <target> stays as <target>.old for
 * '--rollback', which swaps the two. Files in <target> the former import
 * did not produce (pushed by hand: NV, voice tuning) are copied into the
 * new one. <target>/SOURCE lists what was imported. Portable POSIX: the
 * same file is built for Genode (libc) and for the host test (test/).
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <map>
#include <string>
#include <vector>

#include <mueslios/sha256.h>

using std::string;

namespace {

struct Failure { string message; };

[[noreturn]] void fail(string const &msg) { throw Failure { msg }; }


bool exists(string const &p) { struct stat st; return lstat(p.c_str(), &st) == 0; }


bool is_dir(string const &p)
{
	struct stat st;
	return lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}


string parent(string const &p)
{
	size_t const s = p.rfind('/');
	return (s == string::npos || s == 0) ? (s == 0 ? "/" : ".") : p.substr(0, s);
}


string join(string const &a, string const &b)
{
	if (a.empty() || a == ".") return b;
	if (b.empty() || b == ".") return a;
	return a + "/" + b;
}


void mkdirs(string const &p)
{
	if (p.empty() || is_dir(p)) return;
	mkdirs(parent(p));
	if (mkdir(p.c_str(), 0755) != 0 && errno != EEXIST)
		fail("cannot create directory " + p + ": " + strerror(errno));
}


void remove_tree(string const &p)
{
	struct stat st;
	if (lstat(p.c_str(), &st) != 0) return;

	if (S_ISDIR(st.st_mode)) {
		if (DIR *d = opendir(p.c_str())) {
			std::vector<string> names;
			while (dirent *e = readdir(d))
				if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
					names.push_back(e->d_name);
			closedir(d);
			for (string const &n : names) remove_tree(p + "/" + n);
		}
		if (rmdir(p.c_str()) != 0)
			fail("cannot remove " + p + ": " + strerror(errno));
	} else if (unlink(p.c_str()) != 0)
		fail("cannot remove " + p + ": " + strerror(errno));
}


/* relative paths of all non-directories below 'root' */
void walk(string const &root, string const &rel, std::vector<string> &out)
{
	string const dir = join(root, rel);
	DIR *d = opendir(dir.c_str());
	if (!d) fail("cannot read directory " + dir + ": " + strerror(errno));

	std::vector<string> names;
	while (dirent *e = readdir(d))
		if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
			names.push_back(e->d_name);
	closedir(d);

	for (string const &n : names) {
		string const r = rel.empty() ? n : rel + "/" + n;
		if (is_dir(join(root, r))) walk(root, r, out);
		else                       out.push_back(r);
	}
}


unsigned long long size_of(string const &p)
{
	struct stat st;
	return lstat(p.c_str(), &st) == 0 ? (unsigned long long)st.st_size : 0;
}


void copy_file(string const &from, string const &to)
{
	struct stat st;
	if (lstat(from.c_str(), &st) != 0)
		fail("missing: " + from);

	mkdirs(parent(to));

	if (S_ISLNK(st.st_mode)) {
		char buf[4096];
		ssize_t const n = readlink(from.c_str(), buf, sizeof(buf) - 1);
		if (n < 0) fail("cannot read link " + from + ": " + strerror(errno));
		buf[n] = 0;
		if (symlink(buf, to.c_str()) != 0)
			fail("cannot create link " + to + ": " + strerror(errno));
		return;
	}
	if (!S_ISREG(st.st_mode))
		fail("not a regular file: " + from);

	int const in = open(from.c_str(), O_RDONLY);
	if (in < 0) fail("cannot open " + from + ": " + strerror(errno));

	int const out = open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC,
	                     (st.st_mode & 0777) | 0600);
	if (out < 0) {
		close(in);
		fail("cannot create " + to + ": " + strerror(errno));
	}

	static char buf[64*1024];
	string error;
	for (;;) {
		ssize_t const n = read(in, buf, sizeof(buf));
		if (n < 0) { error = "read error in " + from; break; }
		if (n == 0) break;
		for (ssize_t done = 0; done < n; ) {
			ssize_t const w = write(out, buf + done, size_t(n - done));
			if (w <= 0) { error = "write error in " + to; break; }
			done += w;
		}
		if (!error.empty()) break;
	}
	close(in);
	if (close(out) != 0 && error.empty()) error = "write error in " + to;
	if (!error.empty()) fail(error);

	if (size_of(to) != (unsigned long long)st.st_size)
		fail("size mismatch after copying " + from);
}


void move(string const &from, string const &to)
{
	mkdirs(parent(to));
	if (rename(from.c_str(), to.c_str()) != 0)
		fail("cannot rename " + from + " to " + to + ": " + strerror(errno));
}


std::vector<string> words(string const &line)
{
	std::vector<string> w;
	size_t i = 0;
	while (i < line.size()) {
		while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
		if (i >= line.size() || line[i] == '#') break;
		size_t const s = i;
		while (i < line.size() && line[i] != ' ' && line[i] != '\t') i++;
		w.push_back(line.substr(s, i - s));
	}
	return w;
}


std::vector<string> lines(string const &path)
{
	std::vector<string> out;
	FILE *f = fopen(path.c_str(), "r");
	if (!f) return out;
	char buf[4096];
	while (fgets(buf, sizeof(buf), f)) {
		string l(buf);
		while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
		out.push_back(l);
	}
	fclose(f);
	return out;
}


/*
 * The bundle
 */

struct File { string sha256; unsigned long long size; unsigned mode; bool seen; };

struct Manifest
{
	string device, vendor_fp, system_fp, recipe, tested;
	std::map<string, File> files;
	std::vector<string>    by_hand;
	unsigned long long     bytes = 0;
};


/* a relative path without empty, '.' or '..' elements */
bool safe(string const &p)
{
	if (p.empty() || p[0] == '/' || p == "SOURCE") return false;
	size_t s = 0;
	for (;;) {
		size_t const e = p.find('/', s);
		string const el = p.substr(s, e == string::npos ? string::npos : e - s);
		if (el.empty() || el == "." || el == "..") return false;
		if (e == string::npos) return true;
		s = e + 1;
	}
}


struct Tar
{
	enum { BLOCK = 512 };

	FILE *f;
	string const path;

	struct Entry { string name; char type; unsigned long long size; };

	Tar(string const &p) : f(fopen(p.c_str(), "rb")), path(p)
	{
		if (!f) fail("cannot open " + path + ": " + strerror(errno));
	}

	~Tar() { fclose(f); }

	static unsigned long long octal(char const *s, size_t n)
	{
		unsigned long long v = 0;
		for (size_t i = 0; i < n && s[i]; i++) {
			if (s[i] == ' ') continue;
			if (s[i] < '0' || s[i] > '7') fail("bad number in the tar header");
			v = v*8 + unsigned(s[i] - '0');
		}
		return v;
	}

	/* the next entry, false at the end */
	bool next(Entry &e)
	{
		char h[BLOCK];
		if (fread(h, 1, BLOCK, f) != BLOCK) fail(path + ": truncated");

		bool zero = true;
		for (char c : h) if (c) { zero = false; break; }
		if (zero) return false;

		unsigned long long sum = 0;
		for (unsigned i = 0; i < BLOCK; i++)
			sum += (i >= 148 && i < 156) ? ' ' : (unsigned char)h[i];
		if (sum != octal(h + 148, 8)) fail(path + ": bad tar header");

		string const name   (h,       strnlen(h, 100));
		string const prefix (h + 345, strnlen(h + 345, 155));
		e.name = prefix.empty() ? name : prefix + "/" + name;
		e.type = h[156];
		e.size = octal(h + 124, 12);
		return true;
	}

	/* read the data of an entry of 'size', 'fn(buf, n)' per piece */
	void data(unsigned long long size, auto const &fn)
	{
		static char buf[64*1024];
		unsigned long long left = (size + BLOCK - 1)/BLOCK*BLOCK;
		while (left) {
			size_t const n = size_t(left < sizeof(buf) ? left : sizeof(buf));
			if (fread(buf, 1, n, f) != n) fail(path + ": truncated");
			size_t const used = size_t(size < n ? size : n);
			if (used) fn(buf, used);
			size -= used;
			left -= n;
		}
	}
};


Manifest read_manifest(Tar &tar, string const &device)
{
	Tar::Entry e;
	if (!tar.next(e) || e.name != "MANIFEST" || e.size > 4*1024*1024)
		fail(tar.path + ": not a proprietary bundle (no MANIFEST)");

	string text;
	tar.data(e.size, [&] (char const *b, size_t n) { text.append(b, n); });

	Manifest m;
	string format;
	size_t s = 0;
	unsigned n = 0;
	while (s < text.size()) {
		size_t const end = text.find('\n', s);
		string const l = text.substr(s, end == string::npos ? string::npos : end - s);
		s = (end == string::npos) ? text.size() : end + 1;
		n++;

		std::vector<string> const w = words(l);
		if (w.empty()) continue;
		auto bad = [&] { fail("MANIFEST line " + std::to_string(n) + ": " + l); };

		if      (w[0] == "format"             && w.size() == 2) format      = w[1];
		else if (w[0] == "device"             && w.size() == 2) m.device    = w[1];
		else if (w[0] == "vendor_fingerprint" && w.size() == 2) m.vendor_fp = w[1];
		else if (w[0] == "system_fingerprint" && w.size() == 2) m.system_fp = w[1];
		else if (w[0] == "recipe"             && w.size() == 3) m.recipe    = w[1] + " " + w[2];
		else if (w[0] == "tested"             && w.size() == 2) m.tested    = w[1];
		else if (w[0] == "by_hand"            && w.size() == 2) {
			if (!safe(w[1])) bad();
			m.by_hand.push_back(w[1]);
		}
		else if (w[0] == "file" && w.size() == 5) {
			if (w[1].size() != 64 || !safe(w[4]) || m.files.count(w[4])) bad();
			File const f { w[1], strtoull(w[2].c_str(), nullptr, 10),
			               unsigned(strtoul(w[3].c_str(), nullptr, 8)), false };
			m.files[w[4]] = f;
			m.bytes += f.size;
		}
		else if (format != "1") fail("bundle format '" + format + "', not 1");
		else bad();
	}

	if (format != "1")
		fail("bundle format '" + format + "', not 1");
	if (m.device != device)
		fail("bundle of device '" + m.device + "', this is '" + device + "'");
	if (m.files.empty())
		fail("bundle without files");
	return m;
}


string hex(unsigned char const *d, size_t n)
{
	static char const digits[] = "0123456789abcdef";
	string s;
	for (size_t i = 0; i < n; i++) { s += digits[d[i] >> 4]; s += digits[d[i] & 15]; }
	return s;
}


/* the 'file' paths of an earlier SOURCE */
std::vector<string> old_files(string const &target)
{
	std::vector<string> out;
	for (string const &l : lines(join(target, "SOURCE"))) {
		std::vector<string> const w = words(l);
		if (w.size() >= 2 && w[0] == "file") out.push_back(w[1]);
	}
	return out;
}


string source_value(string const &target, string const &key)
{
	for (string const &l : lines(join(target, "SOURCE"))) {
		std::vector<string> const w = words(l);
		if (w.size() == 2 && w[0] == key) return w[1];
	}
	return "unknown";
}


struct Import
{
	string const target;

	string const fresh = target + ".new";
	string const old   = target + ".old";

	/* an interrupted swap leaves no target: the former one comes back */
	void recover()
	{
		if (!exists(target) && is_dir(old)) {
			fprintf(stderr, "proprietary_import: restoring %s from an interrupted import\n",
			        target.c_str());
			move(old, target);
		}
		remove_tree(fresh);
	}

	void check_space(unsigned long long need)
	{
		struct statvfs vfs;
		if (statvfs(parent(target).c_str(), &vfs) != 0 || vfs.f_blocks == 0)
			return;  /* unknown: the copy itself fails if it does not fit */

		unsigned long long const avail =
			(unsigned long long)vfs.f_bavail*vfs.f_frsize;
		if (need > avail)
			fail("not enough space: need " + std::to_string(need >> 20)
			   + " MiB, free " + std::to_string(avail >> 20) + " MiB");
	}

	void unpack(Tar &tar, Manifest &m)
	{
		Tar::Entry e;
		while (tar.next(e)) {
			if (e.type == '5') { tar.data(e.size, [] (char const *, size_t) { }); continue; }
			if (e.type != '0' && e.type != 0)
				fail("not a regular file in the bundle: " + e.name);

			auto it = m.files.find(e.name);
			if (it == m.files.end() || it->second.seen)
				fail("not in the manifest: " + e.name);
			File &f = it->second;
			if (f.size != e.size)
				fail("wrong size: " + e.name);

			string const to = join(fresh, e.name);
			mkdirs(parent(to));
			int const out = open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC,
			                     (f.mode & 0777) | 0600);
			if (out < 0) fail("cannot create " + to + ": " + strerror(errno));

			Mueslios::Sha256 sha;
			bool ok = true;
			tar.data(e.size, [&] (char const *b, size_t n) {
				sha.update(b, n);
				for (size_t done = 0; ok && done < n; ) {
					ssize_t const w = write(out, b + done, n - done);
					if (w <= 0) ok = false; else done += size_t(w);
				}
			});
			if (close(out) != 0 || !ok) fail("write error in " + to);

			unsigned char digest[Mueslios::Sha256::DIGEST_SIZE];
			sha.finish(digest);
			if (hex(digest, sizeof(digest)) != f.sha256)
				fail("wrong hash: " + e.name);
			f.seen = true;
		}
		for (auto const &f : m.files)
			if (!f.second.seen) fail("absent from the bundle: " + f.first);
	}

	/* files of the former target not produced by its import: pushed by hand */
	unsigned carry_over(Manifest const &m)
	{
		if (!is_dir(target)) return 0;

		std::vector<string> const earlier = old_files(target);
		std::vector<string> files;
		walk(target, "", files);

		unsigned kept = 0;
		for (string const &f : files) {
			if (f == "SOURCE" || m.files.count(f)) continue;
			bool imported = false;
			for (string const &e : earlier) if (e == f) { imported = true; break; }
			if (imported) continue;
			copy_file(join(target, f), join(fresh, f));
			kept++;
		}
		return kept;
	}

	void write_source(Manifest const &m, string const &bundle)
	{
		string const path = join(fresh, "SOURCE");
		FILE *f = fopen(path.c_str(), "w");
		if (!f) fail("cannot create " + path);

		fprintf(f, "vendor_fingerprint %s\n", m.vendor_fp.c_str());
		fprintf(f, "system_fingerprint %s\n", m.system_fp.c_str());
		fprintf(f, "recipe %s\n", m.recipe.c_str());
		fprintf(f, "tested %s\n", m.tested.c_str());
		fprintf(f, "bundle %s\n", bundle.c_str());
		if (time_t const t = time(nullptr); t > 0)
			fprintf(f, "imported %lld\n", (long long)t);
		for (auto const &i : m.files)
			fprintf(f, "file %s %llu %s\n", i.first.c_str(), i.second.size,
			        i.second.sha256.c_str());
		for (string const &b : m.by_hand)
			fprintf(f, "by_hand %s\n", b.c_str());

		if (fclose(f) != 0) fail("write error in " + path);
	}

	void run(string const &bundle, string const &device)
	{
		recover();

		Tar tar { bundle };
		Manifest m = read_manifest(tar, device);
		check_space(m.bytes + 4096*m.files.size());

		unsigned kept = 0;
		try {
			mkdirs(fresh);
			unpack(tar, m);
			kept = carry_over(m);
			write_source(m, bundle);
		} catch (...) {
			remove_tree(fresh);
			throw;
		}

		remove_tree(old);
		if (is_dir(target)) move(target, old);
		move(fresh, target);

		if (m.tested != "yes")
			printf("warning: build %s is untested\n", m.vendor_fp.c_str());
		printf("imported %zu files (%llu MiB), %u files kept\n",
		       m.files.size(), m.bytes >> 20, kept);
	}

	void rollback()
	{
		recover();
		if (!is_dir(old))   fail("nothing to roll back to");
		if (!is_dir(target)) fail("no " + target);

		/* target -> .new, .old -> target, .new -> .old */
		move(target, fresh);
		move(old, target);
		move(fresh, old);
		printf("proprietary_import: rolled back to build %s\n",
		       source_value(target, "vendor_fingerprint").c_str());
	}
};

} /* anonymous namespace */


int main(int argc, char **argv)
{
	bool const rollback = argc == 3 && !strcmp(argv[1], "--rollback");
	if (!rollback && argc != 4) {
		fprintf(stderr, "usage: proprietary_import <bundle> <target> <device>\n"
		                "       proprietary_import --rollback <target>\n");
		return 2;
	}

	try {
		if (rollback) {
			Import { argv[2] }.rollback();
		} else {
			Import { argv[2] }.run(argv[1], argv[3]);
		}
	} catch (Failure const &f) {
		fprintf(stderr, "proprietary_import: %s\n", f.message.c_str());
		return 1;
	}
	return 0;
}
