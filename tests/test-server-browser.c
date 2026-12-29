// Unit tests for src/engine/server_browser.c packet parsing, per-game validation,
// anti-rotation, A2S_PLAYER consistency, and tracker IP extraction.
#define TEST_SERVER_BROWSER
#include "../src/engine/server_browser.c"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;
#define CHECK(cond, msg) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
		failures++; \
	} \
} while (0)

struct pkt_buf { uint8_t d[1024]; size_t n; };
static void put_u8(struct pkt_buf *b, uint8_t v) { b->d[b->n++] = v; }
static void put_u16(struct pkt_buf *b, uint16_t v) { put_u8(b, (uint8_t)v); put_u8(b, (uint8_t)(v >> 8)); }
static void put_u32(struct pkt_buf *b, uint32_t v) { memcpy(b->d + b->n, &v, 4); b->n += 4; }
static void put_u64(struct pkt_buf *b, uint64_t v) { memcpy(b->d + b->n, &v, 8); b->n += 8; }
static void put_f32(struct pkt_buf *b, float v) { memcpy(b->d + b->n, &v, 4); b->n += 4; }
static void put_str(struct pkt_buf *b, const char *s) { size_t l = strlen(s) + 1; memcpy(b->d + b->n, s, l); b->n += l; }

static struct pkt_buf make_info_pkt(uint8_t proto, const char *name, const char *map, const char *folder,
				    const char *desc, uint16_t app_id, uint8_t players, uint8_t max_p, uint8_t bots,
				    uint8_t pw, uint8_t vac, const char *ver, int has_edf, uint8_t edf,
				    uint64_t steam_id, const char *tags)
{
	struct pkt_buf b = { .n = 0 };
	put_u32(&b, 0xffffffffu);
	put_u8(&b, 0x49);
	put_u8(&b, proto);
	put_str(&b, name);
	put_str(&b, map);
	put_str(&b, folder);
	put_str(&b, desc);
	put_u16(&b, app_id);
	put_u8(&b, players);
	put_u8(&b, max_p);
	put_u8(&b, bots);
	put_u8(&b, 'd');
	put_u8(&b, 'l');
	put_u8(&b, pw);
	put_u8(&b, vac);
	put_str(&b, ver);
	if (has_edf) {
		put_u8(&b, edf);
		if (edf & 0x80) put_u16(&b, 27015);
		if (edf & 0x10) put_u64(&b, steam_id);
		if (edf & 0x40) { put_u16(&b, 27020); put_str(&b, "SourceTV"); }
		if (edf & 0x20) put_str(&b, tags ? tags : "");
		if (edf & 0x01) put_u64(&b, app_id);
	}
	return b;
}

static struct pkt_buf make_player_pkt(int count, const int32_t *scores, const float *durs)
{
	struct pkt_buf b = { .n = 0 };
	put_u32(&b, 0xffffffffu);
	put_u8(&b, 0x44);
	put_u8(&b, (uint8_t)count);
	for (int i = 0; i < count; i++) {
		put_u8(&b, (uint8_t)i);
		char nm[16];
		snprintf(nm, sizeof nm, "p%d", i);
		put_str(&b, nm);
		put_u32(&b, (uint32_t)scores[i]);
		put_f32(&b, durs[i]);
	}
	return b;
}

static void test_layout_and_versions(void)
{
	CHECK(offsetof(struct sb_gsi, steam_id) == 368, "sb_gsi steam_id offset");
	CHECK(sizeof(struct sb_gsi) == 376, "sb_gsi total size");
	CHECK(sb_parse_version("11345315") == 11345315, "parse CS:S version");
	CHECK(sb_parse_version("1.1.2.7/Stdio") == 1127, "parse CS 1.6 version");
	CHECK(sb_parse_version("1.1.2.2/Stdio") == 1122, "parse HL1 version");
	CHECK(sb_parse_version("") == 0, "parse empty version");
}

static void test_cs16_validation(void)
{
	const struct sb_game *cs16 = sb_find_game(10);
	CHECK(cs16 != NULL, "find CS 1.6");

	struct sb_info in;
	struct pkt_buf ok = make_info_pkt(48, "[HU] CLANS.HU #1 KZ", "kz_longjumps2", "cstrike", "Counter-Strike",
					  10, 12, 32, 0, 0, 1, "1.1.2.7/Stdio", 1, 0xb1, 90123456789ull, "kz,eu");
	CHECK(sb_parse_a2s_info(ok.d, ok.n, &in), "parse CS 1.6 modern 'I'");
	CHECK(in.server_version == 1127 && in.steam_id == 90123456789ull && !strcmp(in.tags, "kz,eu"), "CS 1.6 parsed fields");
	CHECK(sb_info_valid(cs16, &in, NULL), "accept valid CS 1.6");

	// Hand-written A2S spoofer with EDF=0x00
	struct pkt_buf no_edf = make_info_pkt(48, "FREE VIP DUST2", "de_dust2", "cstrike", "Counter-Strike",
					      10, 29, 32, 0, 0, 1, "1.1.2.7/Stdio", 0, 0, 0, NULL);
	CHECK(sb_parse_a2s_info(no_edf.d, no_edf.n, &in) && !sb_info_valid(cs16, &in, NULL), "reject EDF=0x00 spoofer");

	// Impossible slot count (255/255)
	struct pkt_buf big = make_info_pkt(48, "Spam 255", "de_dust2", "cstrike", "Counter-Strike",
					   10, 255, 255, 0, 0, 1, "1.1.2.7/Stdio", 1, 0x80, 0, NULL);
	CHECK(sb_parse_a2s_info(big.d, big.n, &in) && !sb_info_valid(cs16, &in, NULL), "reject 255-slot CS 1.6");

	// All-bot CS 1.6 server hidden
	struct pkt_buf bots = make_info_pkt(48, "Bot Farm", "de_dust2", "cstrike", "Counter-Strike",
					    10, 4, 32, 4, 0, 1, "1.1.2.7/Stdio", 1, 0x80, 0, NULL);
	CHECK(sb_parse_a2s_info(bots.d, bots.n, &in) && !sb_info_valid(cs16, &in, NULL), "reject all-bot CS 1.6");

	// Humans + bots allowed
	struct pkt_buf mixed = make_info_pkt(48, "Pub + 2 bots", "de_dust2", "cstrike", "Counter-Strike",
					     10, 5, 32, 2, 0, 1, "1.1.2.7/Stdio", 1, 0x80, 0, NULL);
	CHECK(sb_parse_a2s_info(mixed.d, mixed.n, &in) && sb_info_valid(cs16, &in, NULL), "accept mixed human+bot CS 1.6");

	// Newline in name or control char in map rejected
	struct pkt_buf nl = make_info_pkt(48, "Line1\nLine2", "de_dust2", "cstrike", "Counter-Strike",
					  10, 0, 32, 0, 0, 1, "1.1.2.7/Stdio", 1, 0x80, 0, NULL);
	CHECK(sb_parse_a2s_info(nl.d, nl.n, &in) && !sb_info_valid(cs16, &in, NULL), "reject newline in name");
	struct pkt_buf badmap = make_info_pkt(48, "Good", "de_\x01dust2", "cstrike", "Counter-Strike",
					      10, 0, 32, 0, 0, 1, "1.1.2.7/Stdio", 1, 0x80, 0, NULL);
	CHECK(sb_parse_a2s_info(badmap.d, badmap.n, &in) && !sb_info_valid(cs16, &in, NULL), "reject control char in map");

	// Legacy GoldSrc 'm' response accepted for CS 1.6, rejected for CS:S
	struct pkt_buf leg = { .n = 0 };
	put_u32(&leg, 0xffffffffu);
	put_u8(&leg, 0x6d);
	put_str(&leg, "1.2.3.4:27015");
	put_str(&leg, "Legacy HLDS");
	put_str(&leg, "de_nuke");
	put_str(&leg, "cstrike");
	put_str(&leg, "Counter-Strike");
	put_u8(&leg, 5);
	put_u8(&leg, 16);
	put_u8(&leg, 47);
	put_u8(&leg, 'd');
	put_u8(&leg, 'l');
	put_u8(&leg, 0);
	put_u8(&leg, 0);	// is_mod=0
	put_u8(&leg, 1);	// secure
	put_u8(&leg, 0);	// bots
	CHECK(sb_parse_a2s_info(leg.d, leg.n, &in) && in.legacy, "parse legacy 'm'");
	CHECK(sb_info_valid(cs16, &in, NULL), "accept legacy 'm' for CS 1.6");
	CHECK(!sb_info_valid(sb_find_game(240), &in, NULL), "reject legacy 'm' for CS:S");

	// UI filters
	CHECK(sb_parse_a2s_info(ok.d, ok.n, &in), "reparse ok");
	struct sb_filters fl = { .secure = 1, .not_empty = 1, .not_full = 1, .no_password = 1, .map = "LONGJUMPS" };
	CHECK(sb_info_valid(cs16, &in, &fl), "UI filters match");
	fl.empty_only = 1;
	CHECK(!sb_info_valid(cs16, &in, &fl), "empty_only rejects populated server");

	// Truncated packet must fail safely
	CHECK(!sb_parse_a2s_info(ok.d, 10, &in), "reject truncated packet");
}

static void test_css_and_tf2_validation(void)
{
	const struct sb_game *css = sb_find_game(240);
	const struct sb_game *tf2 = sb_find_game(440);
	CHECK(css != NULL && tf2 != NULL, "find CS:S and TF2");

	struct sb_info in;
	// Valid CS:S server with leading tab in hostname and 64 slots
	struct pkt_buf ok = make_info_pkt(17, "\tEUFRAG.com | BHOP | 100Tick", "bhop_eazy_v2", "cstrike",
					  "Counter-Strike: Source", 240, 20, 64, 4, 0, 1, "11345315",
					  1, 0xf1, 85568392920000001ull, "bhop,100tick,timer");
	CHECK(sb_parse_a2s_info(ok.d, ok.n, &in), "parse CS:S");
	CHECK(in.server_version == 11345315 && sb_info_valid(css, &in, NULL), "accept valid CS:S with tab");

	// CS:S redirect spoofer with EDF=0xa1 (missing SteamID bit 0x10)
	struct pkt_buf spoofer = make_info_pkt(17, "Redirect 185.143", "de_dust2", "cstrike",
					       "Counter-Strike: Source", 240, 32, 64, 0, 0, 1, "11345315",
					       1, 0xa1, 0, "dust2");
	CHECK(sb_parse_a2s_info(spoofer.d, spoofer.n, &in) && !sb_info_valid(css, &in, NULL), "reject CS:S EDF=0xa1 spoofer");

	// CS:S v34 non-Steam server (app=215 or proto=7 + edf=0x00)
	struct pkt_buf v34a = make_info_pkt(7, "[v34] Old", "de_dust2", "cstrike", "Counter-Strike: Source",
					    215, 10, 32, 0, 0, 0, "1.0.0.34", 0, 0, 0, NULL);
	struct pkt_buf v34b = make_info_pkt(7, "[v34] MIX #1", "de_dust2", "cstrike", "Counter-Strike: Source",
					    240, 10, 14, 1, 0, 0, "1.0.0.34", 0, 0, 0, NULL);
	CHECK(sb_parse_a2s_info(v34a.d, v34a.n, &in) && !sb_info_valid(css, &in, NULL), "reject CS:S v34 app=215");
	CHECK(sb_parse_a2s_info(v34b.d, v34b.n, &in) && !sb_info_valid(css, &in, NULL), "reject CS:S v34 proto=7");

	// CS:S replay-bot allowance (<= 7 allowed, >= 8 hidden when all-bot)
	struct pkt_buf b7 = make_info_pkt(17, "Flappy's Bhop", "bhop_duster", "cstrike", "Counter-Strike: Source",
					  240, 7, 32, 7, 0, 1, "11345315", 1, 0xb1, 12345ull, NULL);
	struct pkt_buf b8 = make_info_pkt(17, "DM Bot Fill", "de_dust2", "cstrike", "Counter-Strike: Source",
					  240, 8, 32, 8, 0, 1, "11345315", 1, 0xb1, 12345ull, NULL);
	CHECK(sb_parse_a2s_info(b7.d, b7.n, &in) && sb_info_valid(css, &in, NULL), "accept CS:S 7-bot all-bot replay");
	struct sb_filters f_humans = { .not_empty = 1 };
	CHECK(!sb_info_valid(css, &in, &f_humans), "CS:S not_empty hides 0-human replay server");
	CHECK(sb_parse_a2s_info(b8.d, b8.n, &in) && !sb_info_valid(css, &in, NULL), "reject CS:S 8-bot all-bot DM");

	// CS:S tag filters
	CHECK(sb_parse_a2s_info(ok.d, ok.n, &in), "reparse CS:S ok");
	struct sb_filters ft = { .tags_and = "BHOP, 100tick", .tags_nor = "dm,zombie" };
	CHECK(sb_info_valid(css, &in, &ft), "tags_and/tags_nor match");
	strncpy(ft.tags_nor, "timer", sizeof ft.tags_nor - 1);
	CHECK(!sb_info_valid(css, &in, &ft), "tags_nor excludes matching tag");

	// TF2 100-slot server with \x01 sorting prefix
	struct pkt_buf tfok = make_info_pkt(17, "\x01\x01UGC.TF | 2Fort | 100 Slots", "ctf_2fort", "tf",
					    "Team Fortress", 440, 88, 100, 0, 0, 1, "9300000",
					    1, 0xf1, 85568392920000002ull, "alltalk,nocrits");
	CHECK(sb_parse_a2s_info(tfok.d, tfok.n, &in) && sb_info_valid(tf2, &in, NULL), "accept TF2 100-slot with \\x01");
	struct pkt_buf tfbig = make_info_pkt(17, "Fake TF2", "ctf_2fort", "tf", "Team Fortress",
					     440, 101, 101, 0, 0, 1, "9300000", 1, 0xf1, 1ull, NULL);
	CHECK(sb_parse_a2s_info(tfbig.d, tfbig.n, &in) && !sb_info_valid(tf2, &in, NULL), "reject TF2 >100 slots");
	struct pkt_buf tfbot5 = make_info_pkt(17, "TF2 Bot Fill", "ctf_2fort", "tf", "Team Fortress",
					      440, 5, 24, 5, 0, 1, "9300000", 1, 0xf1, 1ull, NULL);
	CHECK(sb_parse_a2s_info(tfbot5.d, tfbot5.n, &in) && !sb_info_valid(tf2, &in, NULL), "reject TF2 5-bot all-bot");

	// Other GoldSrc (Half-Life 1, Condition Zero, DoD)
	struct pkt_buf hl1 = make_info_pkt(48, "HL1 Crossfire", "crossfire", "valve", "Half-Life",
					   70, 6, 16, 0, 0, 1, "1.1.2.2/Stdio", 1, 0x80, 0, NULL);
	CHECK(sb_parse_a2s_info(hl1.d, hl1.n, &in) && sb_info_valid(sb_find_game(70), &in, NULL), "accept HL1");
}

static void test_rotation_and_players(void)
{
	struct sb_info a = { .name = "Server A", .map = "de_dust2", .players = 10, .max_players = 32 };
	struct sb_info b = a;
	b.players = 11;
	CHECK(!sb_info_rotated(&a, &b), "player count change is not rotation");
	strcpy(b.name, "Server B");
	CHECK(sb_info_rotated(&a, &b), "hostname change is rotation");
	b = a;
	strcpy(b.map, "de_inferno");
	CHECK(sb_info_rotated(&a, &b), "map change is rotation");
	b = a;
	b.max_players = 24;
	CHECK(sb_info_rotated(&a, &b), "max_players change is rotation");

	// Contradictory empty A2S_PLAYER vs 12 claimed humans
	struct pkt_buf empty = make_player_pkt(0, NULL, NULL);
	CHECK(!sb_check_a2s_player(empty.d, empty.n, 12), "reject empty A2S_PLAYER when claiming 12 humans");

	// Real server with 3 identical-uptime spectator bots + 8 normal players
	int32_t sc1[11] = { 0, 0, 0, 12, 8, 5, 3, 1, 14, 7, 2 };
	float du1[11] = { 3600, 3600, 3600, 845, 612, 403, 255, 91, 1203, 511, 37 };
	struct pkt_buf p1 = make_player_pkt(11, sc1, du1);
	CHECK(sb_check_a2s_player(p1.d, p1.n, 11), "accept 3 identical spec bots + varied humans");

	// Real server right after map change (12 players all at ~14s)
	int32_t sc_mc[12] = { 1, 0, 2, 0, 1, 0, 0, 1, 0, 0, 1, 0 };
	float du_mc[12] = { 14.0f, 14.1f, 14.0f, 14.2f, 14.0f, 14.1f, 14.0f, 14.0f, 14.2f, 14.0f, 14.1f, 14.0f };
	struct pkt_buf pmc = make_player_pkt(12, sc_mc, du_mc);
	CHECK(sb_check_a2s_player(pmc.d, pmc.n, 12), "accept real post-map-change burst (<60s)");

	// Fabricated bot farm (12 players all at 3600s)
	float du_fake[12];
	for (int i = 0; i < 12; i++) du_fake[i] = 3600.0f;
	struct pkt_buf pfake = make_player_pkt(12, sc_mc, du_fake);
	CHECK(!sb_check_a2s_player(pfake.d, pfake.n, 12), "reject uniform 3600s fake-player list");

	// Fabricated bot farm (12 players all at 0.0s)
	float du_zero[12];
	for (int i = 0; i < 12; i++) du_zero[i] = 0.0f;
	struct pkt_buf pzero = make_player_pkt(12, sc_mc, du_zero);
	CHECK(!sb_check_a2s_player(pzero.d, pzero.n, 12), "reject uniform 0s fake-player list");

	// Impossible score in 10 seconds
	int32_t sc_imp[2] = { 999, 1 };
	float du_imp[2] = { 10.0f, 200.0f };
	struct pkt_buf pimp = make_player_pkt(2, sc_imp, du_imp);
	CHECK(!sb_check_a2s_player(pimp.d, pimp.n, 2), "reject impossible score/duration");
}

static void test_extract_addrs(void)
{
	const char *html =
		"<div data-ip='185.111.89.10:27015'>ok</div>"
		"<span>192.168.1.5:27015 10.0.0.1:27015 127.0.0.1:27015 172.16.0.9:27015</span>"
		"<span>999.1.1.1:27015 8.8.8.8:80 1.2.3.4:270150 5.9.10.11:27016</span>";
	struct sb_addr out[16];
	int n = sb_extract_addrs(html, strlen(html), out, 16);
	CHECK(n == 2, "extract exactly 2 valid public IP:ports");
	CHECK(out[0].ip == ((185u << 24) | (111u << 16) | (89u << 8) | 10u) && out[0].port == 27015, "first extracted addr");
	CHECK(out[1].ip == ((5u << 24) | (9u << 16) | (10u << 8) | 11u) && out[1].port == 27016, "second extracted addr");
}

int main(void)
{
	test_layout_and_versions();
	test_cs16_validation();
	test_css_and_tf2_validation();
	test_rotation_and_players();
	test_extract_addrs();
	if (failures) {
		fprintf(stderr, "server-browser: %d failures\n", failures);
		return 1;
	}
	puts("server-browser: ok");
	return 0;
}
