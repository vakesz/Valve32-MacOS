// Counter-Strike: Source (2017 build): stdshader_dx9.dylib calls GammaToLinearf
// three times per VertexLitGeneric draw call, paying x87 return/store overhead
// on every channel. Replacing the three calls inside
// SetModulationPixelShaderDynamicState_LinearColorSpace with an SSE2 table lookup
// computes the exact same floats without touching x87.
#include "../engine/patches.h"
#include <string.h>

static int apply_css(struct image *img)
{
	const g32 mod = macho_local_sym(img, "__ZN13CBaseVSShader53SetModulationPixelShaderDynamicState_LinearColorSpaceEi");
	const g32 g2l = macho_local_sym(img, "__Z13GammaToLinearf");
	const g32 helper = fastlibc_code_for("_gamma_mod3", NULL);
	if (!mod || !g2l || !helper) return 0;

	// Verify the three GammaToLinearf sites at mod+0x49..mod+0xcb and the table lookup at g2l+0x2c
	static const uint8_t want_mod[] = { 0xf3, 0x0f, 0x10, 0x45, 0xe0, 0xf3, 0x0f, 0x10, 0x8f, 0x8e, 0x0c, 0x08, 0x00 };
	static const uint8_t want_g2l[] = { 0xf3, 0x0f, 0x10, 0x8c, 0x88, 0x46, 0xa4, 0x02, 0x00 };
	if (memcmp(G2H(mod + 0x49), want_mod, sizeof want_mod)) return 0;
	if (memcmp(G2H(g2l + 0x2c), want_g2l, sizeof want_g2l)) return 0;

	// table address = (g2l + 0x16) + 0x2a446 (PIC base after call/pop at g2l+0x11..0x16)
	const g32 table = g2l + 0x16 + 0x2a446;
	const g32 site = mod + 0x49;
	const g32 cont = mod + 0xcb;
	uint8_t patch[] = {
		0x89, 0x1c, 0x24,				// mov %ebx, (%esp)
		0xc7, 0x44, 0x24, 0x04, 0, 0, 0, 0,		// movl $table, 4(%esp)
		0xe8, 0, 0, 0, 0,				// call valve32_fast_gamma_mod3
		0x8b, 0x55, 0x0c,				// mov 0xc(%ebp), %edx
		0xe9, 0, 0, 0, 0,				// jmp mod+0xcb
	};
	const int32_t call_rel = (int32_t)(helper - (site + 16));
	const int32_t jmp_rel = (int32_t)(cont - (site + 24));
	memcpy(patch + 7, &table, 4);
	memcpy(patch + 12, &call_rel, 4);
	memcpy(patch + 20, &jmp_rel, 4);
	memcpy(G2H(site), patch, sizeof patch);
	return 1;
}

const struct guest_patch patch_css2017_shaders = {
	.library = "stdshader_dx9.dylib",
	.sha256 = "d04d26554a73d52df9d513d10a677a56b75c6d27c9dadb3f91fc762357dd9142",
	.game = "Counter-Strike: Source (2017 build)",
	.what = "shader modulation converts gamma without x87",
	.apply = apply_css,
};
