/*
 * Host test: Mueslios::Lp (super partition metadata) and Mueslios::Sha256
 *
 *   test_lp_metadata                      SHA-256 vectors only
 *   test_lp_metadata <super.img> <outdir> + parse <super.img> (slot 0),
 *                                           print the partitions, write
 *                                           each served one to
 *                                           <outdir>/<name>.img, run the
 *                                           corruption/attribute checks
 */
#include <mueslios/lp_metadata.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>

static int failures = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

using namespace Mueslios;
using namespace Mueslios::Lp;


static std::string hex(Sha256 sha)
{
	u8 d[Sha256::DIGEST_SIZE];
	sha.finish(d);
	std::string s;
	char b[3];
	for (u8 c : d) { std::snprintf(b, sizeof(b), "%02x", c); s += b; }
	return s;
}


static void test_sha256()
{
	{ Sha256 s; CHECK(hex(s) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"); }
	{ Sha256 s; s.update("abc", 3);
	  CHECK(hex(s) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"); }
	{ char const *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
	  Sha256 s; s.update(m, std::strlen(m));
	  CHECK(hex(s) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"); }
	{ Sha256 s; std::vector<char> a(1000000, 'a'); s.update(a.data(), a.size());
	  CHECK(hex(s) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"); }
}


static void store_sha(u8 *dst, u8 const *data, unsigned long len)
{
	Sha256 s; s.update(data, len); s.finish(*(u8 (*)[32])dst);
}


/* recompute tables and header checksums of slot 'm' after an edit */
static void reseal(u8 *m)
{
	u32 const header_size = le32(m + 8), tables_size = le32(m + 44);
	store_sha(m + 48, m + header_size, tables_size);
	std::memset(m + 12, 0, 32);
	u8 sum[32];
	Sha256 s; s.update(m, header_size); s.finish(sum);
	std::memcpy(m + 12, sum, 32);
}


static int test_image(char const *path, char const *outdir)
{
	FILE *f = std::fopen(path, "rb");
	if (!f) { std::printf("cannot open %s\n", path); return 1; }
	std::vector<u8> img;
	{
		u8 buf[1 << 16];
		size_t n;
		while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
			img.insert(img.end(), buf, buf + n);
		std::fclose(f);
	}

	Geometry geo;
	Error e = geo.parse(img.data() + GEOMETRY_OFFSET, GEOMETRY_SIZE);
	CHECK(e == Error::NONE);
	if (e != Error::NONE) { std::printf("geometry: %s\n", string(e)); return 1; }

	Geometry backup;
	CHECK(backup.parse(img.data() + GEOMETRY_OFFSET + GEOMETRY_SIZE, GEOMETRY_SIZE) == Error::NONE);

	std::printf("geometry: metadata_max_size %u slots %u logical_block_size %u\n",
	            geo.metadata_max_size, geo.metadata_slot_count, geo.logical_block_size);

	u8 *slot0 = img.data() + geo.slot_offset(0);
	Metadata md;
	e = md.parse(slot0, geo.metadata_max_size);
	CHECK(e == Error::NONE);
	if (e != Error::NONE) { std::printf("metadata: %s\n", string(e)); return 1; }

	std::printf("metadata: version 10.%u, %u partitions\n", le16(slot0 + 6), md.partition_count());

	unsigned served = 0;
	md.for_each_partition([&] (Partition const &p) {
		View v;
		Servable const s = md.servable(p, 4096, v);
		std::printf("  %-20s attr 0x%x extents %u: %s", p.name, p.attributes,
		            p.num_extents, string(s));
		if (s == Servable::YES) {
			std::printf(" (offset %llu size %llu)", v.offset, v.size);
			CHECK(v.offset + v.size <= img.size());
			std::string const out = std::string(outdir) + "/" + p.name + ".img";
			FILE *o = std::fopen(out.c_str(), "wb");
			CHECK(o != nullptr);
			if (o) {
				CHECK(std::fwrite(img.data() + v.offset, 1, v.size, o) == v.size);
				std::fclose(o);
			}
			served++;
		}
		std::printf("\n");
	});
	CHECK(served > 0);

	/* a flipped byte in each checksummed region is detected */
	{
		std::vector<u8> g(img.begin() + GEOMETRY_OFFSET,
		                  img.begin() + GEOMETRY_OFFSET + GEOMETRY_SIZE);
		g[44] ^= 1;
		Geometry x;
		CHECK(x.parse(g.data(), g.size()) == Error::GEOMETRY_CHECKSUM);
	}
	std::vector<u8> m(slot0, slot0 + geo.metadata_max_size);
	{
		std::vector<u8> c = m; c[100] ^= 1;
		Metadata x;
		CHECK(x.parse(c.data(), c.size()) == Error::HEADER_CHECKSUM);
	}
	{
		std::vector<u8> c = m; c[le32(m.data() + 8)] ^= 1;
		Metadata x;
		CHECK(x.parse(c.data(), c.size()) == Error::TABLES_CHECKSUM);
	}
	{
		std::vector<u8> c = m; c[0] ^= 1;
		Metadata x;
		CHECK(x.parse(c.data(), c.size()) == Error::HEADER_MAGIC);
	}
	{
		Metadata x;
		CHECK(x.parse(m.data(), 64) == Error::SHORT_BUFFER);
	}

	/* the first served partition, marked 'updated' or 'disabled', is not served */
	u32 first = ~0u;
	for (u32 i = 0; i < md.partition_count() && first == ~0u; i++) {
		View v;
		if (md.servable(md.partition(i), 4096, v) == Servable::YES) first = i;
	}
	u32 const header_size = le32(m.data() + 8);
	u32 const part_off    = le32(m.data() + 80), part_size = le32(m.data() + 88);
	u8 *attr = m.data() + header_size + part_off + first*part_size + 36;

	for (u32 bit : { u32(ATTR_UPDATED), u32(ATTR_DISABLED) }) {
		std::vector<u8> c = m;
		u8 *a = c.data() + (attr - m.data());
		a[0] |= u8(bit);
		reseal(c.data());
		Metadata x;
		CHECK(x.parse(c.data(), c.size()) == Error::NONE);
		View v;
		Servable const s = x.servable(x.partition(first), 4096, v);
		CHECK(s == (bit == ATTR_UPDATED ? Servable::UPDATED : Servable::DISABLED));
	}

	/* an extent index beyond the extent table is refused */
	{
		std::vector<u8> c = m;
		u8 *fe = c.data() + (attr - m.data()) + 4;
		fe[0] = 0xff; fe[1] = 0xff;
		reseal(c.data());
		Metadata x;
		CHECK(x.parse(c.data(), c.size()) == Error::EXTENT_INDEX);
	}

	/* an alignment the partition does not meet */
	{
		View v;
		Servable const s = md.servable(md.partition(first), 1 << 30, v);
		CHECK(s == Servable::UNALIGNED);
	}
	return 0;
}


int main(int argc, char **argv)
{
	test_sha256();

	if (argc == 3 && test_image(argv[1], argv[2]))
		failures++;

	std::printf("%d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
