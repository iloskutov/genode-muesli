/*
 * \brief  Copy the data of this phone into MüesliOS' storage
 * \author Ivan Loskutov
 * \date   2026-11-21
 *
 *   phone_data_import import <source> <target>
 *   phone_data_import check  <source> <target>
 *
 * The data that belongs to one phone and is in no factory image
 * is read on the
 * phone itself. <source> holds the phone's partitions and the boot loader's
 * device tree, as the import's VFS mounts them:
 *
 *   efs/             f2fs of 'efs':            nv_normal.bin, nv_protected.bin
 *   modem_userdata/  f2fs of 'modem_userdata': replay/dds.bin
 *   persist/         ext4 of 'persist':        modem/cpsha, sensors/
 *   boot_dtb         ROM of core: /chosen of the boot loader's device tree
 *   boot_config      ROM of core: the boot loader's bootconfig
 *
 * <target> (/data/device) gets them at the paths of the phone demo's device
 * archive (repos/pixel/tool/pull_modem_files):
 *
 *   efs/nv_normal.bin, efs/nv_protected.bin       NV of the modem
 *   efs/nv_normal.bin.md5, efs/nv_protected.bin.md5
 *                                  md5(file + "Samsung_SIT_RIL"), as rfsd
 *                                  checks them
 *   persist/cpsha                  CP signature
 *   persist/sensors/...            the sensors' calibration (the USF
 *                                  registry of the sensor HAL), every file
 *                                  of the tree, if the phone has it
 *   modem_userdata/replay/dds.bin  replay region of the modem
 *   devicetree/rfid, devicetree/imei1, devicetree/imei2
 *                                  /chosen/plat/rfid, /chosen/config/imei*
 *   cmdline                        /chosen/bootargs and a newline, as
 *                                  Android's /proc/cmdline
 *   bootconfig                     the 'androidboot.*' options (Android's
 *                                  /proc/bootconfig, as the boot loader
 *                                  wrote it)
 *   MANIFEST                       'format 1', then 'file <sha256> <size>
 *                                  <path>' for each file above
 *
 * 'import' writes all of it to <target>.new and replaces <target> by it
 * (the former one is removed). 'check' reads the sources again and compares
 * them with <target>'s MANIFEST and files: "all as imported" or the
 * differing paths, exit code 1.
 *
 * The data is private: the tool prints paths, sizes and counts, never the
 * content. Portable POSIX: the same file is built for Genode (libc) and for
 * the host test (test/).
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
#include <unistd.h>

#include <map>
#include <string>
#include <vector>

#include <mueslios/sha256.h>
#include <hacl/hacl.h>

using std::string;
using Bytes = std::vector<unsigned char>;


static void out(char const *prefix, string const &msg)
{
	printf("%s%s\n", prefix, msg.c_str());
	fflush(stdout);
}

static int failed(string const &msg)
{
	out("phone_data_import: ", msg);
	return 1;
}

static bool read_file(string const &path, Bytes &bytes)
{
	int const fd = open(path.c_str(), O_RDONLY);
	if (fd < 0)
		return false;

	bytes.clear();
	unsigned char buf[16*1024];
	for (;;) {
		ssize_t const n = read(fd, buf, sizeof(buf));
		if (n < 0) { close(fd); return false; }
		if (n == 0) break;
		bytes.insert(bytes.end(), buf, buf + n);
	}
	close(fd);
	return true;
}

static bool write_file(string const &path, Bytes const &bytes)
{
	int const fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return false;

	size_t done = 0;
	while (done < bytes.size()) {
		ssize_t const n = write(fd, bytes.data() + done, bytes.size() - done);
		if (n <= 0) { close(fd); return false; }
		done += size_t(n);
	}
	bool const ok = fsync(fd) == 0;
	if (close(fd) != 0 || !ok)
		return false;

	/* a write that the file system refused is only seen in the size */
	struct stat st { };
	return stat(path.c_str(), &st) == 0 && size_t(st.st_size) == bytes.size();
}

static bool make_dirs(string const &path)
{
	for (size_t i = 1; i <= path.size(); i++) {
		if (i < path.size() && path[i] != '/')
			continue;
		string const dir = path.substr(0, i);
		if (mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST)
			return false;
	}
	return true;
}

static bool remove_tree(string const &path)
{
	struct stat st { };
	if (lstat(path.c_str(), &st) != 0)
		return errno == ENOENT;

	if (S_ISDIR(st.st_mode)) {
		DIR *dir = opendir(path.c_str());
		if (!dir)
			return false;
		std::vector<string> names;
		while (dirent *e = readdir(dir))
			if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
				names.push_back(e->d_name);
		closedir(dir);
		for (string const &n : names)
			if (!remove_tree(path + "/" + n))
				return false;
		return rmdir(path.c_str()) == 0;
	}
	return unlink(path.c_str()) == 0;
}

/*
 * Read every regular file below 'path' into 'files' at 'to' + its path
 * below 'path'; a missing 'path' is no error
 */
using Files = std::map<string, Bytes>;

static bool read_tree(string const &path, string const &to, Files &files, string &error)
{
	struct stat st { };
	if (lstat(path.c_str(), &st) != 0) {
		if (errno == ENOENT) return true;
		error = "cannot read " + to;
		return false;
	}
	if (S_ISREG(st.st_mode)) {
		if (!read_file(path, files[to])) {
			error = "cannot read " + to;
			return false;
		}
		return true;
	}
	if (!S_ISDIR(st.st_mode))
		return true;

	DIR *dir = opendir(path.c_str());
	if (!dir) {
		error = "cannot read " + to;
		return false;
	}
	std::vector<string> names;
	while (dirent *e = readdir(dir))
		if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
			names.push_back(e->d_name);
	closedir(dir);
	for (string const &n : names)
		if (!read_tree(path + "/" + n, to + "/" + n, files, error))
			return false;
	return true;
}

static string hex(unsigned char const *p, size_t n)
{
	static char const digits[] = "0123456789abcdef";
	string s;
	for (size_t i = 0; i < n; i++) {
		s += digits[p[i] >> 4];
		s += digits[p[i] & 15];
	}
	return s;
}

static string sha256(Bytes const &bytes)
{
	Mueslios::Sha256 h;
	h.update(bytes.data(), (unsigned long)bytes.size());
	unsigned char digest[Mueslios::Sha256::DIGEST_SIZE];
	h.finish(digest);
	return hex(digest, sizeof(digest));
}


/*
 * The properties of a flattened device tree, by node path and name
 */
struct Device_tree
{
	std::map<string, Bytes> props;   /* "/chosen/config/imei1" -> value */

	static unsigned be32(Bytes const &b, size_t off)
	{
		return unsigned(b[off]) << 24 | unsigned(b[off + 1]) << 16
		     | unsigned(b[off + 2]) << 8 | unsigned(b[off + 3]);
	}

	/**
	 * Parse the blob, keep the properties below "/chosen"
	 */
	bool parse(Bytes const &b)
	{
		enum { BEGIN_NODE = 1, END_NODE = 2, PROP = 3, NOP = 4, END = 9 };

		if (b.size() < 40 || be32(b, 0) != 0xd00dfeed)
			return false;

		size_t const total   = be32(b, 4);
		size_t const structs = be32(b, 8);
		size_t const strings = be32(b, 12);
		if (total > b.size() || structs >= total || strings >= total)
			return false;

		std::vector<string> path;
		size_t pos = structs;

		auto align = [] (size_t v) { return (v + 3) & ~size_t(3); };

		while (pos + 4 <= total) {
			unsigned const token = be32(b, pos); pos += 4;

			if (token == BEGIN_NODE) {
				size_t end = pos;
				while (end < total && b[end]) end++;
				if (end >= total) return false;
				string name((char const *)&b[pos], end - pos);
				size_t const at = name.find('@');
				path.push_back(at == string::npos ? name : name.substr(0, at));
				pos = align(end + 1);
			}
			else if (token == END_NODE) {
				if (path.empty()) return false;
				path.pop_back();
			}
			else if (token == PROP) {
				if (pos + 8 > total) return false;
				size_t const len     = be32(b, pos);
				size_t const nameoff = be32(b, pos + 4);
				pos += 8;
				if (pos + len > total || strings + nameoff >= total) return false;

				string node;
				for (size_t i = 1; i < path.size(); i++) node += "/" + path[i];

				if (node == "/chosen" || node.rfind("/chosen/", 0) == 0) {
					char const *name = (char const *)&b[strings + nameoff];
					props[node + "/" + name] = Bytes(b.begin() + long(pos),
					                                 b.begin() + long(pos + len));
				}
				pos = align(pos + len);
			}
			else if (token == NOP) { }
			else if (token == END) return true;
			else return false;
		}
		return false;
	}
};


/*
 * What the import produces, by path below <target>
 */
static bool collect(string const &src, Files &files, string &error)
{
	struct Copy { char const *from, *to; };
	Copy const copies[] = {
		{ "efs/nv_normal.bin",             "efs/nv_normal.bin"             },
		{ "efs/nv_protected.bin",          "efs/nv_protected.bin"          },
		{ "persist/modem/cpsha",           "persist/cpsha"                 },
		{ "modem_userdata/replay/dds.bin", "modem_userdata/replay/dds.bin" },
	};

	for (Copy const &c : copies) {
		Bytes bytes;
		if (!read_file(src + "/" + c.from, bytes)) {
			error = string("cannot read ") + c.from;
			return false;
		}
		files[c.to] = bytes;
	}

	/* the sensors' calibration of the phone, if it has one */
	if (!read_tree(src + "/persist/sensors", "persist/sensors", files, error))
		return false;

	/* rfsd checks the NV files against their salted checksums */
	for (char const *nv : { "efs/nv_normal.bin", "efs/nv_protected.bin" }) {
		Bytes salted = files[nv];
		static char const salt[] = "Samsung_SIT_RIL";
		salted.insert(salted.end(), salt, salt + sizeof(salt) - 1);
		unsigned char digest[16];
		Hacl_Hash_MD5_hash(digest, salted.data(), unsigned(salted.size()));
		string const md5 = hex(digest, sizeof(digest));
		files[string(nv) + ".md5"] = Bytes(md5.begin(), md5.end());
	}

	Bytes blob;
	Device_tree dt;
	if (!read_file(src + "/boot_dtb", blob) || !dt.parse(blob)) {
		error = "no device tree of the boot loader";
		return false;
	}

	struct Prop { char const *name, *to; };
	Prop const props[] = {
		{ "/chosen/plat/rfid",     "devicetree/rfid"  },
		{ "/chosen/config/imei1",  "devicetree/imei1" },
		{ "/chosen/config/imei2",  "devicetree/imei2" },
	};
	for (Prop const &p : props) {
		auto const it = dt.props.find(p.name);
		if (it == dt.props.end()) {
			error = string("no ") + p.name + " in the device tree";
			return false;
		}
		files[p.to] = it->second;
	}

	/* /proc/cmdline: the string without its null, with a newline */
	auto const args = dt.props.find("/chosen/bootargs");
	if (args == dt.props.end()) {
		error = "no /chosen/bootargs in the device tree";
		return false;
	}
	Bytes cmdline = args->second;
	while (!cmdline.empty() && cmdline.back() == 0) cmdline.pop_back();
	cmdline.push_back('\n');
	files["cmdline"] = cmdline;

	/*
	 * The text ends at the first null: the boot loader pads the bootconfig
	 * with nulls, the ROM is page-sized
	 */
	Bytes config;
	if (!read_file(src + "/boot_config", config)) {
		error = "no bootconfig of the boot loader";
		return false;
	}
	for (size_t i = 0; i < config.size(); i++)
		if (config[i] == 0) { config.resize(i); break; }
	files["bootconfig"] = config;

	return true;
}

static Bytes manifest(Files const &files)
{
	string m = "format 1\n";
	for (auto const &f : files)
		m += "file " + sha256(f.second) + " " + std::to_string(f.second.size())
		   + " " + f.first + "\n";
	return Bytes(m.begin(), m.end());
}

static int cmd_import(string const &src, string const &target)
{
	Files files;
	string error;
	if (!collect(src, files, error))
		return failed(error);

	string const tmp = target + ".new";
	if (!remove_tree(tmp))
		return failed("cannot remove " + tmp);

	for (auto const &f : files) {
		string const path = tmp + "/" + f.first;
		if (!make_dirs(path.substr(0, path.rfind('/'))) || !write_file(path, f.second))
			return failed("cannot write " + path + " (storage full?)");
	}
	if (!write_file(tmp + "/MANIFEST", manifest(files)))
		return failed("cannot write " + tmp + "/MANIFEST (storage full?)");

	if (!remove_tree(target))
		return failed("cannot remove the former " + target);
	if (rename(tmp.c_str(), target.c_str()) != 0)
		return failed("cannot rename " + tmp);

	unsigned long long bytes = 0;
	for (auto const &f : files) bytes += f.second.size();
	out("phone_data_import: ", "imported " + std::to_string(files.size())
	    + " files (" + std::to_string((bytes + 1023)/1024) + " KiB)");
	return 0;
}

static int cmd_check(string const &src, string const &target)
{
	Bytes m;
	if (!read_file(target + "/MANIFEST", m))
		return failed("no phone data in " + target + " (lf phone_data import)");

	Files files;
	string error;
	if (!collect(src, files, error))
		return failed(error);

	/* the manifest of the sources, the manifest and files of the target */
	std::vector<string> differ;
	string const want(m.begin(), m.end());
	string const now = [&] { Bytes b = manifest(files); return string(b.begin(), b.end()); }();

	for (auto const &f : files) {
		Bytes stored;
		if (!read_file(target + "/" + f.first, stored) || stored != f.second)
			differ.push_back(f.first);
	}
	if (differ.empty() && now != want)
		differ.push_back("MANIFEST");

	if (differ.empty()) {
		out("phone_data_import: ", "all as imported ("
		    + std::to_string(files.size()) + " files)");
		return 0;
	}
	string list;
	for (string const &d : differ) list += (list.empty() ? "" : ", ") + d;
	return failed("differs from the phone: " + list);
}

int main(int argc, char **argv)
{
	if (argc == 4 && !strcmp(argv[1], "import"))
		return cmd_import(argv[2], argv[3]);

	if (argc == 4 && !strcmp(argv[1], "check"))
		return cmd_check(argv[2], argv[3]);

	fprintf(stderr, "usage: phone_data_import import|check <source> <target>\n");
	return 2;
}
