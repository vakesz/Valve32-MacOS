// Counter-Strike: Source (2017 build): bullet casings on the floor.
//
// A casing that came to rest keeps the flag that it bounces off everything. So until it
// disappears the game asks in every frame what it hits on its way from where it lies to
// the same place, about 1 ms per frame in a big fight. Nothing can come of it: its speed is zero, it
// stays there, and the sound of a hit would have volume zero. Here it is not asked.
//
// The game also reports every casing as changed in every frame. So it is taken out of the
// map's tree and put back, with all shadows near it, and its bones are worked out again.
// One that is where it was, turned as it was, keeps its place in the tree and its bones.
#include "../engine/patches.h"
#include <string.h>

#define U32(a) (*(uint32_t *)G2H(a))
// C_LocalTempEntity
enum { FLAGS = 0x870, IMPACT = 0x8d4, SPEED = 0x8f0, PUSH = 0x908 };
enum { COLLIDES = 0x1000 };
// what moves it, ends it at a hit or asks for something else at a hit: sine, gravity, spiral,
// dies when it hits, attached to a player, a collision group and the like
enum { OTHERS = 0x1 | 0x2 | 0x8 | 0x10 | 0x20 | 0x400 | 0x4000 | 0x8000 | 0x40000 | 0x1000000 | 0x8000000 | 0x10000000 | 0x20000000 };

// C_BaseEntity, C_BaseAnimating and CClientLeafSystem
enum { HANDLE = 0x72, MODEL = 0x50, ORIGIN = 0x280, ANGLES = 0x2bc, BONES_OF = 0x554, SEQUENCE = 0x7b0, CYCLE = 0x7b8, GROUP = 0x8d0 };
enum { RENDERABLES = 0x20, RENDERABLE = 0x28, STATE = 0x1c, CHANGED = 0x10, NONE = 0xffff };

static g32 frame, show, leaf_system, bone_frame;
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
static struct hfn h_frame = R("C_LocalTempEntity::Frame (valve32 patch)", t_frame);


// how each one was when it was last put into the tree
struct pose { uint32_t handle, model, origin[3], angles[3], sequence, cycle, group; };
static struct shown { g32 one; uint32_t bones_of; struct pose pose; } seen[4096];		// by handle

#ifdef CHECK_PATCHES
static g32 box_of, bones_at;
static void box(g32 one, float *b)
{
	const g32 m = gmalloc(24);
	gcall(box_of, 3, one + 4, m, m + 12);
	memcpy(b, G2H(m), 24);
	gfree(m);
}
#endif

// CTempEnts::AddVisibleTempEntity(this, one)
static void t_show(uint32_t *args, struct hres *r)
{
	const g32 one = A(1);
	struct pose now = { .handle = U32(one + HANDLE) & 0xffff, .model = U32(one + MODEL), .sequence = U32(one + SEQUENCE), .cycle = U32(one + CYCLE), .group = U32(one + GROUP) };
	memcpy(now.origin, G2H(one + ORIGIN), 12);
	memcpy(now.angles, G2H(one + ANGLES), 12);
	const uint32_t this_frame = U32(bone_frame);
	struct shown *was = &seen[now.handle % 4096];
	const int same = was->one == one && now.handle != NONE && !memcmp(&was->pose, &now, sizeof now);
	uint8_t *state = NULL;

	if (same) {
		const g32 it = U32(leaf_system + RENDERABLES) + now.handle * RENDERABLE;
		if (U32(it) == one + 4 && !(*(uint8_t *)G2H(it + STATE) & CHANGED)) state = G2H(it + STATE);
	}
	const int posed = same && U32(one + BONES_OF) == was->bones_of;
#ifdef CHECK_PATCHES
	static struct { float box[6]; uint8_t bones[48]; int has; } old[4096];
	static uint32_t all, kept, poses, moved, bent;
	const int i = (int)(was - seen);
	float b[6];
	box(one, b);
	all++, kept += !!state;
	if (state && memcmp(b, old[i].box, 24)) moved++;
	memcpy(old[i].box, b, 24);
	// the bones made in the last frame against those of the frame before
	const uint8_t *bones = G2H(U32(one + bones_at));
	if (posed && old[i].has) poses++, bent += !!memcmp(bones, old[i].bones, 48);
	if ((old[i].has = posed)) memcpy(old[i].bones, bones, 48);
	if (all % 20000 == 0) fprintf(stderr, "[check] casings shown: %u, left in the tree %u (box differs %u), posed %u (bones differ %u)\n", all, kept, moved, poses, bent);
	RET(gcall(show, 2, A(0), one));
#else
	if (state) *state |= CHANGED;			// so that it is not listed as changed
	RET(gcall(show, 2, A(0), one));
	if (state) *state &= (uint8_t)~CHANGED;
	if (posed) U32(one + BONES_OF) = this_frame;
#endif
	now.handle = U32(one + HANDLE) & 0xffff;
	seen[now.handle % 4096] = (struct shown){ one, this_frame, now };
}
static struct hfn h_show = R("CTempEnts::AddVisibleTempEntity (valve32 patch)", t_show);

static int apply(struct image *img)
{
	leaf_system = macho_local_sym(img, "__ZN17CClientLeafSystem18s_ClientLeafSystemE");
	bone_frame = macho_local_sym(img, "__ZL19g_iModelBoneCounter");
	if (!leaf_system || !bone_frame) return 0;
#ifdef CHECK_PATCHES
	bones_at = 0x800;
	if (!(box_of = macho_local_sym(img, "__Z33CalcRenderableWorldSpaceAABB_FastP17IClientRenderableR6VectorS2_"))) return 0;
#endif
	frame = patch_take_over(img, "__ZN17C_LocalTempEntity5FrameEfi", &h_frame);
	show = patch_take_over(img, "__ZN9CTempEnts20AddVisibleTempEntityEP17C_LocalTempEntity", &h_show);
	return !!frame + !!show;
}

const struct guest_patch patch_css2017_casings = { .library = "client.dylib", .sha256 = "5576b87a955d57294e4a76f0cb7c395af61a01e20f736d72bf596d3b38b436ff",
	.game = "Counter-Strike: Source (2017 build)", .what = "casings on the floor cost little", .apply = apply };
