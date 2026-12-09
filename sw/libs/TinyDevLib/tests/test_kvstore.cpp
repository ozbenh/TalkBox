/*
 * Host tests of the key-value store (tdl_kvstore.h) and the file-backed
 * flash (tdl_flash_linux.h).
 *
 * The store runs on a fake flash in RAM that holds it to NOR's rules
 * (programming only clears bits, erase and program aligned), counts
 * what is done to it, and can cut the power: the operation under way is
 * torn (a part of it done, at random), and everything after it fails,
 * until the store is opened afresh on what is left, as after a restart.
 */
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

#include <unistd.h>

#include "tdl_flash_linux.h"
#include "tdl_kvstore.h"

#include "check.h"

class FakeFlash : public Tdl::Flash {
public:
	FakeFlash(size_t size, size_t sector = 4096, size_t page = 256)
		: m_mem(size, 0xff), m_sector(sector), m_page(page), m_erases(0),
		  m_programs(0), m_bad(0), m_cut_at(-1), m_ops(0), m_dead(false),
		  m_rng(1) { }

	virtual bool		valid() const		{ return true; }
	virtual size_t		size() const		{ return m_mem.size(); }
	virtual size_t		sector_size() const	{ return m_sector; }
	virtual size_t		page_size() const	{ return m_page; }
	virtual const uint8_t *	map() const		{ return m_mem.data(); }
	virtual bool	        can_map() const		{ return true; }

	virtual int read(uint32_t offset, uint8_t *data, size_t len)
	{
		if (!data || offset > m_mem.size())
			return Tdl::ERR_PARAM;
		size_t avail_len = m_mem.size() - offset;
		if (len > avail_len)
			len = avail_len;
		memcpy(data, &m_mem[offset], len);

		return (int)len;
	}

	virtual int erase(uint32_t offset, size_t len)
	{
		if (offset % m_sector || len % m_sector || offset + len > m_mem.size()) {
			m_bad++;
			return Tdl::ERR_PARAM;
		}
		if (cut()) {
			/* Torn: some bytes erased, at random */
			for (size_t i = 0; i < len; i++)
				if (m_rng() % 2)
					m_mem[offset + i] = 0xff;
			return Tdl::ERR_IO;
		}
		if (m_dead)
			return Tdl::ERR_IO;
		memset(&m_mem[offset], 0xff, len);
		m_erases++;
		return Tdl::ERR_OK;
	}

	virtual int program(uint32_t offset, const uint8_t *data, size_t len)
	{
		if (offset % m_page || len % m_page || offset + len > m_mem.size()) {
			m_bad++;
			return Tdl::ERR_PARAM;
		}
		if (cut()) {
			/* Torn: some bits cleared, at random */
			for (size_t i = 0; i < len; i++)
				m_mem[offset + i] &= data[i] | (uint8_t)m_rng();
			return Tdl::ERR_IO;
		}
		if (m_dead)
			return Tdl::ERR_IO;
		for (size_t i = 0; i < len; i++)
			m_mem[offset + i] &= data[i];
		m_programs++;
		return Tdl::ERR_OK;
	}

	/* The power goes during operation n from now (0: the next one) */
	void cut_at(int n, unsigned int seed)
	{
		m_cut_at = n;
		m_ops = 0;
		m_rng.seed(seed);
	}

	/* Back on, after a restart */
	void restore()
	{
		m_cut_at = -1;
		m_dead = false;
	}

	inline bool dead() const	{ return m_dead; }

	std::vector<uint8_t> m_mem;
	size_t		m_sector;
	size_t		m_page;
	unsigned int	m_erases;
	unsigned int	m_programs;
	unsigned int	m_bad;		/* misaligned or out of range */

private:
	bool cut()
	{
		if (m_dead || m_cut_at < 0)
			return false;
		if (m_ops++ != m_cut_at)
			return false;
		m_dead = true;
		return true;
	}

	int		m_cut_at;
	int		m_ops;
	bool		m_dead;
	std::mt19937	m_rng;
};

static std::string get(Tdl::KVStore *kv, uint32_t key)
{
	char buf[512];
	int n = kv->get(key, buf, sizeof(buf));

	if (n < 0)
		return "<none>";
	return std::string(buf, n);
}

static int set(Tdl::KVStore *kv, uint32_t key, const std::string &v)
{
	return kv->set(key, v.data(), v.size());
}

static void test_basics()
{
	FakeFlash f(2 * 4096);
	Tdl::KVStore kv(&f);
	const uint32_t FONT = Tdl::kv_key("FONT");

	CHECK(FONT == 0x464f4e54u);
	CHECK(kv.valid());
	CHECK(get(&kv, FONT) == "<none>");
	CHECK(kv.del(FONT) == Tdl::ERR_NOT_FOUND);
	CHECK(f.m_erases == 0 && f.m_programs == 0);

	CHECK(set(&kv, FONT, "muMatrix 8") == Tdl::ERR_OK);
	CHECK(get(&kv, FONT) == "muMatrix 8");
	CHECK(set(&kv, FONT, "Fixed 5x7") == Tdl::ERR_OK);
	CHECK(get(&kv, FONT) == "Fixed 5x7");

	/* The same value again writes nothing */
	unsigned int programs = f.m_programs, erases = f.m_erases;
	CHECK(set(&kv, FONT, "Fixed 5x7") == Tdl::ERR_OK);
	CHECK(f.m_programs == programs && f.m_erases == erases);

	/* A short buffer gets the start, and the whole length back */
	char small[3];
	CHECK(kv.get(FONT, small, sizeof(small)) == 9);
	CHECK(!memcmp(small, "Fix", 3));

	/* An empty value is a delete */
	CHECK(kv.set(1, "Tst", 3) == Tdl::ERR_OK);
	CHECK(kv.set(1, nullptr, 0) == Tdl::ERR_OK);
	CHECK(kv.get(1, small, sizeof(small)) == Tdl::ERR_NOT_FOUND);
	CHECK(kv.del(1) == Tdl::ERR_NOT_FOUND);

	/* Not allowed */
	CHECK(kv.set(0xffffffffu, "x", 1) == Tdl::ERR_PARAM);
	CHECK(kv.set(2, nullptr, 1) == Tdl::ERR_PARAM);
	std::string huge(4096, 'x');
	CHECK(set(&kv, 2, huge) == Tdl::ERR_PARAM);

	/* Kept: a new store on the same flash finds it all */
	Tdl::KVStore again(&f);
	CHECK(get(&again, FONT) == "Fixed 5x7");
	CHECK(get(&again, 1) == "<none>");
	CHECK(f.m_bad == 0);
}

static void test_geometry()
{
	/* An odd number of sectors, or none, isn't usable */
	FakeFlash odd(3 * 4096);
	Tdl::KVStore kv_odd(&odd);
	CHECK(!kv_odd.valid());
	CHECK(set(&kv_odd, 1, "x") == Tdl::ERR_PARAM);
	CHECK(kv_odd.get(1, nullptr, 0) == Tdl::ERR_PARAM);

	/* Written with one geometry, read with another: foreign, so empty,
	 * and formatted afresh by the first write
	 */
	FakeFlash f(4 * 4096);
	{
		Tdl::KVStore kv(&f);
		CHECK(set(&kv, 1, "one") == Tdl::ERR_OK);
		CHECK(get(&kv, 1) == "one");
	}
	FakeFlash g(2 * 4096);
	memcpy(g.m_mem.data(), f.m_mem.data(), 2 * 4096);
	{
		Tdl::KVStore kv(&g);
		CHECK(get(&kv, 1) == "<none>");
		CHECK(set(&kv, 2, "two") == Tdl::ERR_OK);
	}
	{
		Tdl::KVStore kv(&g);
		CHECK(get(&kv, 1) == "<none>");
		CHECK(get(&kv, 2) == "two");
	}

	/* Rubbish: empty, then usable */
	FakeFlash r(2 * 4096);
	std::mt19937 rng(7);
	for (auto &b : r.m_mem)
		b = rng();
	{
		Tdl::KVStore kv(&r);
		CHECK(kv.valid());
		CHECK(get(&kv, 1) == "<none>");
		CHECK(set(&kv, 1, "fresh") == Tdl::ERR_OK);
	}
	{
		Tdl::KVStore kv(&r);
		CHECK(get(&kv, 1) == "fresh");
	}
	CHECK(f.m_bad == 0 && g.m_bad == 0 && r.m_bad == 0);
}

/* Many updates: the log fills and is compacted, over and over */
static void test_compaction()
{
	FakeFlash f(2 * 4096);
	Tdl::KVStore kv(&f);
	std::map<uint32_t, std::string> want;

	for (int i = 0; i < 3000; i++) {
		uint32_t key = 1 + i % 7;
		std::string v = "value " + std::to_string(i) + std::string(i % 40, '*');
		if (i % 11 == 10) {
			CHECK(kv.del(key) == (want.count(key) ? Tdl::ERR_OK : Tdl::ERR_NOT_FOUND));
			want.erase(key);
		} else {
			CHECK(set(&kv, key, v) == Tdl::ERR_OK);
			want[key] = v;
		}
	}
	CHECK(f.m_erases > 10);
	for (uint32_t key = 1; key <= 7; key++)
		CHECK(get(&kv, key) == (want.count(key) ? want[key] : "<none>"));

	Tdl::KVStore again(&f);
	for (uint32_t key = 1; key <= 7; key++)
		CHECK(get(&again, key) == (want.count(key) ? want[key] : "<none>"));
	CHECK(f.m_bad == 0);
}

/* Full: what doesn't fit is refused, and the rest is kept */
static void test_full()
{
	FakeFlash f(2 * 4096);
	Tdl::KVStore kv(&f);
	std::string v(100, 'v');
	uint32_t key;
	int err = Tdl::ERR_OK;

	for (key = 1; key < 1000; key++) {
		err = set(&kv, key, v + std::to_string(key));
		if (err != Tdl::ERR_OK)
			break;
	}
	CHECK(err == Tdl::ERR_MEMORY);
	CHECK(key > 20);
	for (uint32_t k = 1; k < key; k++)
		CHECK(get(&kv, k) == v + std::to_string(k));
	CHECK(get(&kv, key) == "<none>");

	/* Room again once some go */
	for (uint32_t k = 1; k < 5; k++)
		CHECK(kv.del(k) == Tdl::ERR_OK);
	CHECK(set(&kv, key, "fits") == Tdl::ERR_OK);

	Tdl::KVStore again(&f);
	CHECK(get(&again, key) == "fits");
	CHECK(get(&again, 1) == "<none>");
	CHECK(get(&again, 5) == v + "5");
	CHECK(f.m_bad == 0);
}

/*
 * The power cut at every erase and program of a run of writes, each
 * torn a different way: after the restart, every key holds the value it
 * had before the write under way, or the one it was being given, never
 * anything else; and the store carries on working.
 */
static void test_power_cuts()
{
	unsigned int runs = 0, cuts = 0;

	for (unsigned int seed = 1; seed <= 12; seed++) {
		for (int at = 0; ; at++) {
			FakeFlash f(2 * 4096);
			std::map<uint32_t, std::string> want;
			std::mt19937 rng(seed);
			bool cut = false;

			/* A store well into its life, compactions included */
			{
				Tdl::KVStore kv(&f);
				for (int i = 0; i < 200; i++) {
					uint32_t key = 1 + rng() % 6;
					std::string v((rng() % 89 + 1), 'a' + rng() % 26);
					CHECK(set(&kv, key, v) == Tdl::ERR_OK);
					want[key] = v;
				}
			}

			/* Then writes, the power going during one of them */
			uint32_t key = 0;
			std::string old, val;
			bool removing = false;
			f.cut_at(at, seed * 1000 + at);
			{
				Tdl::KVStore kv(&f);
				for (int i = 0; i < 60 && !f.dead(); i++) {
					key = 1 + rng() % 6;
					old = want.count(key) ? want[key] : "<none>";
					removing = rng() % 5 == 0;
					val = std::string((rng() % 89 + 1), 'A' + rng() % 26);
					int err = removing ? kv.del(key) : set(&kv, key, val);
					if (f.dead()) {
						cut = true;
						break;
					}
					CHECK(err == (removing && old == "<none>" ? Tdl::ERR_NOT_FOUND : Tdl::ERR_OK));
					if (removing)
						want.erase(key);
					else
						want[key] = val;
				}
			}
			if (!cut)
				break;
			cuts++;

			/* The restart */
			f.restore();
			Tdl::KVStore kv(&f);
			std::string now = get(&kv, key);
			std::string fresh = removing ? "<none>" : val;
			CHECK(now == old || now == fresh);
			want[key] = now;
			if (now == "<none>")
				want.erase(key);
			for (auto &kvp : want)
				CHECK(get(&kv, kvp.first) == kvp.second);

			/* And it carries on */
			for (int i = 0; i < 80; i++) {
				uint32_t k = 1 + rng() % 6;
				std::string v((rng() % 89 + 1), '0' + rng() % 10);
				CHECK(set(&kv, k, v) == Tdl::ERR_OK);
				want[k] = v;
			}
			Tdl::KVStore again(&f);
			for (auto &kvp : want)
				CHECK(get(&again, kvp.first) == kvp.second);
			CHECK(f.m_bad == 0);
			runs++;
		}
	}
	printf("power cuts: %u runs, %u cuts\n", runs, cuts);
	CHECK(cuts > 100);
}

/* The file stands for flash: erased when new, bits only cleared, kept */
static void test_flash_linux()
{
	const char *tmp = getenv("TMPDIR");
	std::string path = std::string(tmp ? tmp : "/var/tmp") + "/tdl_flash_XXXXXX";
	std::vector<char> name(path.begin(), path.end());
	name.push_back(0);
	int fd = mkstemp(name.data());
	CHECK(fd >= 0);
	close(fd);

	{
		Tdl::FlashLinux f(name.data(), 2 * 4096);
		CHECK(f.valid());
		CHECK(f.size() == 8192 && f.sector_size() == 4096 && f.page_size() == 256);
		CHECK(f.map()[0] == 0xff && f.map()[8191] == 0xff);

		uint8_t page[256];
		memset(page, 0xff, sizeof(page));
		page[0] = 0x0f;
		page[1] = 0xf0;
		CHECK(f.program(256, page, 256) == Tdl::ERR_OK);
		page[0] = 0xf3;
		CHECK(f.program(256, page, 256) == Tdl::ERR_OK);
		CHECK(f.map()[256] == 0x03 && f.map()[257] == 0xf0 && f.map()[258] == 0xff);

		CHECK(f.program(100, page, 256) == Tdl::ERR_PARAM);
		CHECK(f.erase(100, 4096) == Tdl::ERR_PARAM);
		CHECK(f.erase(0, 4096) == Tdl::ERR_OK);
		CHECK(f.map()[256] == 0xff);

		Tdl::KVStore kv(&f);
		CHECK(set(&kv, Tdl::kv_key("FONT"), "Spleen 5x8") == Tdl::ERR_OK);
	}
	{
		Tdl::FlashLinux f(name.data(), 2 * 4096);
		Tdl::KVStore kv(&f);
		CHECK(get(&kv, Tdl::kv_key("FONT")) == "Spleen 5x8");
	}
	{
		Tdl::FlashLinux bad(name.data(), 4096 + 100);
		CHECK(!bad.valid());
	}
	unlink(name.data());
}

int main()
{
	test_basics();
	test_geometry();
	test_compaction();
	test_full();
	test_power_cuts();
	test_flash_linux();
	return test_result();
}
