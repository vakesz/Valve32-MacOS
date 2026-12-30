// This GoldSrc build ships layouts using "fit", but its parser accepts "scaled".
#include "../engine/patches.h"
#include <CommonCrypto/CommonDigest.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static int layout_scale(const char *token, const char *expected)
{
	if (!strcasecmp(expected, "scaled") && !strcasecmp(token, "fit")) return 0;
	return strcasecmp(token, expected);
}

static struct hfn scale = G("valve32_goldsrc_layout_scale", layout_scale, "i:pp");

int goldsrc_patch_background_scale(g32 at, const uint8_t call[5])
{
	uint8_t *p = G2H(at);
	if (memcmp(p, call, 5)) return 0;
	int32_t rel = (int32_t)(hfn_stub(&scale) - (at + 5));
	memcpy(p + 1, &rel, sizeof rel);
	return 1;
}

// The Multiplayer page has its own OK, Cancel and Apply, which only the shorter
// dialog kept out of sight. The dialog has the same three buttons.
static g32 multiplayer_page, find_child, set_visible, button_names;
static const char *const buttons[] = {"ok", "OK", "Cancel", "Apply"};
static void multiplayer(uint32_t *args, struct hres *r)
{
	r->rax = gcall(multiplayer_page, 2, args[0], args[1]);
	for (unsigned i = 0; i < sizeof buttons / sizeof *buttons; i++) {
		g32 button = (g32)gcall(find_child, 3, args[0], button_names + 8 * i, 0);
		if (button) gcall(set_visible, 2, button, 0);
	}
}
static struct hfn multiplayer_entry = R("valve32_goldsrc_multiplayer_page", multiplayer);

// Half-Life's current layouts omit controls still made by the Mac dialog.
static g32 options_dialog, get_pos, set_bounds;
static g32 control(g32 dialog, const char *name)
{
	g32 key = gstrdup(name);
	g32 child = (g32)gcall(find_child, 3, dialog, key, 1);
	gfree(key);
	return child;
}

static int unplaced(g32 child, g32 pos)
{
	if (!child) return 0;
	gcall(get_pos, 3, child, pos, pos + sizeof(int));
	int *xy = G2H(pos);
	return !xy[0] && !xy[1];
}

static void options(uint32_t *args, struct hres *r)
{
	static const struct { const char *name; int x, y, w, h; } controls[] = {
		{ "MouseLook", 30, 152, 160, 24 },
		{ "Joystick", 30, 176, 160, 24 },
		{ "JoystickLook", 208, 176, 280, 24 },
		{ "#GameUI_MicrophoneVolume", 40, 122, 420, 42 },
	}, video[] = {
		{ "Windowed", 34, 116, 218, 24 },
		{ "WidescreenFOV", 34, 140, 218, 24 },
		{ "VSync", 34, 164, 218, 24 },
		{ "DetailTextures", 34, 188, 218, 24 },
		{ "HDModels", 254, 116, 240, 24 },
		{ "AddonsFolder", 254, 140, 240, 24 },
		{ "LowVideoDetail", 254, 164, 240, 48 },
	};
	r->rax = gcall(options_dialog, 2, args[0], args[1]);
	g32 pos = gmalloc(2 * sizeof(int));
	for (unsigned i = 0; i < sizeof controls / sizeof *controls; i++) {
		g32 child = control(args[0], controls[i].name);
		if (unplaced(child, pos))
			gcall(set_bounds, 5, child, controls[i].x, controls[i].y, controls[i].w, controls[i].h);
	}
	// The modern resource adds two checkboxes the Mac game cannot use.
	// When all four legacy controls lack positions, lay out the real ones in two columns.
	g32 filtering = control(args[0], "TextureFiltering"), shaders = control(args[0], "UseShaders");
	if (filtering && shaders && unplaced(control(args[0], "LowVideoDetail"), pos) &&
	    unplaced(control(args[0], "HDModels"), pos) && unplaced(control(args[0], "AddonsFolder"), pos) &&
	    unplaced(control(args[0], "DetailTextures"), pos)) {
		gcall(set_visible, 2, filtering, 0);
		gcall(set_visible, 2, shaders, 0);
		for (unsigned i = 0; i < sizeof video / sizeof *video; i++) {
			g32 child = control(args[0], video[i].name);
			if (child) gcall(set_bounds, 5, child, video[i].x, video[i].y, video[i].w, video[i].h);
		}
	}
	gfree(pos);
}
static struct hfn options_entry = R("valve32_halflife_options", options);

static int include_file(CC_SHA256_CTX *hash, const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f) return 0;
	unsigned char buf[16384];
	size_t n;
	while ((n = fread(buf, 1, sizeof buf, f))) CC_SHA256_Update(hash, buf, (CC_LONG)n);
	int ok = !ferror(f);
	fclose(f);
	return ok;
}

// The standard 800x600 tiles are solid black. Use the shipped HD layout only
// for this pair of layouts and this set of blank tiles, never a custom menu.
static void menu_background(g32 scheme)
{
	static const char hd[] = "resource/HD_BackgroundLayout.txt";
	static const unsigned char stock[] = {
		0xd7,0x78,0x69,0x84,0xf9,0x7b,0x68,0xb9,0x82,0x1e,0xda,0xcc,0x3b,0x3c,0xca,0x10,
		0x38,0x06,0x3c,0x4e,0x4c,0xa2,0x12,0xd0,0xf0,0x3f,0x55,0x1f,0x7c,0x74,0x0f,0x1a
	};
	// lea resource/BackgroundLayout.txt(%ebx), %edx
	uint8_t *load = G2H(scheme + 0x4f);
	static const uint8_t original[] = {0x8d, 0x93, 0x1f, 0xba, 0x09, 0x00};
	if (memcmp(load, original, sizeof original)) return;
	CC_SHA256_CTX hash;
	CC_SHA256_Init(&hash);
	if (!include_file(&hash, "valve/resource/BackgroundLayout.txt") ||
	    !include_file(&hash, "valve/resource/HD_BackgroundLayout.txt")) return;
	char path[96];
	for (int row = 1; row <= 3; row++) for (int col = 'a'; col <= 'd'; col++) {
		snprintf(path, sizeof path, "valve/resource/background/800_%d_%c_loading.tga", row, col);
		if (!include_file(&hash, path)) return;
	}
	unsigned char digest[CC_SHA256_DIGEST_LENGTH];
	CC_SHA256_Final(digest, &hash);
	if (memcmp(digest, stock, sizeof stock)) return;
	for (int row = 1; row <= 7; row++) for (int col = 'a'; col <= 'o'; col++) {
		snprintf(path, sizeof path, "valve/resource/background/21_9_%d_%c_loading.tga", row, col);
		if (access(path, R_OK)) return;
	}
	g32 offset = gstrdup(hd) - (scheme + 0x11);
	memcpy(load + 2, &offset, sizeof offset);
}

static int apply(struct image *img)
{
	g32 fn = macho_local_sym(img, "__ZN10CBasePanel19ApplySchemeSettingsEPN5vgui27ISchemeE");
	if (!fn) return 0;
	static const uint8_t call[] = {0xe8, 0x0a, 0x7d, 0x09, 0x00};
	if (!goldsrc_patch_background_scale(fn + 0x43f, call)) return 0;
	g32 dialog = macho_local_sym(img, "__ZN14COptionsDialogC2EPN5vgui25PanelE");
	if (dialog) {
		// movl $406, 0x10(%esp): the height. Some pages have controls below it.
		uint8_t *height = G2H(dialog + 0x36);
		static const uint8_t original[] = {0xc7, 0x44, 0x24, 0x10, 0x96, 0x01, 0x00, 0x00};
		const uint32_t taller = 470;
		const char *constructor = "__ZN22COptionsSubMultiplayerC1EPN5vgui25PanelE";
		g32 page = macho_local_sym(img, constructor);
		multiplayer_page = macho_local_sym(img, "__ZN22COptionsSubMultiplayerC2EPN5vgui25PanelE");
		find_child = macho_local_sym(img, "__ZN5vgui25Panel15FindChildByNameEPKcb");
		set_visible = macho_local_sym(img, "__ZN5vgui25Panel10SetVisibleEb");
		if (memcmp(height, original, sizeof original) || !page || !multiplayer_page || !find_child || !set_visible) return 0;
		button_names = gcalloc(sizeof buttons / sizeof *buttons, 8);
		for (unsigned i = 0; i < sizeof buttons / sizeof *buttons; i++) strcpy(G2H(button_names + 8 * i), buttons[i]);
		if (!patch_jump(img, constructor, &multiplayer_entry)) return 0;
		memcpy(height + 4, &taller, sizeof taller);
		if (playing_goldsrc == HALF_LIFE) {
			options_dialog = dialog;
			get_pos = macho_local_sym(img, "__ZN5vgui25Panel6GetPosERiS1_");
			set_bounds = macho_local_sym(img, "__ZN5vgui25Panel9SetBoundsEiiii");
			if (!get_pos || !set_bounds ||
			    !patch_jump(img, "__ZN14COptionsDialogC1EPN5vgui25PanelE", &options_entry)) return 0;
			menu_background(fn);
		}
	}
	return 1;
}

const struct guest_patch patch_goldsrc_gameui = {
	.library = "gameui.dylib",
	.sha256 = "c0366f1be3ee65834d3dca0c6afbe42a5308da6248fa75dd008665d844ca9109",
	.game = "GoldSrc",
	.what = "fits menu background tiles and positions legacy options controls",
	.apply = apply,
};
