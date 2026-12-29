// Work the client repeats at every spawn, though the answer never changes on a map.
//
// The team menu reads the map's description again whenever a line of the scoreboard
// changes, for each player at the start of a round, and lays the text out anew each time.
// And the place a spectator starts from is searched in the text of the whole map, up to
// four times, whenever the client starts over. Together that took up to 4 ms of a frame.
//
// The picture of the map from above was read at the first of them; now it is with the level.
#include "../engine/patches.h"
#ifdef CHECK_PATCHES
#include <stdio.h>
#endif
#include <string.h>
#include <time.h>
#include <zlib.h>

enum {
	TEXT = 0x128, COLOR = 0xdc,			// CTeamMenu: its RichText, and that one's GetFgColor
	PIC = 0x11, ENGINE = 0xa6d27, ENTITY = 0xd4,	// the search: its cl_enginefunc_t, and GetEntityByIndex in it
	MODEL = 0xb94, ENTITIES = 0x180,		// cl_entity_t, model_t
	SPECTATOR = 0x350, SPECTATOR_AT = 0x3d5,	// CHud: its CHudSpectator, and where VidInit has that
	LEVEL = 0x57c,					// CHudSpectator: the name of the map
	LEVEL_NAME = 0x128,				// cl_enginefunc_t: GetLevelName
	UNWRITTEN = 0x7fa5c3e1,				// a float that no text stands for
};
static g32 load_page, to_start, find_entity, engine_slot, spectator, read_overview, load_picture;

// what CHudSpectator::Reset does when it finds itself on another map
static void overview(void)
{
	const g32 level = (g32)gcall(*(g32 *)G2H(*(g32 *)G2H(engine_slot) + LEVEL_NAME), 0);
	if (!level || !*(char *)G2H(level) || !strcmp(G2H(spectator + LEVEL), G2H(level))) return;
	gcall(read_overview, 1, spectator);
	gcall(load_picture, 1, spectator);
}

// void CTeamMenu::LoadMapPage(const char *map)
static void page(uint32_t *a, struct hres *r)
{
	static struct { g32 menu, text; uint32_t color, created; uint64_t until; char map[64]; } shown;
	const char *map = G2H(a[1]);
	const g32 text = *(g32 *)G2H(a[0] + TEXT);
	const uint32_t color = (uint32_t)gcall(*(g32 *)G2H(*(g32 *)G2H(text) + COLOR), 1, text);
	const uint32_t created = files_created;
	const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	r->rax = 0;
	if (now < shown.until && shown.menu == a[0] && shown.text == text && shown.color == color && shown.created == created && !strcmp(shown.map, map)) {
		gcall(to_start, 1, text);		// it begins at the top again, as after a new text
		return;
	}
	shown.menu = 0;
	gcall(load_page, 2, a[0], a[1]);
	if (strlen(map) >= sizeof shown.map) return;
	strcpy(shown.map, map);
	shown.text = text, shown.color = color, shown.created = created, shown.menu = a[0];
	shown.until = now + 10000000000ull;	// it may be missing, and appear
}

// int UTIL_FindEntityInMap(char *name, float *origin, float *angles)
static void find(uint32_t *a, struct hres *r)
{
	enum { KEPT = 8 };
	static struct { uint32_t length, sum, answer, floats[6]; char name[48]; } kept[KEPT];
	static unsigned next;
	static g32 floats;
	const char *name = G2H(a[0]);
	const g32 world = (g32)gcall(*(g32 *)G2H(*(g32 *)G2H(engine_slot) + ENTITY), 1, 0);
	const g32 model = world ? *(g32 *)G2H(world + MODEL) : 0, entities = model ? *(g32 *)G2H(model + ENTITIES) : 0;
	if (!entities || strlen(name) >= sizeof kept->name) { r->rax = gcall(find_entity, 3, a[0], a[1], a[2]); return; }
	const uint32_t length = (uint32_t)strlen(G2H(entities)), sum = (uint32_t)crc32(0, G2H(entities), length);
	unsigned i = 0;
	while (i < KEPT && !(kept[i].length == length && kept[i].sum == sum && !strcmp(kept[i].name, name))) i++;
	if (i == KEPT) {
		if (!floats) floats = gmalloc(sizeof kept->floats);
		uint32_t *f = G2H(floats);
		for (int k = 0; k < 6; k++) f[k] = UNWRITTEN;
		i = next++ % KEPT;
		kept[i].answer = (uint32_t)gcall(find_entity, 3, a[0], floats, floats + 12);
		memcpy(kept[i].floats, f, sizeof kept->floats);
		kept[i].length = length, kept[i].sum = sum;
		strcpy(kept[i].name, name);
	}
	// what the search came across on its way is stored too, found or not, as it does itself
	uint32_t *origin = G2H(a[1]), *angles = G2H(a[2]);
	for (int k = 0; k < 3; k++) {
		if (kept[i].floats[k] != UNWRITTEN) origin[k] = kept[i].floats[k];
		if (kept[i].floats[3 + k] != UNWRITTEN) angles[k] = kept[i].floats[3 + k];
	}
	r->rax = kept[i].answer;
#ifdef CHECK_PATCHES
	static g32 again;
	if (!again) again = gmalloc(24);
	for (int k = 0; k < 6; k++) ((uint32_t *)G2H(again))[k] = UNWRITTEN;
	const uint32_t was = (uint32_t)gcall(find_entity, 3, a[0], again, again + 12);
	fprintf(stderr, "check spawn: %s %s\n", name, was == kept[i].answer && !memcmp(G2H(again), kept[i].floats, 24) ? "same" : "DIFFERENT");
#endif
}

static int install(struct image *img)
{
	static const char page_name[] = "__ZN9CTeamMenu11LoadMapPageEPKc", find_name[] = "__Z20UTIL_FindEntityInMapPcPfS0_";
	static struct hfn native_page = R("valve32_goldsrc_map_page", page), native_find = R("valve32_goldsrc_find_entity", find);
	static const uint8_t call[] = { 0xff, 0x93, ENTITY, 0, 0, 0 };		// calll *ENTITY(%ebx)
	const g32 search = macho_local_sym(img, find_name);
	to_start = macho_local_sym(img, "__ZN5vgui28RichText13GotoTextStartEv");
	if (!search || !to_start || !macho_local_sym(img, page_name) || memcmp(G2H(search + 0x36), call, sizeof call)) return 0;
	engine_slot = search + PIC + ENGINE;
	load_page = patch_take_over(img, page_name, &native_page), find_entity = patch_take_over(img, find_name, &native_find);
	if (!load_page || !find_entity) return 0;
	// CHud::VidInit: leal SPECTATOR(%esi), %eax; movl %eax, (%esp); calll CHudSpectator::VidInit
	static const uint8_t part[] = { 0x8d, 0x86, SPECTATOR & 255, SPECTATOR >> 8, 0, 0, 0x89, 0x04, 0x24, 0xe8 };
	const g32 hud = macho_local_sym(img, "_gHUD"), hud_start = macho_local_sym(img, "__ZN4CHud7VidInitEv");
	read_overview = macho_local_sym(img, "__ZN13CHudSpectator17ParseOverviewFileEv"), load_picture = macho_local_sym(img, "__ZN13CHudSpectator14LoadMapSpritesEv");
	if (!hud || !hud_start || !read_overview || !load_picture || memcmp(G2H(hud_start + SPECTATOR_AT), part, sizeof part)) return 0;
	spectator = hud + SPECTATOR;
	goldsrc_level_ready = overview;
	return 1;
}

const struct guest_patch patch_goldsrc_spawn = {
	.library = "client.dylib",
	.sha256 = "f52ffe4e1058f08f3cc21e73a16ed3b9f3afb1fada4df05c260adb6e4242836b",
	.game = "Counter-Strike 1.6",
	.what = "does not read a map's description and entities again at every spawn",
	.apply = install,
};
