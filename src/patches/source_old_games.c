// Day of Defeat: Source, Half-Life 2: Deathmatch and Half-Life Deathmatch: Source, as Steam
// installs them: the libraries in bin/ are Team Fortress 2's of January 2024, but the games'
// own client.dylib and server.dylib are some years older. No Mac can start them.
//
// Both sides call each other through tables of methods, by position, and in between Valve
// took methods out and added others. Comparing the functions these libraries share with
// Team Fortress 2's own shows what moved:
//   command line    from the 5th on one place up (HasParm was put before them, now it is last)
//   engine          from the 93rd on one place up (the 92nd, IsInternalBuild, is gone)
//   material stub   the last, 135, is now 136
//   VEngineVGui001  is 002 now; the places these games use are the same
//   data cache      a section of it has two new methods before all others; captions use one
// So the games get stand-ins, whose methods pass the call on to the right place. The other
// way round nothing moved, but the engine knows a few methods more at the end of the games'
// tables. Those now answer "no".
#include "../engine/patches.h"
#include <string.h>
#include <sys/mman.h>

#define U32(a) (*(uint32_t *)G2H(a))
enum { CODE = 16, SPARE = 8 };		// bytes of one passing method; new places at the end

static g32 answers_no(void)
{
	static g32 at;
	if (!at) {
		at = low_pages(4096, PROT_READ | PROT_WRITE | PROT_EXEC);
		memcpy(G2H(at), (uint8_t[]){ 0x31, 0xc0, 0xc3 }, 3);		// xor %eax, %eax; ret
	}
	return at;
}

// an object with the methods of another, which there are `later` places further on. The one
// at place `gone` does not exist there, and all after it are one place earlier
enum { NONE = 1000 };
static g32 stand_in(g32 object, uint32_t later, uint32_t gone, uint32_t methods)
{
	const g32 code = low_pages((CODE * methods + 4095) & ~4095u, PROT_READ | PROT_WRITE | PROT_EXEC);
	const g32 at = low_pages(4096, PROT_READ | PROT_WRITE), table = U32(object), no = answers_no();
	U32(at) = at + 4;
	for (uint32_t i = 0; i < methods; i++) {
		uint8_t *p = G2H(code + CODE * i);
		if (i == gone) { U32(at + 4 + 4 * i) = no; continue; }
		const g32 rel = U32(table + 4 * (i + later - (i > gone))) - (code + CODE * i + 13);
		memcpy(p, (uint8_t[]){ 0xc7, 0x44, 0x24, 4 }, 4);		// movl $object, 4(%esp)
		memcpy(p + 4, &object, 4);
		p[8] = 0xe9;							// jmp to its method
		memcpy(p + 9, &rel, 4);
		U32(at + 4 + 4 * i) = code + CODE * i;
	}
	return at;
}

static g32 command_line_was;
static void t_command_line(uint32_t *args, struct hres *r)
{
	static g32 of, ours;
	(void)args;
	const g32 now = gcall(command_line_was, 0);
	if (now && now != of) ours = stand_in(now, 0, 4, 15), of = now;
	RET(ours);
}
static struct hfn h_command_line = R("CommandLine_Tier0 (valve32 patch)", t_command_line);

// the data cache and its sections
static g32 cache;
static uint32_t section(g32 real)
{
	static g32 of[16], ours[16];
	for (int i = 0; real && i < 16; i++) {
		if (!of[i]) ours[i] = stand_in(real, 2, NONE, 31), of[i] = real;
		if (of[i] == real) return ours[i];
	}
	return 0;
}
static void t_add_section(uint32_t *args, struct hres *r) { RET(section(gcall(U32(U32(cache) + 36), 5, cache, A(1), A(2), A(3), A(4)))); }
static void t_find_section(uint32_t *args, struct hres *r) { RET(section(gcall(U32(U32(cache) + 44), 2, cache, A(1)))); }
static struct hfn h_add_section = R("CDataCache::AddSection (valve32 patch)", t_add_section), h_find_section = R("CDataCache::FindSection (valve32 patch)", t_find_section);

// what the engine has for the game
static uint32_t from_engine(g32 factory, g32 name, g32 result)
{
	static g32 vgui, of, ours;
	const char *s = G2H(name);
	if (!strcmp(s, "VEngineVGui001")) {
		if (!vgui) vgui = gstrdup("VEngineVGui002");
		return gcall(factory, 2, vgui, result);
	}
	const g32 object = gcall(factory, 2, name, result);
	if (object && !strcmp(s, "VDataCache003")) {
		static g32 our_cache;
		if (!our_cache) {
			our_cache = stand_in(object, 0, NONE, 15), cache = object;
			U32(U32(our_cache) + 36) = hfn_stub(&h_add_section);
			U32(U32(our_cache) + 44) = hfn_stub(&h_find_section);
		}
		return our_cache;
	}
	if (!object || strcmp(s, "VEngineServer023")) return object;
	if (object != of) ours = stand_in(object, 0, 92, 124), of = object;
	return ours;
}
static g32 factory[2], init_was[2], create_was[2];
static void t_client_factory(uint32_t *args, struct hres *r) { RET(from_engine(factory[0], A(0), A(1))); }
static void t_server_factory(uint32_t *args, struct hres *r) { RET(from_engine(factory[1], A(0), A(1))); }
static struct hfn h_factory[2] = { R("client's factory (valve32 patch)", t_client_factory), R("server's factory (valve32 patch)", t_server_factory) };
static void t_client_init(uint32_t *args, struct hres *r)
{
	factory[0] = A(1);
	RET(gcall(init_was[0], 4, A(0), hfn_stub(&h_factory[0]), A(2), A(3)));
}
static void t_server_init(uint32_t *args, struct hres *r)
{
	factory[1] = A(1);
	RET(gcall(init_was[1], 5, A(0), hfn_stub(&h_factory[1]), A(2), A(3), A(4)));
}
static struct hfn h_init[2] = { R("CHLClient::Init (valve32 patch)", t_client_init), R("CServerGameDLL::DLLInit (valve32 patch)", t_server_init) };

// what the game has for the engine
static uint32_t from_game(g32 create, g32 name, g32 result)
{
	static const struct { const char *name; uint32_t methods; } longer[] = {
		{ "VClient017", 77 },			// BHaveChatSuspensionInCurrentMatch, DisplayVoiceUnavailableMessage
		{ "ServerGameDLL010", 47 },		// GetWorkshopMap
		{ "ServerGameClients004", 18 },		// ClientVoice
	};
	static g32 done[sizeof longer / sizeof *longer];
	const g32 object = gcall(create, 2, name, result);
	for (size_t i = 0; object && i < sizeof longer / sizeof *longer; i++) {
		if (done[i] || strcmp(G2H(name), longer[i].name)) continue;
		const uint32_t n = longer[i].methods;
		const g32 at = low_pages(4096, PROT_READ | PROT_WRITE);
		memcpy(G2H(at), G2H(U32(object) - 8), 4 * (n + 2));		// with the two words before
		for (uint32_t k = 0; k < SPARE; k++) U32(at + 8 + 4 * (n + k)) = answers_no();
		U32(object) = done[i] = at + 8;
	}
	return object;
}
static void t_client_create(uint32_t *args, struct hres *r) { RET(from_game(create_was[0], A(0), A(1))); }
static void t_server_create(uint32_t *args, struct hres *r) { RET(from_game(create_was[1], A(0), A(1))); }
static struct hfn h_create[2] = { R("client's CreateInterface (valve32 patch)", t_client_create), R("server's CreateInterface (valve32 patch)", t_server_create) };

static int apply(struct image *img, int server)
{
	extern int macho_section(struct image *img, const char *seg, const char *sect, g32 *addr, uint32_t *size);
	g32 imports;
	uint32_t size, found = 0;
	command_line_was = macho_find_any("_CommandLine_Tier0");
	if (!command_line_was || !macho_section(img, "__DATA", "__la_symbol_ptr", &imports, &size)) return 0;
	if (!server) {
		// CMatStubHandler's start: call *0x21c(a register)
		const g32 stub = macho_local_sym(img, "__ZN15CMatStubHandlerC1Ev");
		uint8_t *p = stub ? G2H(stub) : NULL;
		int i = 0;
		while (p && i < 0x100 && !(p[i] == 0xff && p[i + 1] >= 0x90 && p[i + 1] <= 0x97 && !memcmp(p + i + 2, (uint8_t[]){ 0x1c, 2, 0, 0 }, 4))) i++;
		if (!p || i == 0x100) return 0;
		p[i + 2] = 0x20;
	}
	for (uint32_t i = 0; i < size; i += 4) if (U32(imports + i) == command_line_was) U32(imports + i) = hfn_stub(&h_command_line), found++;
	if (!found) return 0;
	init_was[server] = patch_take_over(img, server ? "__ZN14CServerGameDLL7DLLInitEPFPvPKcPiES5_S5_P11CGlobalVars" : "__ZN9CHLClient4InitEPFPvPKcPiES5_P15CGlobalVarsBase", &h_init[server]);
	create_was[server] = patch_take_over(img, "_CreateInterface", &h_create[server]);
	return init_was[server] && create_was[server];
}
static int apply_client(struct image *img) { return apply(img, 0); }
static int apply_server(struct image *img) { return apply(img, 1); }

#define OLD(name, file, hash, title, how) \
	const struct guest_patch name = { .library = file, .sha256 = hash, .game = title, \
		.what = "calls between it and the newer engine reach the right methods", .apply = how }
OLD(patch_dods_client_calls, "client.dylib", "6cd9c87a0190791fc086819b2faf1c5a5375d2ef93bfaf85b8142ded1d1af11d", "Day of Defeat: Source", apply_client);
OLD(patch_dods_server_calls, "server.dylib", "532871714e7af02caf0423d02df0ce3d3c3c8fea7cbf3f731e958c0924e867a6", "Day of Defeat: Source", apply_server);
OLD(patch_hl2mp_client_calls, "client.dylib", "3a93b2de78d072ec67d46ec8ab8434981ae3a17b3612072401a645c17dda6d74", "Half-Life 2: Deathmatch", apply_client);
OLD(patch_hl2mp_server_calls, "server.dylib", "7decfef72934c8e9dd1e3646446af3c46de4a61510f76a852958a09451dc7985", "Half-Life 2: Deathmatch", apply_server);
OLD(patch_hl1mp_client_calls, "client.dylib", "273facea53abb860e594ab8525e80375f1061276285723f2c3635dc05063d0b2", "Half-Life Deathmatch: Source", apply_client);
OLD(patch_hl1mp_server_calls, "server.dylib", "6a03e7f009c51687d5237646c4b6ec41df1acc1e2e3d41a271481cfb2994bfb3", "Half-Life Deathmatch: Source", apply_server);
