// src/patches/goldsrc_loading.c against the engine's own code on random textures and files:
// the colors, the palette left behind, what is passed on and every checksum must be the same.
//
//   valve32-test-goldsrc-loading <Half-Life folder> [textures]
#define main render_main
#include "test-x87-render.c"
#undef main
#include <stdarg.h>
#include "../src/patches/goldsrc_loading.c"

// Nothing is installed: the replacements are called directly, and the engine's code stays whole
int patch_jump(struct image *img, const char *name, struct hfn *h) { (void)h; return macho_local_sym(img, name) != 0; }
g32 patch_take_over(struct image *img, const char *name, struct hfn *h) { (void)h; return macho_local_sym(img, name); }

static unsigned asked, left_to_it;
uint64_t gcall(g32 fn, int count, ...)
{
	uint32_t v[8];
	va_list l;
	va_start(l, count);
	for (int i = 0; i < count; i++) v[i] = va_arg(l, uint32_t);
	va_end(l);
	if (fn == subscribed) return ++asked;
	left_to_it += fn == upload16;
	return run(fn, count, v, NULL);
}

enum { PIXELS = 0x30000000, PALETTE = PIXELS + 0x200000, PASSED = PIXELS + 0x201000, ROOM = 0x202000 };
static uint64_t hash(uint64_t h, const void *p, size_t n)
{
	for (const uint8_t *b = p; n--; b++) h = (h ^ *b) * 0x100000001b3u;
	return h;
}
static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
#define SEED(i) (((uint64_t)(i) + 1) * 0x9e3779b97f4a7c15u)

static void make_texture(unsigned i, uint32_t *a)
{
	rng = SEED(i);
	uint32_t w = 1 + below(below(20) ? 64 : 1024), h = 4 * (1 + below(below(20) ? 16 : 300));
	const uint32_t type = below(6) ? 0 : 1 + below(4), colors = below(4) ? 256 : 1 + below(20);
	if (!below(200)) w = 1024, h = 1200 + 4 * below(2);			// the largest, and one too large
	if (!below(100)) w = 0;
	for (uint32_t k = 0; k < w * h || k < 4096; k++) B(PIXELS)[k] = (uint8_t)below(colors);
	for (int k = 0; k < 768; k++) B(PALETTE)[k] = (uint8_t)rnd();
	uint8_t *gamma = G2H(*(uint32_t *)G2H(gamma_slot));
	for (int k = 0; k < 256; k++) gamma[k] = (uint8_t)rnd();
	F(*U(dither_slot))[VALUE / 4] = below(3) ? 1 : 0;
	memset(G2H(PASSED), 0x55, 24), memset(G2H(colors_at), 0x55, 4096);
	a[0] = PIXELS, a[1] = w, a[2] = h, a[3] = below(2), a[4] = type, a[5] = below(40) ? PALETTE : 0, a[6] = rnd();
	if (a[5] && !below(40)) a[5] = PIXELS + below(3000);			// a palette among the pixels
}
static uint64_t left(const uint32_t *a)
{
	const uint32_t n = a[1] * a[2];
	return hash(hash(hash(hash(1, G2H(PIXELS), n > 4096 ? n : 4096), G2H(PALETTE), 768), G2H(PASSED), 24), G2H(colors_at), n > MOST ? 4096 : 4 * n);
}

int main(int argc, char **argv)
{
	if (argc < 2) return 2;
	const unsigned n = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 0) : 5000;
	start_guest();
	map(PIXELS, ROOM);
	memcpy(G2H(IMPORTS), i_sin, (size_t)(i_end - i_sin));
	*U(IMPORTS + 0x8000) = 0x1234abcd;
	load(&hw, argv[1], "hw.dylib");
	assert(patch_goldsrc_loading.apply(&hw) == 1);
	*B(sym(&hw, "_Con_Printf")) = 0xc3;
	uint8_t pass[] = { 0x56, 0x57, 0x8d, 0x74, 0x24, 0x0c, 0xbf, 0, 0, 0, 0, 0xb9, 6, 0, 0, 0, 0xf3, 0xa5, 0x5f, 0x5e, 0xc3 };	// keeps its six arguments
	memcpy(pass + 7, &(uint32_t){ PASSED }, 4);
	memcpy(G2H(upload32), pass, sizeof pass);

	unsigned bad = 0, bad_sums = 0, native = 0, passed = 0;
	uint64_t took[2] = { 0 }, sums[2] = { 0 };
	struct hres r;
	for (unsigned i = 0; i < n; i++) {
		uint32_t a[7];
		make_texture(i, a);
		uint64_t from = now();
		run(upload16, 7, a, NULL);
		took[0] += now() - from;
		const uint64_t want = left(a);
		make_texture(i, a);
		const unsigned before = left_to_it;
		from = now();
		upload(a, &r);
		took[1] += now() - from;
		bad += left(a) != want, native += left_to_it == before, passed += *U(PASSED) == colors_at;
	}
	const g32 crc = sym(&hw, "_CRC32_ProcessBuffer");
	for (unsigned i = 0; i < n; i++) {
		rng = SEED(i);
		uint32_t bytes = below(3) ? below(100) : below(60000), a[3] = { PASSED, PIXELS + below(16), bytes }, start = below(3) ? rnd() : 0xffffffff;
		*U(PASSED) = start;
		uint64_t from = now();
		run(crc, 3, a, NULL);
		sums[0] += now() - from;
		const uint32_t want = *U(PASSED);
		*U(PASSED) = start;
		from = now();
		process(a, &r);
		sums[1] += now() - from;
		bad_sums += *U(PASSED) != want;
	}
	strcpy(G2H(PIXELS), "czero"), strcpy(G2H(PIXELS + 64), "a name longer than the ones that are kept");
	uint32_t zero[1] = { PIXELS }, name[1] = { PIXELS + 64 };
	uint32_t answers[4];
	for (int i = 0; i < 4; i++) owns(i < 2 ? zero : name, &r), answers[i] = (uint32_t)r.rax;
	const int wrong_answers = answers[0] != 1 || answers[1] != 1 || answers[2] != 2 || answers[3] != 3;

	printf("%u of %u textures differ (%u colored here, %u left to the engine, %u passed on); %.0f us each, then %.0f\n", bad, n, native, left_to_it, passed, (double)took[0] / n / 1000, (double)took[1] / n / 1000);
	printf("%u of %u checksums differ; %.1f us each, then %.1f\nanswers of Steam are %s\n", bad_sums, n, (double)sums[0] / n / 1000, (double)sums[1] / n / 1000, wrong_answers ? "WRONG" : "kept");
	return bad || bad_sums || wrong_answers || !native || !left_to_it || passed < n / 2;
}
