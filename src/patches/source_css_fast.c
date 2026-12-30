// Counter-Strike: Source (2017 build): small hot-loop fixes across shaderapidx9,
// vphysics, and client:
// - libtogl.dylib: the window server is not asked about every frame (present.c).
// - shaderapidx9.dylib: SSE2 AdjustUpdateRange (vec4 constant diffing) and a lockless
//   128-entry format cache for ComputeVertexDesc.
// - vphysics.dylib: replace flds + fisttpll in CTraceIVP::SupportMap with cvttss2si.
// - client.dylib: replace flds + fisttpll in C_OP_RenderSprites::RenderSpriteCard with cvttss2si.
#include "../engine/patches.h"
#include <string.h>
#include <sys/mman.h>

struct vdesc_entry {
	uint32_t fmt_lo, fmt_hi, state, ptr_mask;
	uint32_t tmpl[39];
};
struct vdesc_cache {
	g32 orig_fn, dummy_addr;
	struct vdesc_entry entries[128];
};

static int patch_adjust_update_range(struct image *img)
{
	const g32 at = macho_local_sym(img, "__ZL17AdjustUpdateRangePKfPKviPi");
	if (!at) return 0;
	static const uint8_t want[] = { 0x55, 0x89, 0xe5, 0x53, 0x57, 0x56, 0x8b, 0x45, 0x08, 0x85, 0xc0 };
	if (memcmp(G2H(at), want, sizeof want)) return 0;

	// In-place SSE2 replacement (109 bytes <= 159 bytes original body).
	// ABI: %ecx = pA, %edx = pB, 4(%esp) = n, 8(%esp) = pFirst, returns new count in %eax.
	uint8_t c[128];
	size_t n = 0;
#define PUT(...) do { const uint8_t b[] = { __VA_ARGS__ }; memcpy(c + n, b, sizeof b); n += sizeof b; } while (0)
	PUT(0x53, 0x56);				// push %ebx; push %esi (now 12(%esp)=n, 16(%esp)=pFirst)
	PUT(0x8b, 0x44, 0x24, 0x0c);			// mov 12(%esp), %eax
	PUT(0x31, 0xdb);				// xor %ebx, %ebx
	PUT(0x85, 0xc0);				// test %eax, %eax
	size_t jle_zero = n + 1;
	PUT(0x7e, 0x00);				// jle ret_zero

	size_t fwd = n;
	PUT(0x0f, 0x10, 0x02);				// movups (%edx), %xmm0
	PUT(0x0f, 0x10, 0x09);				// movups (%ecx), %xmm1
	PUT(0x66, 0x0f, 0x76, 0xc1);			// pcmpeqd %xmm1, %xmm0
	PUT(0x66, 0x0f, 0xd7, 0xf0);			// pmovmskb %xmm0, %esi
	PUT(0x81, 0xfe, 0xff, 0xff, 0x00, 0x00);	// cmp $0xffff, %esi
	size_t jne_found = n + 1;
	PUT(0x75, 0x00);				// jne found_first
	PUT(0x83, 0xc1, 0x10);				// add $16, %ecx
	PUT(0x83, 0xc2, 0x10);				// add $16, %edx
	PUT(0x43, 0x48);				// inc %ebx; dec %eax
	PUT(0x75, (uint8_t)(int8_t)((int)fwd - (int)(n + 2)));	// jne fwd

	size_t ret_zero = n;
	c[jle_zero] = (uint8_t)(int8_t)((int)ret_zero - (int)(jle_zero + 1));
	PUT(0x8b, 0x74, 0x24, 0x10);			// mov 16(%esp), %esi
	PUT(0x89, 0x1e);				// mov %ebx, (%esi)
	PUT(0x31, 0xc0);				// xor %eax, %eax
	PUT(0x5e, 0x5b, 0xc3);				// pop %esi; pop %ebx; ret

	size_t found_first = n;
	c[jne_found] = (uint8_t)(int8_t)((int)found_first - (int)(jne_found + 1));
	PUT(0x8b, 0x74, 0x24, 0x10);			// mov 16(%esp), %esi
	PUT(0x89, 0x1e);				// mov %ebx, (%esi)
	PUT(0x83, 0xf8, 0x02);				// cmp $2, %eax
	size_t jl_done = n + 1;
	PUT(0x7c, 0x00);				// jl done
	PUT(0x8d, 0x70, 0xff);				// lea -1(%eax), %esi
	PUT(0xc1, 0xe6, 0x04);				// shl $4, %esi
	PUT(0x01, 0xf1, 0x01, 0xf2);			// add %esi, %ecx; add %esi, %edx

	size_t bwd = n;
	PUT(0x0f, 0x10, 0x02);				// movups (%edx), %xmm0
	PUT(0x0f, 0x10, 0x09);				// movups (%ecx), %xmm1
	PUT(0x66, 0x0f, 0x76, 0xc1);			// pcmpeqd %xmm1, %xmm0
	PUT(0x66, 0x0f, 0xd7, 0xf0);			// pmovmskb %xmm0, %esi
	PUT(0x81, 0xfe, 0xff, 0xff, 0x00, 0x00);	// cmp $0xffff, %esi
	size_t jne_done = n + 1;
	PUT(0x75, 0x00);				// jne done
	PUT(0x83, 0xc1, 0xf0);				// add $-16, %ecx
	PUT(0x83, 0xc2, 0xf0);				// add $-16, %edx
	PUT(0x48);					// dec %eax
	PUT(0x83, 0xf8, 0x01);				// cmp $1, %eax
	PUT(0x7f, (uint8_t)(int8_t)((int)bwd - (int)(n + 2)));	// jg bwd

	size_t done = n;
	c[jl_done] = (uint8_t)(int8_t)((int)done - (int)(jl_done + 1));
	c[jne_done] = (uint8_t)(int8_t)((int)done - (int)(jne_done + 1));
	PUT(0x5e, 0x5b, 0xc3);				// pop %esi; pop %ebx; ret
#undef PUT
	memcpy(G2H(at), c, n);
	return 1;
}

static int patch_compute_vertex_desc(struct image *img)
{
	const g32 at = macho_local_sym(img, "__Z17ComputeVertexDescPhyR12VertexDesc_t");
	const g32 helper = fastlibc_code_for("_compute_vertex_desc", NULL);
	if (!at || !helper) return 0;
	static const uint8_t start[5] = { 0x55, 0x89, 0xe5, 0x53, 0x57 };
	static const uint8_t dummy_lea[] = { 0x8d, 0x87, 0x6f, 0x3b, 0x06, 0x00 };	// lea 0x63b6f(%edi), %eax at at+0x92
	if (memcmp(G2H(at), start, sizeof start) || memcmp(G2H(at + 0x92), dummy_lea, sizeof dummy_lea)) return 0;

	const g32 code = low_pages(4096, PROT_READ | PROT_WRITE | PROT_EXEC);
	const g32 orig = code;
	uint8_t *p = G2H(orig);
	const int32_t back = (int32_t)(at - orig - 5);
	memcpy(p, start, 5);
	p[5] = 0xe9;
	memcpy(p + 6, &back, 4);

	const g32 cache_addr = low_pages((sizeof(struct vdesc_cache) + 4095) & ~4095u, PROT_READ | PROT_WRITE);
	struct vdesc_cache *cache = G2H(cache_addr);
	cache->orig_fn = orig;
	cache->dummy_addr = at + 0x11 + 0x63b6f;	// PIC base (at+0x11) + 0x63b6f

	// Wrapper: sub $28, %esp; pass (cache, pVertexMemory, fmt_lo, fmt_hi, desc); call helper; add $28, %esp; ret
	const g32 wrap = code + 64;
	uint8_t w[] = {
		0x83, 0xec, 0x1c,				// sub $28, %esp (16-byte aligned before call)
		0xc7, 0x04, 0x24, 0, 0, 0, 0,			// movl $cache_addr, (%esp)
		0x8b, 0x44, 0x24, 0x20, 0x89, 0x44, 0x24, 0x04,	// pVertexMemory
		0x8b, 0x44, 0x24, 0x24, 0x89, 0x44, 0x24, 0x08,	// fmt_lo
		0x8b, 0x44, 0x24, 0x28, 0x89, 0x44, 0x24, 0x0c,	// fmt_hi
		0x8b, 0x44, 0x24, 0x2c, 0x89, 0x44, 0x24, 0x10,	// desc
		0xe8, 0, 0, 0, 0,				// call helper
		0x83, 0xc4, 0x1c, 0xc3,				// add $28, %esp; ret
	};
	const int32_t call_rel = (int32_t)(helper - (wrap + 47));
	memcpy(w + 6, &cache_addr, 4);
	memcpy(w + 43, &call_rel, 4);
	memcpy(G2H(wrap), w, sizeof w);

	uint8_t *dst = G2H(at);
	const int32_t j = (int32_t)(wrap - (at + 5));
	dst[0] = 0xe9;
	memcpy(dst + 1, &j, 4);
	return 1;
}

static int apply_shaderapi(struct image *img)
{
	return patch_adjust_update_range(img) + patch_compute_vertex_desc(img);
}

static int apply_vphysics(struct image *img)
{
	const g32 fn = macho_local_sym(img, "__ZNK9CTraceIVP10SupportMapERK6VectorPS0_");
	if (!fn) return 0;
	const g32 site = fn + 0x35d;
	static const uint8_t want[14] = { 0xf3, 0x0f, 0x11, 0x4d, 0xa8, 0xd9, 0x45, 0xa8, 0xdd, 0x4d, 0xa0, 0x8b, 0x7d, 0xa0 };
	static const uint8_t repl[14] = { 0xf3, 0x0f, 0x2c, 0xf9, 0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00, 0x0f, 0x1f, 0x40, 0x00 };
	if (memcmp(G2H(site), want, sizeof want)) return 0;
	memcpy(G2H(site), repl, sizeof repl);
	return 1;
}

static int apply_sprites(struct image *img)
{
	const g32 fn = macho_local_sym(img, "__ZNK18C_OP_RenderSprites16RenderSpriteCardER12CMeshBuilderPNS_27C_OP_RenderSpritesContext_tER18SpriteRenderInfo_tiPK20ParticleRenderData_tP6Vector");
	if (!fn) return 0;
	static const uint8_t want1[14] = { 0xf3, 0x0f, 0x11, 0x4d, 0xe8, 0xd9, 0x45, 0xe8, 0xdd, 0x4d, 0xe0, 0x8b, 0x55, 0xe0 };
	static const uint8_t repl1[14] = { 0xf3, 0x0f, 0x2c, 0xd1, 0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00, 0x0f, 0x1f, 0x40, 0x00 };
	static const uint8_t want2[14] = { 0xf3, 0x0f, 0x11, 0x45, 0xe8, 0xd9, 0x45, 0xe8, 0xdd, 0x4d, 0xe0, 0x8b, 0x7d, 0xe0 };
	static const uint8_t repl2[14] = { 0xf3, 0x0f, 0x2c, 0xf8, 0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00, 0x0f, 0x1f, 0x40, 0x00 };
	if (memcmp(G2H(fn + 0x2dd), want1, sizeof want1) || memcmp(G2H(fn + 0xcc7), want2, sizeof want2)) return 0;
	memcpy(G2H(fn + 0x2dd), repl1, sizeof repl1);
	memcpy(G2H(fn + 0xcc7), repl2, sizeof repl2);
	return 1;
}

// In a normal match the game waits for OpenGL's own thread, which waits here.
extern int valve32_fast_present __attribute__((weak_import));
static int apply_present(struct image *img)
{
	(void)img;
	if (!&valve32_fast_present) return 0;
	valve32_fast_present = 1;
	return 1;
}

const struct guest_patch patch_css2017_present = {
	.library = "libtogl.dylib",
	.sha256 = "c068ca83900f363d9ab6ff7d3da6e1fa1595931e47638e5ab20919b1f2d78c35",
	.game = "Counter-Strike: Source (2017 build)",
	.what = "the window server is not asked about every frame",
	.apply = apply_present,
};
const struct guest_patch patch_css2017_shaderapi = {
	.library = "shaderapidx9.dylib",
	.sha256 = "397b0cb5ccec1f4e1f1c3edc3bac78b23f1d72bddb14ef794fec297e8bf47c84",
	.game = "Counter-Strike: Source (2017 build)",
	.what = "vertex descriptions cached and shader constant diffing as SSE2",
	.apply = apply_shaderapi,
};
const struct guest_patch patch_css2017_vphysics = {
	.library = "vphysics.dylib",
	.sha256 = "cfca1cc004ab12f3366eb0e6d77ed5e6913c70a7ee73fd9b5cba0ef7a8031e48",
	.game = "Counter-Strike: Source (2017 build)",
	.what = "collision support map converts float index without x87",
	.apply = apply_vphysics,
};
const struct guest_patch patch_css2017_sprites = {
	.library = "client.dylib",
	.sha256 = "5576b87a955d57294e4a76f0cb7c395af61a01e20f736d72bf596d3b38b436ff",
	.game = "Counter-Strike: Source (2017 build)",
	.what = "sprite particles convert frame index without x87",
	.apply = apply_sprites,
};
