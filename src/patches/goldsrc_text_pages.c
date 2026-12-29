// The engine keeps the letters it has drawn in textures of 256 x 256, each for letters of
// up to 16, 32, 64, 128 or 256 pixels in height. It only looks for room in the newest one,
// so text in two sizes, a name in the list of kills and a line of chat, made one texture
// after the other, 1 to 2 ms each in the middle of a fight. This looks for room in all of
// them, and lets the engine make a new one from those that were prepared with the level
// (src/engine/gl_upload.c). The letters stay the same.
#include "../engine/patches.h"

struct page { int16_t texture, height, wide, tall, x, y; };	// of CFontTextureCache; x, y: where the next letter goes
enum { PAGES = 0x18, COUNT = 0x24 };
static g32 allocate;

// bool AllocatePageForChar(this, width, height, &page, &x, &y, &wide, &tall)
static void find_room(uint32_t *a, struct hres *r)
{
	struct page *pages = G2H(*(uint32_t *)G2H(a[0] + PAGES));
	const int count = *(int *)G2H(a[0] + COUNT), width = (int)a[1];
	int height = 16;
	while (height < (int)a[2] && height <= 256) height *= 2;
	for (int i = count - 1; i >= 0 && height <= 256; i--) {
		struct page *p = &pages[i];
		if (p->height != height || (p->y + height >= p->tall && p->x + width >= p->wide)) continue;
		if (p->x + width >= p->tall) p->x = 0, p->y = (int16_t)(p->y + height);	// the engine compares with the height too
		*(int *)G2H(a[3]) = i, *(int *)G2H(a[4]) = p->x, *(int *)G2H(a[5]) = p->y;
		*(int *)G2H(a[6]) = p->wide, *(int *)G2H(a[7]) = p->tall;
		p->x = (int16_t)(p->x + width);
		r->rax = 1;
		return;
	}
	gl_upload_page(1);
	r->rax = gcall(allocate, 8, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]) & 0xff;
	gl_upload_page(0);
}

static int install(struct image *img)
{
	static struct hfn native = R("valve32_goldsrc_text_room", find_room);
	allocate = patch_take_over(img, "__ZN17CFontTextureCache19AllocatePageForCharEiiRiS0_S0_S0_S0_", &native);
	return allocate != 0;
}

const struct guest_patch patch_goldsrc_text_pages = {
	.library = "hw.dylib",
	.sha256 = "df2a9e439cd6bbd0110741336e96b97824c777e092e6c4cb8e6fce75c41fbd6a", .tested_games = ALL_GOLDSRC,
	.game = "GoldSrc",
	.what = "finds room for new letters without making a texture",
	.apply = install,
};
