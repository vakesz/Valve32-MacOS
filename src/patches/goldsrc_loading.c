// Three things that took over half of the wait when joining a server with models of its own.
//
// - GL_Upload16 turns the numbers of a texture into colors: for every pixel it looked up the
//   color and rounded it anew, in the palette itself. Here each color is made once.
// - CRC32_ProcessBuffer is the usual CRC-32, eight bytes a round. The one of macOS is faster.
// - IsGameSubscribed asks Steam for every model whether the player owns Condition Zero,
//   1 ms each time. The answer is kept for ten seconds.
// tests/test-goldsrc-loading.c compares the first two with the engine's.
#include "../engine/patches.h"
#include <string.h>
#include <time.h>
#include <zlib.h>

// Colors an opaque texture. Leaves the palette as the engine does: all of it corrected
// for gamma, and with dither the colors that occur rounded.
static void color_pixels(uint32_t *out, const uint8_t *pixels, uint32_t n, uint8_t *palette, const uint8_t *gamma, int dither)
{
	uint32_t colors[256];
	uint8_t rounded[768], occurs[256] = { 0 };
	for (int i = 0; i < 768; i++) {
		palette[i] = gamma[palette[i]];
		rounded[i] = dither ? palette[i] | palette[i] >> 6 : palette[i];
	}
	for (int i = 0; i < 256; i++)
		colors[i] = rounded[3 * i] | (uint32_t)rounded[3 * i + 1] << 8 | (uint32_t)rounded[3 * i + 2] << 16 | 0xff000000;
	for (uint32_t i = 0; i < n; i++) out[i] = colors[pixels[i]], occurs[pixels[i]] = 1;
	for (int i = 0; i < 256; i++) if (occurs[i]) memcpy(palette + 3 * i, rounded + 3 * i, 3);
}

// The engine keeps the value without the inversion that zlib does at both ends
static uint32_t checksum(uint32_t value, const uint8_t *data, uint32_t n) { return ~(uint32_t)crc32(~value, data, n); }

enum {
	UPLOAD_PIC = 0x0e, GAMMA = 0xdba3e, DITHER = 0xdb4d6, COLORS = 0x4fbc12, VALUE = 0x0c, MOST = 0x12c000,	// in GL_Upload16
	CRC_PIC = 0x0c, CRC_TABLE = 0x15f7ac,
};
static g32 upload16, upload32, gamma_slot, dither_slot, colors_at, subscribed;

static int apart(g32 a, uint32_t a_size, g32 b, uint32_t b_size) { return a + a_size <= b || b + b_size <= a; }

// void GL_Upload16(pixels, width, height, mipmap, type, palette, filter)
static void upload(uint32_t *a, struct hres *r)
{
	const uint32_t n = a[1] * a[2];
	const g32 gamma = *(uint32_t *)G2H(gamma_slot), dither = *(uint32_t *)G2H(dither_slot);
	r->rax = 0;
	// other types than 0, opaque, and all that the engine complains about, are left to it
	if (a[4] || !a[5] || !n || n > MOST || n & 3 || !apart(a[0], n, a[5], 768) || !apart(gamma, 256, a[5], 768)) {
		gcall(upload16, 7, a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
		return;
	}
	float value;
	memcpy(&value, G2H(dither + VALUE), 4);
	color_pixels(G2H(colors_at), G2H(a[0]), n, G2H(a[5]), G2H(gamma), value != 0);
	gcall(upload32, 6, colors_at, a[1], a[2], a[3], 0, a[6]);
}

// void CRC32_ProcessBuffer(uint32_t *value, data, bytes)
static void process(uint32_t *a, struct hres *r)
{
	uint32_t *value = G2H(a[0]);
	r->rax = 0;
	if (a[2]) *value = checksum(*value, G2H(a[1]), a[2]);
}

// int IsGameSubscribed(name), on the main thread
static void owns(uint32_t *a, struct hres *r)
{
	enum { KEPT = 4, SECONDS = 10 };
	static struct { char name[32]; uint32_t answer; uint64_t until; } kept[KEPT];
	static unsigned next;
	const char *name = G2H(a[0]);
	const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	const int keep = pthread_main_np() && strlen(name) < sizeof kept->name;
	for (int i = 0; keep && i < KEPT; i++)
		if (now < kept[i].until && !strcmp(kept[i].name, name)) { r->rax = kept[i].answer; return; }
	r->rax = (uint32_t)gcall(subscribed, 1, a[0]);
	if (!keep) return;
	const unsigned i = next++ % KEPT;
	strcpy(kept[i].name, name), kept[i].answer = (uint32_t)r->rax, kept[i].until = now + SECONDS * 1000000000ull;
}

static int install(struct image *img)
{
	static struct hfn native_upload = R("valve32_goldsrc_upload16", upload), native_crc = R("valve32_goldsrc_crc32", process), native_owns = R("valve32_goldsrc_owns", owns);
	const g32 at = macho_local_sym(img, "_GL_Upload16"), crc = macho_local_sym(img, "_CRC32_ProcessBuffer");
	upload32 = macho_local_sym(img, "_GL_Upload32");
	if (!at || !crc || !upload32 || !macho_local_sym(img, "_IsGameSubscribed")) return 0;
	const z_crc_t *table = get_crc_table();
	for (int i = 0; i < 256; i++) if (((const uint32_t *)G2H(crc + CRC_PIC + CRC_TABLE))[i] != table[i]) return 0;
	gamma_slot = at + UPLOAD_PIC + GAMMA, dither_slot = at + UPLOAD_PIC + DITHER, colors_at = at + UPLOAD_PIC + COLORS;
	upload16 = patch_take_over(img, "_GL_Upload16", &native_upload);
	subscribed = patch_take_over(img, "_IsGameSubscribed", &native_owns);
	return upload16 && subscribed && patch_jump(img, "_CRC32_ProcessBuffer", &native_crc);
}

const struct guest_patch patch_goldsrc_loading = {
	.library = "hw.dylib",
	.sha256 = "df2a9e439cd6bbd0110741336e96b97824c777e092e6c4cb8e6fce75c41fbd6a", .tested_games = ALL_GOLDSRC,
	.game = "GoldSrc",
	.what = "colors textures, checks files and asks who owns what faster while loading",
	.apply = install,
};
