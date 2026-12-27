// Counter-Strike: Source (2017 build): bullet casings on the floor.
//
// A casing that came to rest keeps the flag that it bounces off everything. So until it
// disappears the game asks in every frame what it hits on its way from where it lies to
// the same place, about 1 ms per frame in a big fight. Nothing can come of it: its speed is zero, it
// stays there, and the sound of a hit would have volume zero. Here it is not asked.
#include "../src/patches.h"

#define U32(a) (*(uint32_t *)G2H(a))
// C_LocalTempEntity
enum { FLAGS = 0x870, IMPACT = 0x8d4, SPEED = 0x8f0, PUSH = 0x908 };
enum { COLLIDES = 0x1000 };
// what moves it, ends it at a hit or asks for something else at a hit: sine, gravity, spiral,
// dies when it hits, attached to a player, a collision group and the like
enum { OTHERS = 0x1 | 0x2 | 0x8 | 0x10 | 0x20 | 0x400 | 0x4000 | 0x8000 | 0x40000 | 0x1000000 | 0x8000000 | 0x10000000 | 0x20000000 };

static g32 frame;
static int is_still(g32 one)
{
	const uint32_t flags = U32(one + FLAGS);
	if (!(flags & COLLIDES) || (flags & OTHERS) || U32(one + IMPACT)) return 0;
	for (int i = 0; i < 12; i += 4)
		if ((U32(one + SPEED + i) | U32(one + PUSH + i)) << 1) return 0;		// 0 or -0
	return 1;
}
static void t_frame(uint32_t *args, struct hres *r)
{
	const g32 one = A(0);
	const int still = is_still(one);
#ifdef CHECK_PATCHES
	static uint32_t all, resting, moved;

	const uint32_t flags = U32(one + FLAGS);
	RET(gcall(frame, 3, one, A(1), A(2)));
	all++, resting += still;
	if (still && (U32(one + FLAGS) != flags || !is_still(one))) moved++;
	if (all % 20000 == 0) fprintf(stderr, "[check] casings: %u, at rest %u, of these moved or changed %u\n", all, resting, moved);
	return;
#endif
	if (still) U32(one + FLAGS) &= ~(uint32_t)COLLIDES;
	RET(gcall(frame, 3, one, A(1), A(2)));
	if (still) U32(one + FLAGS) |= COLLIDES;
}
static struct hfn h_frame = R("C_LocalTempEntity::Frame (mac32 patch)", t_frame);

static int apply(struct image *img) { return !!(frame = patch_take_over(img, "__ZN17C_LocalTempEntity5FrameEfi", &h_frame)); }

const struct guest_patch patch_css2017_casings = { .library = "client.dylib", .sha256 = "5576b87a955d57294e4a76f0cb7c395af61a01e20f736d72bf596d3b38b436ff",
	.game = "Counter-Strike: Source (2017 build)", .what = "casings on the floor cost nothing", .apply = apply };
