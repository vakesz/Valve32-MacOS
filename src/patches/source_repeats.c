// Counter-Strike: Source (2017 build): work done again in every frame for the same answer.
//
// For every other player the game asks in every frame what they stand on: a trace of their
// whole box through the map. Only the sound of a step needs it, a few times per second, and
// the function for that looks first whether one is due. Here it looks before the trace.
//
// For every shadow the game asks how large each model near it is and where, although neither
// changes while it goes through the shadows. Here the first answer of such a pass is kept.
//
// The sums are in src/guest/fastlibc.c.
#include "../engine/patches.h"
#include <string.h>
#include <sys/mman.h>

#define U32(a) (*(uint32_t *)G2H(a))
#define F32(a) (*(float *)G2H(a))

struct step_ctx { g32 orig_ground, step_sound, globals, min_speed, per_second; };
struct sphere { uint32_t one, pass; float at[3], radius; };
struct sphere_ctx { g32 orig; uint32_t active, pass; struct sphere seen[1024]; };

// C_BasePlayer::Simulate: the call of GetGroundSurface(this), with the player in %edi and
// its speed at -0x18(%ebp)
enum { GROUND_CALL = 0x34 };

static void relative(g32 at, uint8_t op, g32 to)
{
	const int32_t rel = (int32_t)(to - (at + 5));
	*(uint8_t *)G2H(at) = op;
	memcpy(G2H(at + 1), &rel, 4);
}

#ifdef CHECK_PATCHES
static struct step_ctx step;
static struct sphere_ctx spheres;
static g32 shadow_pass, leaf_pass;

// A step that is not due gets an address that may not be read: using it is a crash.
static void t_ground(uint32_t *args, struct hres *r)
{
	const g32 one = A(0), speed = A(1);
	static uint32_t all, skipped;
	int skip = 0;
	if (U32(U32(one) + 0x54c) == step.step_sound) {
		const float x = F32(speed), y = F32(speed + 4), left = F32(one + 0x1044);
		skip = !(y * y + x * x >= F32(step.min_speed)) ||
		       (left > 0 && left + F32(U32(U32(step.globals)) + 0x10) * F32(step.per_second) > 0);
	}
	skipped += skip;
	if (++all % 20000 == 0) fprintf(stderr, "[check] ground below players: %u, not asked %u\n", all, skipped);
	RET(skip ? 8 : gcall(step.orig_ground, 1, one));
}
static struct hfn h_ground = R("C_BasePlayer::GetGroundSurface (valve32 patch)", t_ground);

static void t_sphere(uint32_t *args, struct hres *r)
{
	const g32 one = A(1);
	static uint32_t all, kept, differ, elsewhere;
	(void)r;
	gcall(spheres.orig, 4, A(0), one, A(2), A(3));
	if (!pthread_main_np()) elsewhere++;
	struct sphere *s = &spheres.seen[(one >> 4 ^ one >> 14) & 1023];
	if (spheres.active) {
		if (s->one == one && s->pass == spheres.pass) {
			kept++;
			differ += memcmp(s->at, G2H(A(2)), 12) || memcmp(&s->radius, G2H(A(3)), 4);
		}
		s->one = one, s->pass = spheres.pass, s->radius = F32(A(3));
		memcpy(s->at, G2H(A(2)), 12);
	}
	if (++all % 20000 == 0) fprintf(stderr, "[check] models near shadows: %u, known %u (differ %u), on other threads %u\n", all, kept, differ, elsewhere);
}
static struct hfn h_sphere = R("CClientShadowMgr::ComputeBoundingSphere (valve32 patch)", t_sphere);
static void pass(g32 orig, g32 self)
{
	spheres.pass++, spheres.active = 1;
	gcall(orig, 1, self);
	spheres.active = 0;
}
static void t_shadows(uint32_t *args, struct hres *r) { (void)r; pass(shadow_pass, A(0)); }
static void t_leaves(uint32_t *args, struct hres *r) { (void)r; pass(leaf_pass, A(0)); }
static struct hfn h_shadows = R("CClientShadowMgr::PreRender (valve32 patch)", t_shadows);
static struct hfn h_leaves = R("CClientLeafSystem::PreRender (valve32 patch)", t_leaves);
#else
// the first five bytes of a function, then a jump to the rest
static void clone_start(g32 slot, g32 at)
{
	memcpy(G2H(slot), G2H(at), 5);
	relative(slot + 5, 0xe9, at + 5);
}

// The function at `at` becomes fn(first, [second,] its own arguments)
static void wrap(g32 at, g32 code, g32 fn, g32 first, g32 second, int args)
{
	uint8_t *p = G2H(code);
	int to = 0;
	*p++ = 0x83, *p++ = 0xec, *p++ = 0x1c;				// sub $28, %esp: aligned for the call
	*p++ = 0xc7, *p++ = 0x04, *p++ = 0x24;				// movl $first, (%esp)
	memcpy(p, &first, 4), p += 4, to += 4;
	if (second) {
		*p++ = 0xc7, *p++ = 0x44, *p++ = 0x24, *p++ = (uint8_t)to;	// movl $second, 4(%esp)
		memcpy(p, &second, 4), p += 4, to += 4;
	}
	for (int i = 0; i < args; i++, to += 4) {
		*p++ = 0x8b, *p++ = 0x44, *p++ = 0x24, *p++ = (uint8_t)(0x20 + 4 * i);	// mov 32+4i(%esp), %eax
		*p++ = 0x89, *p++ = 0x44, *p++ = 0x24, *p++ = (uint8_t)to;		// mov %eax, to(%esp)
	}
	relative(code + (g32)(p - (uint8_t *)G2H(code)), 0xe8, fn), p += 5;	// call fn
	*p++ = 0x83, *p++ = 0xc4, *p++ = 0x1c, *p++ = 0xc3;		// add $28, %esp; ret
	relative(at, 0xe9, code);
}
#endif

static int apply(struct image *img)
{
	static const uint8_t start[5] = { 0x55, 0x89, 0xe5, 0x53, 0x57 };
	const g32 simulate = macho_local_sym(img, "__ZN12C_BasePlayer8SimulateEv");
	const g32 ground = macho_local_sym(img, "__ZN12C_BasePlayer16GetGroundSurfaceEv");
	const g32 cs_step = macho_local_sym(img, "__ZN10C_CSPlayer15UpdateStepSoundEP13surfacedata_tRK6VectorS4_");
	const g32 base_step = macho_local_sym(img, "__ZN12C_BasePlayer15UpdateStepSoundEP13surfacedata_tRK6VectorS4_");
	const g32 sphere = macho_local_sym(img, "__ZN16CClientShadowMgr21ComputeBoundingSphereEP17IClientRenderableR6VectorRf");
	const g32 shadows = macho_local_sym(img, "__ZN16CClientShadowMgr9PreRenderEv");
	const g32 leaves = macho_local_sym(img, "__ZN17CClientLeafSystem9PreRenderEv");
	if (!simulate || !ground || !cs_step || !base_step || !sphere || !shadows || !leaves) return 0;
	if (memcmp(G2H(sphere), start, 5) || memcmp(G2H(shadows), start, 5) || memcmp(G2H(leaves), start, 5)) return 0;
	const g32 call = simulate + GROUND_CALL;
	if (*(uint8_t *)G2H(call) != 0xe8 || call + 5 + U32(call + 1) != ground) return 0;
	// ucomiss limit(%eax), %xmm1 with the address of cs_step + 8 in %eax; then the pointers to
	// the globals and the constant, with that of base_step + 0xe in %esi
	static const uint8_t limit[] = { 0x0f, 0x2e, 0x88 }, globals[] = { 0x8b, 0x8e }, scale[] = { 0xf3, 0x0f, 0x59, 0x96 };
	if (memcmp(G2H(cs_step + 0x1c), limit, 3) || memcmp(G2H(base_step + 0x28), globals, 2) || memcmp(G2H(base_step + 0x35), scale, 4)) return 0;
	const struct step_ctx ctx = {
		.orig_ground = ground, .step_sound = cs_step,
		.min_speed = cs_step + 8 + U32(cs_step + 0x1c + 3),
		.globals = base_step + 0xe + U32(base_step + 0x28 + 2),
		.per_second = base_step + 0xe + U32(base_step + 0x35 + 4),
	};

	const g32 code = low_pages(4096, PROT_READ | PROT_WRITE | PROT_EXEC);
	g32 fn, first;
#ifdef CHECK_PATCHES
	step = ctx;
	fn = hfn_stub(&h_ground), first = 0;
#else
	fn = fastlibc_code_for("_step_ground", NULL);
	const g32 fn_sphere = fastlibc_code_for("_sphere", NULL), fn_pass = fastlibc_code_for("_sphere_pass", NULL);
	if (!fn || !fn_sphere || !fn_pass) return 0;
	const g32 data = low_pages((sizeof ctx + sizeof(struct sphere_ctx) + 4095) & ~4095u, PROT_READ | PROT_WRITE);
	const g32 kept = data + sizeof ctx;
	memcpy(G2H(data), &ctx, sizeof ctx);
	first = data;
#endif
	// the call of GetGroundSurface now comes here: fn([ctx,] player, speed)
	uint8_t s[] = {
		0x83, 0xec, 0x1c,			// sub $28, %esp
		0x8d, 0x45, 0xe8,			// lea -0x18(%ebp), %eax
		0xc7, 0x04, 0x24, 0, 0, 0, 0,		// movl $ctx, (%esp)
		0x89, 0x7c, 0x24, 0x04,			// mov %edi, 4(%esp)
		0x89, 0x44, 0x24, 0x08,			// mov %eax, 8(%esp)
		0xe8, 0, 0, 0, 0,			// call fn
		0x83, 0xc4, 0x1c, 0xc3,			// add $28, %esp; ret
	};
	if (first) memcpy(s + 9, &first, 4);
	else memcpy(s + 6, (uint8_t[]){ 0x89, 0x3c, 0x24, 0x89, 0x44, 0x24, 0x04, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 }, 15);
	memcpy(G2H(code), s, sizeof s);
	relative(code + 21, 0xe8, fn);
	relative(call, 0xe8, code);

#ifdef CHECK_PATCHES
	return (spheres.orig = patch_take_over(img, "__ZN16CClientShadowMgr21ComputeBoundingSphereEP17IClientRenderableR6VectorRf", &h_sphere)) &&
	       (shadow_pass = patch_take_over(img, "__ZN16CClientShadowMgr9PreRenderEv", &h_shadows)) &&
	       (leaf_pass = patch_take_over(img, "__ZN17CClientLeafSystem9PreRenderEv", &h_leaves));
#else
	clone_start(code + 0x40, sphere);
	clone_start(code + 0x50, shadows);
	clone_start(code + 0x60, leaves);
	((struct sphere_ctx *)G2H(kept))->orig = code + 0x40;
	wrap(sphere, code + 0x80, fn_sphere, kept, 0, 4);
	wrap(shadows, code + 0x100, fn_pass, kept, code + 0x50, 1);
	wrap(leaves, code + 0x140, fn_pass, kept, code + 0x60, 1);
	return 1;
#endif
}

const struct guest_patch patch_css2017_repeats = { .library = "client.dylib", .sha256 = "5576b87a955d57294e4a76f0cb7c395af61a01e20f736d72bf596d3b38b436ff",
	.game = "Counter-Strike: Source (2017 build)", .what = "ground below players and models near shadows asked for once", .apply = apply };
