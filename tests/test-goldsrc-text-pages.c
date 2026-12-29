// src/patches/goldsrc_text_pages.c against the engine's own AllocatePageForChar: letters of
// one size must go where the engine puts them while one page is enough. Letters of several sizes must lie inside a
// page for their size and never on another, on fewer pages than the engine makes.
//
//   valve32-test-goldsrc-text-pages <Half-Life folder> [rounds]
#define main render_main
#include "test-x87-render.c"
#undef main
#include <stdarg.h>
#include "../src/patches/goldsrc_text_pages.c"

int patch_jump(struct image *img, const char *name, struct hfn *h) { (void)h; return macho_local_sym(img, name) != 0; }
g32 patch_take_over(struct image *img, const char *name, struct hfn *h) { (void)h; return macho_local_sym(img, name); }	// called directly here
static int making;
void gl_upload_page(int begins) { making = begins; }
uint64_t gcall(g32 fn, int count, ...)
{
	uint32_t v[8];
	va_list l;
	va_start(l, count);
	for (int i = 0; i < count; i++) v[i] = va_arg(l, uint32_t);
	va_end(l);
	assert(making && count == 8);
	return run(fn, count, v, NULL);
}

enum { CACHE = ARENA, SURFACE = ARENA + 0x100, TABLE = ARENA + 0x200, OUTPUT = ARENA + 0x400, LIST = ARENA + 0x1000, ROOM = 1000, LETTERS = 600 };
static uint8_t taken[ROOM][256][256];

static void empty(void)
{
	memset(G2H(CACHE), 0, 0x40);
	*U(CACHE + PAGES) = LIST, *U(CACHE + 0x1c) = ROOM;	// room for the list is there already
}

int main(int argc, char **argv)
{
	if (argc < 2) return 2;
	const unsigned rounds = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 0) : 200;
	start_guest();
	memcpy(G2H(IMPORTS), i_sin, (size_t)(i_end - i_sin));
	*U(IMPORTS + 0x8000) = 0x1234abcd;
	load(&hw, argv[1], "hw.dylib");
	assert(patch_goldsrc_text_pages.apply(&hw) == 1);
	// the surface gives out a number and the texture is not made
	const g32 code = low_pages(4096, 0);
	static const uint8_t number[] = { 0xb8, 7, 0, 0, 0, 0xc3 };
	memcpy(G2H(code), number, sizeof number);
	*U(SURFACE) = TABLE, *U(TABLE + 0x80) = code;
	*U(*U(allocate + 0x11 + 0x7648f)) = SURFACE;
	*B(sym(&hw, "__ZN13BaseUISurface34DrawSetTextureRGBAWithAlphaChannelEiPKhiiib")) = 0xc3;
	*B(HW + 0x169080) = 0xc3;		// the empty page is not cleared either: the stub of bzero

	unsigned different = 0, bad = 0, same = 0, pages[2] = { 0 }, refused = 0;
	struct hres r;
	for (unsigned i = 0; i < rounds; i++) {
		const int mixed = i & 1;
		static int32_t want[LETTERS][6];
		for (int ours = 0; ours < 2; ours++) {
			rng = (i + 1) * 0x9e3779b97f4a7c15u;
			const int only = 1 + (int)below(130), sizes = 2 + (int)below(5);
			int tall[8];
			for (int k = 0; k < 8; k++) tall[k] = 1 + (int)below(below(4) ? 40 : 270);
			empty();
			memset(taken, 0, sizeof taken);
			for (int k = 0; k < LETTERS; k++) {
				const int h = mixed ? tall[below((uint32_t)sizes)] : only, w = 1 + (int)below(below(20) && h < 250 ? (uint32_t)h : 250);
				uint32_t a[8] = { CACHE, (uint32_t)w, (uint32_t)h };
				for (int o = 0; o < 5; o++) a[3 + o] = OUTPUT + 4 * (g32)o, I(OUTPUT)[o] = -1;
				if (ours) find_room(a, &r);
				else r.rax = run(allocate, 8, a, NULL) & 0xff;
				assert(!making);
				const int32_t got[6] = { (int32_t)r.rax, I(OUTPUT)[0], I(OUTPUT)[1], I(OUTPUT)[2], I(OUTPUT)[3], I(OUTPUT)[4] };
				if (!ours) memcpy(want[k], got, sizeof got);
				else if (got[0] != want[k][0]) different++;
				else if (!mixed && got[0] && !want[k][1]) different += memcmp(got, want[k], sizeof got) != 0, same++;
				if (!got[0]) { refused += ours; continue; }
				if (!ours) continue;
				const struct page *p = (struct page *)G2H(LIST) + got[1];
				if (got[1] < 0 || got[1] >= I(CACHE + COUNT)[0] || p->height < h || (p->height > 16 && p->height / 2 >= h)) { bad++; continue; }
				for (int y = got[3]; y < got[3] + h; y++)
					for (int x = got[2]; x < got[2] + w; x++) {
						if (y >= 256 || (x >= 256 && w < 256) || (x < 256 && taken[got[1]][y][x])) { bad++; goto next; }
						if (x < 256) taken[got[1]][y][x] = 1;
					}
next:;
			}
			if (mixed) pages[ours] += *U(CACHE + COUNT);
		}
	}
	printf("%u of %u letters of one size lie elsewhere, %u of several sizes lie wrong; %u pages where the engine made %u; %u too tall for any\n", different, same, bad, pages[1], pages[0], refused);
	return different || bad || pages[1] >= pages[0] || !refused || !same;
}
