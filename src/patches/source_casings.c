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
#include <sys/mman.h>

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

// how each one was when it was last put into the tree
struct pose { uint32_t handle, model, origin[3], angles[3], sequence, cycle, group; };
struct shown { g32 one; uint32_t bones_of; struct pose pose; };
struct casing_ctx { g32 orig_show, leaf_system, bone_frame; struct shown seen[4096]; };

#ifdef CHECK_PATCHES
static g32 frame, show, leaf_system, bone_frame, box_of, bones_at;
static struct shown seen[4096];		// by handle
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
	static uint32_t all, resting, moved;

	const uint32_t flags = U32(one + FLAGS);
	RET(gcall(frame, 3, one, A(1), A(2)));
	all++, resting += still;
	if (still && (U32(one + FLAGS) != flags || !is_still(one))) moved++;
	if (all % 20000 == 0) fprintf(stderr, "[check] casings: %u, at rest %u, of these moved or changed %u\n", all, resting, moved);
}
static struct hfn h_frame = R("C_LocalTempEntity::Frame (valve32 patch)", t_frame);

static void box(g32 one, float *b)
{
	const g32 m = gmalloc(24);
	gcall(box_of, 3, one + 4, m, m + 12);
	memcpy(b, G2H(m), 24);
	gfree(m);
}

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
	now.handle = U32(one + HANDLE) & 0xffff;
	seen[now.handle % 4096] = (struct shown){ one, this_frame, now };
}
static struct hfn h_show = R("CTempEnts::AddVisibleTempEntity (valve32 patch)", t_show);
#else
// Copy the first 5-byte prologue into a guest continuation stub, redirect the function
// to a 16-byte-aligned guest wrapper that calls fastlibc's 32-bit helper directly.
static g32 clone_prologue(g32 at, g32 slot)
{
	static const uint8_t start[5] = { 0x55, 0x89, 0xe5, 0x53, 0x57 }, other[5] = { 0x55, 0x89, 0xe5, 0x57, 0x56 };
	if (!at || (memcmp(G2H(at), start, 5) && memcmp(G2H(at), other, 5))) return 0;
	uint8_t *p = G2H(slot);
	const int32_t rel = (int32_t)(at - slot - 5);
	memcpy(p, G2H(at), 5);
	p[5] = 0xe9;
	memcpy(p + 6, &rel, 4);
	return slot;
}
static void emit_jump(g32 at, g32 to)
{
	uint8_t *p = G2H(at);
	const int32_t rel = (int32_t)(to - (at + 5));
	p[0] = 0xe9;
	memcpy(p + 1, &rel, 4);
}
#endif

static int apply(struct image *img)
{
	const g32 ls = macho_local_sym(img, "__ZN17CClientLeafSystem18s_ClientLeafSystemE");
	const g32 bf = macho_local_sym(img, "__ZL19g_iModelBoneCounter");
	if (!ls || !bf) return 0;
#ifdef CHECK_PATCHES
	leaf_system = ls, bone_frame = bf;
	bones_at = 0x800;
	if (!(box_of = macho_local_sym(img, "__Z33CalcRenderableWorldSpaceAABB_FastP17IClientRenderableR6VectorS2_"))) return 0;
	frame = patch_take_over(img, "__ZN17C_LocalTempEntity5FrameEfi", &h_frame);
	show = patch_take_over(img, "__ZN9CTempEnts20AddVisibleTempEntityEP17C_LocalTempEntity", &h_show);
	return !!frame + !!show;
#else
	const g32 at_frame = macho_local_sym(img, "__ZN17C_LocalTempEntity5FrameEfi");
	const g32 at_show = macho_local_sym(img, "__ZN9CTempEnts20AddVisibleTempEntityEP17C_LocalTempEntity");
	const g32 fn_frame = fastlibc_code_for("_casing_frame", NULL);
	const g32 fn_show = fastlibc_code_for("_casing_show", NULL);
	if (!at_frame || !at_show || !fn_frame || !fn_show) return 0;

	const g32 code = low_pages(4096, PROT_READ | PROT_WRITE | PROT_EXEC);
	const g32 orig_frame = clone_prologue(at_frame, code);
	const g32 orig_show = clone_prologue(at_show, code + 16);
	if (!orig_frame || !orig_show) return 0;

	const g32 ctx_addr = low_pages((sizeof(struct casing_ctx) + 4095) & ~4095u, PROT_READ | PROT_WRITE);
	struct casing_ctx *ctx = G2H(ctx_addr);
	ctx->orig_show = orig_show;
	ctx->leaf_system = ls;
	ctx->bone_frame = bf;

	// frame wrapper: sub $28, %esp; store orig_frame, arg0..arg2 at 0..12(%esp); call fn_frame; add $28, %esp; ret
	const g32 wrap_frame = code + 64;
	uint8_t *p = G2H(wrap_frame);
	uint8_t wf[] = {
		0x83, 0xec, 0x1c,				// sub $28, %esp (16-byte aligned before call)
		0xc7, 0x04, 0x24, 0, 0, 0, 0,			// movl $orig_frame, (%esp)
		0x8b, 0x44, 0x24, 0x20, 0x89, 0x44, 0x24, 0x04,	// mov 0x20(%esp), %eax; mov %eax, 4(%esp)
		0x8b, 0x44, 0x24, 0x24, 0x89, 0x44, 0x24, 0x08,	// mov 0x24(%esp), %eax; mov %eax, 8(%esp)
		0x8b, 0x44, 0x24, 0x28, 0x89, 0x44, 0x24, 0x0c,	// mov 0x28(%esp), %eax; mov %eax, 12(%esp)
		0xe8, 0, 0, 0, 0,				// call fn_frame
		0x83, 0xc4, 0x1c, 0xc3,				// add $28, %esp; ret
	};
	const int32_t rf = (int32_t)(fn_frame - (wrap_frame + 39));
	memcpy(wf + 6, &orig_frame, 4);
	memcpy(wf + 35, &rf, 4);
	memcpy(p, wf, sizeof wf);

	// show wrapper: sub $28, %esp; store ctx_addr, this, one at 0..8(%esp); call fn_show; add $28, %esp; ret
	const g32 wrap_show = code + 128;
	p = G2H(wrap_show);
	uint8_t ws[] = {
		0x83, 0xec, 0x1c,				// sub $28, %esp
		0xc7, 0x04, 0x24, 0, 0, 0, 0,			// movl $ctx_addr, (%esp)
		0x8b, 0x44, 0x24, 0x20, 0x89, 0x44, 0x24, 0x04,	// mov 0x20(%esp), %eax; mov %eax, 4(%esp)
		0x8b, 0x44, 0x24, 0x24, 0x89, 0x44, 0x24, 0x08,	// mov 0x24(%esp), %eax; mov %eax, 8(%esp)
		0xe8, 0, 0, 0, 0,				// call fn_show
		0x83, 0xc4, 0x1c, 0xc3,				// add $28, %esp; ret
	};
	const int32_t rs = (int32_t)(fn_show - (wrap_show + 31));
	memcpy(ws + 6, &ctx_addr, 4);
	memcpy(ws + 27, &rs, 4);
	memcpy(p, ws, sizeof ws);

	emit_jump(at_frame, wrap_frame);
	emit_jump(at_show, wrap_show);
	return 1;
#endif
}

const struct guest_patch patch_css2017_casings = { .library = "client.dylib", .sha256 = "5576b87a955d57294e4a76f0cb7c395af61a01e20f736d72bf596d3b38b436ff",
	.game = "Counter-Strike: Source (2017 build)", .what = "casings on the floor cost little", .apply = apply };
