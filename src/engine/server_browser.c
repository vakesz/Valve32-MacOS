// Clean in-game Internet server browser for GoldSrc games, Counter-Strike: Source, and
// Team Fortress 2. Filters out Steam master server spam/redirect farms and, for CS 1.6 and
// CS:S (whose 10,000-slot Steam master list is ~90% saturated by fake-port farms),
// supplements Steam's surviving list with verified community tracker servers (Hungary, KZ,
// Bhop, Surf, Mix, HnS, and low-ping EU servers).
//
// Every server — from both Steam and community trackers — is verified directly from this
// machine over UDP (A2S_INFO x2 + A2S_PLAYER) before being handed to the game:
//   - Hard port-farm cutoff: >= 50 ports on one IP (keeps legit 10-30 port shared hosts)
//   - Per-game sanity: gamedir, app_id, protocol, slot cap, players <= max_players
//   - EDF fingerprint: GoldSrc requires EDF & 0x80; Source requires (EDF & 0x90) == 0x90
//   - All-bot filter: strict on GoldSrc; allows replay/SourceTV bots on CS:S (<= 7) and TF2 (<= 4)
//   - Anti-rotation: 2nd A2S_INFO 220 ms later catches redirect farms that rotate names/maps
//   - A2S_PLAYER check: drops servers whose player table contradicts A2S_INFO or is fabricated
//   - Mirror dedup: keeps at most one copy of identical (name, map) mirrors on different IPs
//
// Set VALVE32_RAW_SERVERS=1 to bypass and pass Steam's unfiltered list straight through.
#include "server_browser.h"
#ifndef TEST_SERVER_BROWSER
#include "valve32.h"
#else
#include <stdio.h>
#define LOG(...) do {} while (0)
#endif

#include <arpa/inet.h>
#include <curl/curl.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum {
	SB_MEGA_FARM_PORTS = 50,	// >= 50 ports on one IP: guaranteed fake farm
	SB_MULTI_PORT_BAN = 6,		// >= 6 ports on one IP + rotating name: ban whole IP
	SB_MULTI_PORT_RECHECK = 4,	// >= 4 ports on one IP: always run 2nd A2S_INFO
	SB_ROTATE_DELAY_MS = 220,	// gap between 1st and 2nd A2S_INFO
	SB_TIMEOUT_MS = 900,		// per-probe UDP timeout
	SB_MAX_INFLIGHT = 96,		// concurrent UDP probes
	SB_SEND_BURST = 10,		// max packets sent per 20 ms tick (~500 pps cap, gentle on routers)
	SB_DELIVER_PER_FRAME = 24,	// UI callbacks per frame so menu stays smooth
	SB_TRACKER_TTL_SEC = 600,	// cache community tracker IP lists for 10 min
	SB_STEAM_WAIT_MS = 3000,	// max wait for Steam master list before proceeding with trackers alone
	SB_STEAM_STABLE_MS = 250,	// wait for Steam master count to settle in case it arrives in chunks
	SB_MAX_CANDIDATES = 4096,
	SB_MAX_ACTIVE = 16,
	SB_NUM_CACHES = 2,
};

struct sb_addr { uint32_t ip; uint16_t port; uint16_t ip_ports; uint8_t priority; };

struct sb_game {
	uint32_t app_id;
	const char *gamedir;
	const char *default_desc;
	int32_t default_version;
	uint8_t max_slots;
	uint8_t edf_mask;		// required bits in modern 'I' A2S_INFO EDF byte
	uint8_t req_proto;		// 0 = GoldSrc (allows legacy 'm' or modern 'I'); 17 = Source
	uint8_t exact_app;		// 1 = require in->app_id == app_id (drops CS:S v34 app=215)
	uint8_t max_allbot_bots;	// hide all-bot servers when bots > this
	int8_t cache_slot;		// -1 = no community trackers
	const char *const *tracker_urls;
	int n_tracker_urls;
};

static const char *const cs16_tracker_urls[] = {
	"https://tsarvar.com/en/servers/counter-strike-1.6/country:HU",
	"https://tsarvar.com/en/servers/counter-strike-1.6/mod:kz-climbing-mod",
	"https://tsarvar.com/en/servers/counter-strike-1.6/mod:kz-climbing-mod?page=2",
	"https://tsarvar.com/en/servers/counter-strike-1.6/mod:bhop",
	"https://tsarvar.com/en/servers/counter-strike-1.6/mod:bhop?page=2",
	"https://tsarvar.com/en/servers/counter-strike-1.6/mod:mix",
	"https://tsarvar.com/en/servers/counter-strike-1.6/mod:mix?page=2",
	"https://tsarvar.com/en/servers/counter-strike-1.6/mod:hns-hide-and-seek",
	"https://tsarvar.com/en/servers/counter-strike-1.6/mod:surf",
	"https://tsarvar.com/en/servers/counter-strike-1.6/country:DE",
	"https://tsarvar.com/en/servers/counter-strike-1.6/country:PL",
	"https://tsarvar.com/en/servers/counter-strike-1.6/country:CZ",
	"https://tsarvar.com/en/servers/counter-strike-1.6/country:SK",
	"https://tsarvar.com/en/servers/counter-strike-1.6/country:RO",
	"https://tsarvar.com/en/servers/counter-strike-1.6",
};

static const char *const css_tracker_urls[] = {
	"https://tsarvar.com/en/servers/counter-strike-source/country:HU",
	"https://tsarvar.com/en/servers/counter-strike-source/mod:bhop",
	"https://tsarvar.com/en/servers/counter-strike-source/mod:bhop?page=2",
	"https://tsarvar.com/en/servers/counter-strike-source/mod:surf",
	"https://tsarvar.com/en/servers/counter-strike-source/mod:surf?page=2",
	"https://tsarvar.com/en/servers/counter-strike-source/mod:kz-climbing-mod",
	"https://tsarvar.com/en/servers/counter-strike-source/mod:mix",
	"https://tsarvar.com/en/servers/counter-strike-source/country:DE",
	"https://tsarvar.com/en/servers/counter-strike-source/country:PL",
	"https://tsarvar.com/en/servers/counter-strike-source/country:FR",
	"https://tsarvar.com/en/servers/counter-strike-source/country:GB",
	"https://tsarvar.com/en/servers/counter-strike-source/country:FI",
	"https://tsarvar.com/en/servers/counter-strike-source",
};

#define ARR_LEN(a) ((int)(sizeof(a) / sizeof(*(a))))

static const struct sb_game sb_games[] = {
	// Counter-Strike 1.6 (GoldSrc + Tsarvar)
	{ 10, "cstrike", "Counter-Strike", 1127, 32, 0x80, 0, 0, 0, 0, cs16_tracker_urls, ARR_LEN(cs16_tracker_urls) },
	// Other GoldSrc multiplayer games (Steam master filtered)
	{ 70, "valve", "Half-Life", 1122, 32, 0x80, 0, 0, 0, -1, NULL, 0 },
	{ 80, "czero", "Condition Zero", 1003, 32, 0x80, 0, 0, 0, -1, NULL, 0 },
	{ 30, "dod", "Day of Defeat", 1122, 32, 0x80, 0, 0, 0, -1, NULL, 0 },
	{ 20, "tfc", "Team Fortress Classic", 1122, 32, 0x80, 0, 0, 0, -1, NULL, 0 },
	{ 40, "dmc", "Deathmatch Classic", 1122, 32, 0x80, 0, 0, 0, -1, NULL, 0 },
	{ 50, "gearbox", "Opposing Force", 1122, 32, 0x80, 0, 0, 0, -1, NULL, 0 },
	{ 60, "ricochet", "Ricochet", 1122, 32, 0x80, 0, 0, 0, -1, NULL, 0 },
	// Counter-Strike: Source (Source + Tsarvar, allows up to 7 replay/SourceTV/automix bots)
	{ 240, "cstrike", "Counter-Strike: Source", 0, 64, 0x90, 17, 1, 7, 1, css_tracker_urls, ARR_LEN(css_tracker_urls) },
	// Team Fortress 2 (light Steam-only filter, up to 100 slots, allows up to 4 replay/SourceTV bots)
	{ 440, "tf", "Team Fortress", 0, 100, 0x90, 17, 1, 4, -1, NULL, 0 },
};

static const struct sb_game *sb_find_game(uint32_t app_id)
{
	for (int i = 0; i < ARR_LEN(sb_games); i++)
		if (sb_games[i].app_id == app_id) return &sb_games[i];
	return NULL;
}

struct sb_info {
	char name[64];
	char map[32];
	char folder[32];
	char desc[64];
	char tags[128];
	char version[32];
	uint64_t steam_id;
	int32_t server_version;
	uint16_t app_id;
	uint8_t protocol;
	uint8_t players, max_players, bots;
	uint8_t password, secure;
	uint8_t edf;
	uint8_t legacy;		// 1 if legacy 'm' GoldSrc reply (no EDF byte)
};

struct sb_filters {
	int secure;
	int not_empty;		// Steam key "empty"="1" means has players!
	int empty_only;		// Steam key "noplayers"="1"
	int not_full;		// Steam key "full"="1" or "notfull"="1"
	int no_password;
	char map[64];
	char tags_and[128];
	char tags_nor[128];
};

// ---- A2S packet parsing (pure functions, unit-tested directly) -------------------------------

static int read_cstr(const uint8_t *buf, size_t len, size_t *pos, char *out, size_t out_cap)
{
	size_t p = *pos;
	if (p >= len) return 0;
	const uint8_t *z = memchr(buf + p, 0, len - p);
	if (!z) return 0;
	size_t slen = (size_t)(z - (buf + p));
	if (out && out_cap) {
		size_t cp = slen < out_cap - 1 ? slen : out_cap - 1;
		memcpy(out, buf + p, cp);
		out[cp] = 0;
	}
	*pos = p + slen + 1;
	return 1;
}

// Parse A2S_INFO version string to integer m_nServerVersion:
//   "11345315" -> 11345315, "1.1.2.7/Stdio" -> 1127
static int32_t sb_parse_version(const char *s)
{
	if (!s || !*s) return 0;
	int64_t v = 0;
	int digits = 0;
	for (const char *p = s; *p && *p != '/'; p++) {
		if (*p >= '0' && *p <= '9') {
			if (digits < 9) v = v * 10 + (*p - '0');
			digits++;
		} else if (*p != '.') {
			break;
		}
	}
	return digits ? (int32_t)v : 0;
}

// Server names on CS:S legitimately use '\t' and on TF2 legitimately use '\x01' for sorting;
// only reject newline injection in names. Map names must never contain control characters.
static int has_newlines(const char *s)
{
	for (const unsigned char *p = (const unsigned char *)s; *p; p++)
		if (*p == '\r' || *p == '\n') return 1;
	return 0;
}

static int has_control_chars(const char *s)
{
	for (const unsigned char *p = (const unsigned char *)s; *p; p++)
		if (*p < 0x20 || *p == 0x7f) return 1;
	return 0;
}

// Check comma-separated tag list against server tags (case-insensitive substring match, like Steam).
static int tags_match(const char *server_tags, const char *list, int want_all)
{
	const char *p = list;
	while (*p) {
		while (*p == ',' || *p == ' ') p++;
		if (!*p) break;
		const char *e = p;
		while (*e && *e != ',') e++;
		size_t len = (size_t)(e - p);
		while (len > 0 && p[len - 1] == ' ') len--;
		if (len > 0) {
			char tok[64];
			size_t cp = len < sizeof tok - 1 ? len : sizeof tok - 1;
			memcpy(tok, p, cp);
			tok[cp] = 0;
			int hit = strcasestr(server_tags, tok) != NULL;
			if (want_all && !hit) return 0;
			if (!want_all && hit) return 0;
		}
		p = *e ? e + 1 : e;
	}
	return 1;
}

// Parse an A2S_INFO response ('I' 0x49 or legacy GoldSrc 'm' 0x6d). Returns 1 on valid parse.
static int sb_parse_a2s_info(const uint8_t *buf, size_t len, struct sb_info *out)
{
	memset(out, 0, sizeof *out);
	if (len < 6 || buf[0] != 0xff || buf[1] != 0xff || buf[2] != 0xff || buf[3] != 0xff) return 0;
	if (buf[4] == 0x49) {		// modern Source/GoldSrc A2S_INFO ('I')
		out->protocol = buf[5];
		size_t pos = 6;
		if (!read_cstr(buf, len, &pos, out->name, sizeof out->name)) return 0;
		if (!read_cstr(buf, len, &pos, out->map, sizeof out->map)) return 0;
		if (!read_cstr(buf, len, &pos, out->folder, sizeof out->folder)) return 0;
		if (!read_cstr(buf, len, &pos, out->desc, sizeof out->desc)) return 0;
		if (pos + 9 > len) return 0;
		out->app_id = (uint16_t)(buf[pos] | ((uint16_t)buf[pos + 1] << 8));
		pos += 2;
		out->players = buf[pos++];
		out->max_players = buf[pos++];
		out->bots = buf[pos++];
		pos += 2;		// server_type, environment
		out->password = buf[pos++] != 0;
		out->secure = buf[pos++] != 0;
		if (!read_cstr(buf, len, &pos, out->version, sizeof out->version)) return 0;
		out->server_version = sb_parse_version(out->version);
		if (pos < len) {
			uint8_t edf = buf[pos++];
			out->edf = edf;
			if (edf & 0x80) { if (pos + 2 > len) return 0; pos += 2; }
			if (edf & 0x10) {
				if (pos + 8 > len) return 0;
				memcpy(&out->steam_id, buf + pos, 8);
				pos += 8;
			}
			if (edf & 0x40) {
				if (pos + 2 > len) return 0;
				pos += 2;
				if (!read_cstr(buf, len, &pos, NULL, 0)) return 0;
			}
			if (edf & 0x20) {
				if (!read_cstr(buf, len, &pos, out->tags, sizeof out->tags)) return 0;
			}
		}
		return 1;
	}
	if (buf[4] == 0x6d) {		// legacy GoldSrc ('m')
		out->legacy = 1;
		size_t pos = 5;
		if (!read_cstr(buf, len, &pos, NULL, 0)) return 0;	// address
		if (!read_cstr(buf, len, &pos, out->name, sizeof out->name)) return 0;
		if (!read_cstr(buf, len, &pos, out->map, sizeof out->map)) return 0;
		if (!read_cstr(buf, len, &pos, out->folder, sizeof out->folder)) return 0;
		if (!read_cstr(buf, len, &pos, out->desc, sizeof out->desc)) return 0;
		if (pos + 7 > len) return 0;
		out->players = buf[pos++];
		out->max_players = buf[pos++];
		out->protocol = buf[pos++];
		pos += 2;		// type, env
		out->password = buf[pos++] != 0;
		uint8_t is_mod = buf[pos++];
		if (is_mod) {
			if (!read_cstr(buf, len, &pos, NULL, 0)) return 0;
			if (!read_cstr(buf, len, &pos, NULL, 0)) return 0;
			if (pos + 11 > len) return 0;
			pos += 11;
		}
		if (pos + 2 <= len) {
			out->secure = buf[pos++] != 0;
			out->bots = buf[pos++];
		}
		return 1;
	}
	return 0;
}

// Validate a parsed A2S_INFO against per-game anti-spam rules and user UI filters.
static int sb_info_valid(const struct sb_game *g, const struct sb_info *in, const struct sb_filters *f)
{
	if (!g) return 0;
	if (strcasecmp(in->folder, g->gamedir) != 0) return 0;
	if (g->exact_app) {
		if (in->app_id != g->app_id) return 0;
	} else {
		if (in->app_id != 0 && in->app_id != g->app_id) return 0;
	}
	if (g->req_proto && (in->legacy || in->protocol != g->req_proto)) return 0;
	if (in->max_players < 2 || in->max_players > g->max_slots) return 0;
	if (in->players > in->max_players) return 0;
	// Hide all-bot servers above the game's replay/SourceTV bot allowance.
	if (in->players > 0 && in->bots >= in->players && in->bots > g->max_allbot_bots) return 0;
	// Real HLDS/ReHLDS sets EDF & 0x80; real Source srcds sets (EDF & 0x90) == 0x90.
	// Hand-written A2S spoofers omit EDF (0x00) or omit SteamID (CS:S 0xa1).
	if (!in->legacy && (in->edf & g->edf_mask) != g->edf_mask) return 0;
	if (!in->name[0] || !in->map[0]) return 0;
	if (has_newlines(in->name) || has_control_chars(in->map)) return 0;
	if (f) {
		if (f->secure && !in->secure) return 0;
		if (f->not_empty && in->players <= in->bots) return 0;
		if (f->empty_only && in->players > in->bots) return 0;
		if (f->not_full && in->players >= in->max_players) return 0;
		if (f->no_password && in->password) return 0;
		if (f->map[0] && !strcasestr(in->map, f->map)) return 0;
		if (f->tags_and[0] && !tags_match(in->tags, f->tags_and, 1)) return 0;
		if (f->tags_nor[0] && !tags_match(in->tags, f->tags_nor, 0)) return 0;
	}
	return 1;
}

// Check if a second A2S_INFO reply rotated hostname, map, or max_players (redirect farm).
static int sb_info_rotated(const struct sb_info *a, const struct sb_info *b)
{
	return a->max_players != b->max_players || strcmp(a->name, b->name) != 0 || strcasecmp(a->map, b->map) != 0;
}

// Parse A2S_PLAYER ('D' 0x44) and check for fabricated / contradictory player lists.
// Returns 1 if legitimate, 0 if clearly fake/lying.
static int sb_check_a2s_player(const uint8_t *buf, size_t len, int claimed_humans)
{
	if (len < 6 || buf[0] != 0xff || buf[1] != 0xff || buf[2] != 0xff || buf[3] != 0xff || buf[4] != 0x44)
		return 1;	// not an A2S_PLAYER response; don't false-positive
	int count = buf[5];
	if (count == 0 && claimed_humans >= 5) return 0;
	size_t pos = 6;
	float durs[128];
	int nd = 0;
	for (int i = 0; i < count && pos < len; i++) {
		pos++;		// chunk index
		if (!read_cstr(buf, len, &pos, NULL, 0)) break;
		if (pos + 8 > len) break;
		int32_t score;
		float dur;
		memcpy(&score, buf + pos, 4);
		memcpy(&dur, buf + pos + 4, 4);
		pos += 8;
		if (isnan(dur) || isinf(dur) || dur < -1.0f) return 0;
		if (score > 500 && dur < 900.0f) return 0;
		if (nd < 128) durs[nd++] = dur;
	}
	// Real servers often have 1-3 permanent spectator/replay bots with identical uptime,
	// and right after a map change real players all have small uptimes (< 60 s).
	// Flag only when >= 10 entries share an identical duration (within 0.5 s) that is either
	// >= 60 s or stuck at 0 s (classic fake-player script signature).
	if (nd >= 10) {
		for (int i = 0; i < nd; i++) {
			if (durs[i] > 0.5f && durs[i] < 60.0f) continue;
			int same = 0;
			for (int j = 0; j < nd; j++)
				if (fabsf(durs[j] - durs[i]) <= 0.5f) same++;
			if (same * 100 >= nd * 90) return 0;
		}
	}
	return 1;
}

// Parse IPv4:PORT occurrences out of HTML/text (used for community server tracker pages).
static int sb_extract_addrs(const char *text, size_t len, struct sb_addr *out, int max_out)
{
	int n = 0;
	size_t i = 0;
	while (i < len && n < max_out) {
		if (!isdigit((unsigned char)text[i])) { i++; continue; }
		if (i > 0 && (isdigit((unsigned char)text[i - 1]) || text[i - 1] == '.')) { i++; continue; }
		size_t p = i;
		unsigned oct[4];
		int ok = 1;
		for (int k = 0; k < 4; k++) {
			unsigned v = 0;
			int d = 0;
			while (p < len && isdigit((unsigned char)text[p]) && d < 3) {
				v = v * 10 + (unsigned)(text[p++] - '0');
				d++;
			}
			if (!d || v > 255) { ok = 0; break; }
			oct[k] = v;
			if (k < 3) {
				if (p >= len || text[p] != '.') { ok = 0; break; }
				p++;
			}
		}
		if (!ok || p >= len || text[p] != ':') { i++; continue; }
		p++;
		unsigned port = 0;
		int pd = 0;
		while (p < len && isdigit((unsigned char)text[p]) && pd < 5) {
			port = port * 10 + (unsigned)(text[p++] - '0');
			pd++;
		}
		if (pd < 4 || port < 1024 || port > 65535 || (p < len && isdigit((unsigned char)text[p]))) {
			i = p;
			continue;
		}
		// Skip loopback / RFC1918 / invalid first octets.
		if (oct[0] == 0 || oct[0] == 10 || oct[0] == 127 || oct[0] >= 224 ||
		    (oct[0] == 192 && oct[1] == 168) || (oct[0] == 172 && oct[1] >= 16 && oct[1] <= 31)) {
			i = p;
			continue;
		}
		uint32_t ip = (oct[0] << 24) | (oct[1] << 16) | (oct[2] << 8) | oct[3];
		out[n++] = (struct sb_addr){ .ip = ip, .port = (uint16_t)port, .ip_ports = 1, .priority = 1 };
		i = p;
	}
	return n;
}

#ifndef TEST_SERVER_BROWSER

static uint64_t sb_now_ms(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000ull; }

// ---- Community tracker fetching (libcurl, cached 10 minutes per game) ------------------------

struct curl_buf { char *data; size_t len, cap; _Atomic int *cancel; };
static size_t curl_write(char *ptr, size_t size, size_t nmemb, void *ud)
{
	struct curl_buf *b = ud;
	size_t n = size * nmemb;
	if (b->len + n > 512 * 1024) return 0;	// cap page at 512 KB
	if (b->len + n + 1 > b->cap) {
		size_t ncap = b->cap ? b->cap * 2 : 65536;
		while (ncap < b->len + n + 1) ncap *= 2;
		char *nd = realloc(b->data, ncap);
		if (!nd) return 0;
		b->data = nd;
		b->cap = ncap;
	}
	memcpy(b->data + b->len, ptr, n);
	b->len += n;
	b->data[b->len] = 0;
	return n;
}
static int curl_progress(void *ud, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
	(void)a; (void)b; (void)c; (void)d;
	_Atomic int *cancel = ud;
	return cancel && atomic_load(cancel) ? 1 : 0;
}

static pthread_mutex_t tracker_lk = PTHREAD_MUTEX_INITIALIZER;
static struct {
	struct sb_addr *addrs;
	int n;
	uint64_t at;
} tracker_caches[SB_NUM_CACHES];

static int fetch_tracker_list(const struct sb_game *g, struct sb_addr *out, int max_out, _Atomic int *cancel)
{
	if (!g || g->cache_slot < 0 || g->cache_slot >= SB_NUM_CACHES || !g->tracker_urls || g->n_tracker_urls <= 0)
		return 0;

	int slot = g->cache_slot;
	pthread_mutex_lock(&tracker_lk);
	uint64_t now = sb_now_ms();
	if (tracker_caches[slot].addrs && tracker_caches[slot].n > 0 &&
	    now - tracker_caches[slot].at < (uint64_t)SB_TRACKER_TTL_SEC * 1000ull) {
		int cp = tracker_caches[slot].n < max_out ? tracker_caches[slot].n : max_out;
		memcpy(out, tracker_caches[slot].addrs, (size_t)cp * sizeof *out);
		pthread_mutex_unlock(&tracker_lk);
		return cp;
	}
	pthread_mutex_unlock(&tracker_lk);

	int nurls = g->n_tracker_urls;
	CURLM *multi = curl_multi_init();
	if (!multi) return 0;
	CURL **handles = calloc((size_t)nurls, sizeof *handles);
	struct curl_buf *bufs = calloc((size_t)nurls, sizeof *bufs);
	if (!handles || !bufs) {
		free(handles);
		free(bufs);
		curl_multi_cleanup(multi);
		return 0;
	}

	for (int i = 0; i < nurls; i++) {
		CURL *e = curl_easy_init();
		if (!e) continue;
		bufs[i].cancel = cancel;
		curl_easy_setopt(e, CURLOPT_URL, g->tracker_urls[i]);
		curl_easy_setopt(e, CURLOPT_USERAGENT, "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7)");
		curl_easy_setopt(e, CURLOPT_FOLLOWLOCATION, 1L);
		curl_easy_setopt(e, CURLOPT_MAXREDIRS, 3L);
		curl_easy_setopt(e, CURLOPT_CONNECTTIMEOUT_MS, 2500L);
		curl_easy_setopt(e, CURLOPT_TIMEOUT_MS, 4500L);
		curl_easy_setopt(e, CURLOPT_NOSIGNAL, 1L);
		curl_easy_setopt(e, CURLOPT_ACCEPT_ENCODING, "");
		curl_easy_setopt(e, CURLOPT_WRITEFUNCTION, curl_write);
		curl_easy_setopt(e, CURLOPT_WRITEDATA, &bufs[i]);
		curl_easy_setopt(e, CURLOPT_NOPROGRESS, 0L);
		curl_easy_setopt(e, CURLOPT_XFERINFOFUNCTION, curl_progress);
		curl_easy_setopt(e, CURLOPT_XFERINFODATA, cancel);
		curl_multi_add_handle(multi, e);
		handles[i] = e;
	}

	int running = 1;
	while (running && !(cancel && atomic_load(cancel))) {
		curl_multi_perform(multi, &running);
		if (running) curl_multi_poll(multi, NULL, 0, 50, NULL);
	}

	int got = 0;
	for (int i = 0; i < nurls; i++) {
		if (handles[i]) {
			long code = 0;
			curl_easy_getinfo(handles[i], CURLINFO_RESPONSE_CODE, &code);
			if (code == 200 && bufs[i].data && bufs[i].len > 0 && got < max_out)
				got += sb_extract_addrs(bufs[i].data, bufs[i].len, out + got, max_out - got);
			curl_multi_remove_handle(multi, handles[i]);
			curl_easy_cleanup(handles[i]);
		}
		free(bufs[i].data);
	}
	free(handles);
	free(bufs);
	curl_multi_cleanup(multi);

	if (got > 0 && !(cancel && atomic_load(cancel))) {
		pthread_mutex_lock(&tracker_lk);
		free(tracker_caches[slot].addrs);
		tracker_caches[slot].addrs = malloc((size_t)got * sizeof *out);
		if (tracker_caches[slot].addrs) {
			memcpy(tracker_caches[slot].addrs, out, (size_t)got * sizeof *out);
			tracker_caches[slot].n = got;
			tracker_caches[slot].at = sb_now_ms();
		}
		pthread_mutex_unlock(&tracker_lk);
	}
	LOG("server_browser: app %u fetched %d tracker addresses\n", g->app_id, got);
	return got;
}

// ---- Virtual HServerListRequest & background UDP A2S verifier --------------------------------

struct sb_request {
	const struct sb_game *game;
	void *steam_mms;
	void *steam_req_fn;
	void *steam_req;		// real Steam master request (harvested then cancelled on main thread)
	uint64_t steam_started_ms;
	int steam_last_total;
	uint64_t steam_stable_ms;
	void *resp_proxy;
	sb_responded_fn on_responded;
	sb_complete_fn on_complete;
	struct sb_filters filters;

	pthread_mutex_t lk;
	pthread_cond_t steam_ready_cv;
	struct sb_addr *steam_addrs;
	int steam_n;
	int steam_done;			// set by main thread once Steam list harvested or timed out

	struct sb_gsi *servers;
	int count, cap;
	int delivered;
	int complete_sent;

	_Atomic int refreshing;
	_Atomic int cancelled;
	_Atomic int released;
	_Atomic int refs;		// 1 for main/active table, +1 while worker thread runs
};

static pthread_mutex_t active_lk = PTHREAD_MUTEX_INITIALIZER;
static struct sb_request *active_reqs[SB_MAX_ACTIVE];
static _Atomic int active_count;

static void req_unref(struct sb_request *r)
{
	if (atomic_fetch_sub(&r->refs, 1) == 1) {
		free(r->steam_addrs);
		free(r->servers);
		pthread_cond_destroy(&r->steam_ready_cv);
		pthread_mutex_destroy(&r->lk);
		free(r);
	}
}

static void noop_resp(void *a, void *b, int c) { (void)a; (void)b; (void)c; }
static void *dummy_vtbl[3] = { (void *)noop_resp, (void *)noop_resp, (void *)noop_resp };
static void *dummy_resp_obj = dummy_vtbl;

static void cancel_steam_req_on_main(struct sb_request *r)
{
	if (!r->steam_req || !r->steam_mms) return;
	void **mv = *(void ***)r->steam_mms;
	((void (*)(void *, void *))mv[8])(r->steam_mms, r->steam_req);	// CancelQuery
	((void (*)(void *, void *))mv[6])(r->steam_mms, r->steam_req);	// ReleaseRequest
	r->steam_req = NULL;
}

// Fast open-addressed hash helpers for IP counting, dedup, and IP banning.
struct ip_slot { uint32_t ip; uint32_t count; };
static void ip_table_inc(struct ip_slot *tab, uint32_t mask, uint32_t ip)
{
	uint32_t h = (ip * 2654435761u) & mask;
	while (tab[h].ip && tab[h].ip != ip) h = (h + 1) & mask;
	tab[h].ip = ip;
	tab[h].count++;
}
static uint32_t ip_table_get(const struct ip_slot *tab, uint32_t mask, uint32_t ip)
{
	uint32_t h = (ip * 2654435761u) & mask;
	while (tab[h].ip && tab[h].ip != ip) h = (h + 1) & mask;
	return tab[h].ip == ip ? tab[h].count : 0;
}

static int addr_seen(uint64_t *tab, uint32_t mask, uint32_t ip, uint16_t port)
{
	uint64_t key = ((uint64_t)ip << 16) | port | (1ull << 48);
	uint32_t h = (uint32_t)((key ^ (key >> 23)) * 0x9e3779b1u) & mask;
	while (tab[h] && tab[h] != key) h = (h + 1) & mask;
	if (tab[h] == key) return 1;
	tab[h] = key;
	return 0;
}

// Mirror-redirect dedup hash on (name, map) for populated servers.
static uint64_t name_map_hash(const char *name, const char *map)
{
	uint64_t h = 14695981039346656037ull;
	for (const unsigned char *p = (const unsigned char *)name; *p; p++) h = (h ^ *p) * 1099511628211ull;
	h = (h ^ 0xff) * 1099511628211ull;
	for (const unsigned char *p = (const unsigned char *)map; *p; p++) h = (h ^ (unsigned char)tolower(*p)) * 1099511628211ull;
	return h ? h : 1;
}

// Harvest raw IP:port entries from Steam's master list on the main thread, dropping >= 50-port mega-farms.
static void harvest_steam_on_main(struct sb_request *r)
{
	if (!r->steam_req) return;
	void **mv = *(void ***)r->steam_mms;
	int total = ((int (*)(void *, void *))mv[11])(r->steam_mms, r->steam_req);	// GetServerCount
	uint64_t now = sb_now_ms();
	uint64_t elapsed = now - r->steam_started_ms;
	if (total <= 0) {
		if (elapsed < SB_STEAM_WAIT_MS) return;
	} else {
		if (total != r->steam_last_total) {
			r->steam_last_total = total;
			r->steam_stable_ms = now;
		}
		if (now - r->steam_stable_ms < SB_STEAM_STABLE_MS && elapsed < SB_STEAM_WAIT_MS) return;
	}

	struct sb_addr *list = NULL;
	int kept = 0;
	if (total > 0) {
		enum { TSIZE = 8192, TMASK = TSIZE - 1 };
		struct ip_slot *counts = calloc(TSIZE, sizeof *counts);
		uint32_t *raw_ip = malloc((size_t)total * sizeof *raw_ip);
		uint16_t *raw_port = malloc((size_t)total * sizeof *raw_port);
		int raw_n = 0;
		for (int i = 0; i < total; i++) {
			const struct sb_gsi *s = ((const struct sb_gsi *(*)(void *, void *, int))mv[7])(r->steam_mms, r->steam_req, i);
			if (!s || !s->ip || !s->conn_port) continue;
			raw_ip[raw_n] = s->ip;
			raw_port[raw_n] = s->conn_port;
			raw_n++;
			ip_table_inc(counts, TMASK, s->ip);
		}
		list = malloc((size_t)(raw_n + 1) * sizeof *list);
		for (int i = 0; i < raw_n; i++) {
			uint32_t c = ip_table_get(counts, TMASK, raw_ip[i]);
			if (c >= SB_MEGA_FARM_PORTS) continue;
			list[kept++] = (struct sb_addr){
				.ip = raw_ip[i], .port = raw_port[i],
				.ip_ports = (uint16_t)(c > 65535 ? 65535 : c),
				.priority = (uint8_t)(c <= 4 ? 1 : 0),
			};
		}
		LOG("server_browser: app %u Steam master gave %d entries, kept %d after >=%d-port farm filter\n",
		    r->game->app_id, raw_n, kept, SB_MEGA_FARM_PORTS);
		free(counts);
		free(raw_ip);
		free(raw_port);
	}
	cancel_steam_req_on_main(r);

	pthread_mutex_lock(&r->lk);
	r->steam_addrs = list;
	r->steam_n = kept;
	r->steam_done = 1;
	pthread_cond_signal(&r->steam_ready_cv);
	pthread_mutex_unlock(&r->lk);
}

// Per-candidate UDP state machine
enum probe_state { ST_INFO1, ST_INFO2_DELAY, ST_INFO2, ST_PLAYER };
struct probe_slot {
	int active;
	enum probe_state st;
	struct sb_addr addr;
	uint64_t t_sent;
	uint64_t t_due;		// for ST_INFO2_DELAY
	int rtt_ms;
	int got_challenge;
	struct sb_info info1;
};

static const uint8_t a2s_info_pkt[] = "\xff\xff\xff\xffTSource Engine Query";	// includes trailing NUL (25 bytes)
static const uint8_t a2s_player_pkt[9] = { 0xff, 0xff, 0xff, 0xff, 'U', 0xff, 0xff, 0xff, 0xff };

static void send_udp(int fd, uint32_t ip_host, uint16_t port_host, const void *pkt, size_t len)
{
	struct sockaddr_in sa = {
		.sin_family = AF_INET,
		.sin_port = htons(port_host),
		.sin_addr.s_addr = htonl(ip_host),
	};
	(void)sendto(fd, pkt, len, 0, (const struct sockaddr *)&sa, sizeof sa);
}

static void add_verified_server(struct sb_request *r, const struct sb_addr *addr, const struct sb_info *in, int rtt_ms)
{
	struct sb_gsi g;
	memset(&g, 0, sizeof g);
	g.conn_port = addr->port;
	g.query_port = addr->port;
	g.ip = addr->ip;
	g.ping = rtt_ms > 0 ? rtt_ms : 1;
	g.had_response = 1;
	strncpy(g.game_dir, in->folder, sizeof g.game_dir - 1);
	strncpy(g.map, in->map, sizeof g.map - 1);
	strncpy(g.game_desc, in->desc[0] ? in->desc : r->game->default_desc, sizeof g.game_desc - 1);
	g.app_id = (int32_t)r->game->app_id;
	g.players = in->players;
	g.max_players = in->max_players;
	g.bot_players = in->bots;
	g.password = in->password;
	g.secure = in->secure;
	g.server_version = in->server_version ? in->server_version : r->game->default_version;
	strncpy(g.server_name, in->name, sizeof g.server_name - 1);
	strncpy(g.game_tags, in->tags, sizeof g.game_tags - 1);
	g.steam_id = in->steam_id;

	pthread_mutex_lock(&r->lk);
	if (r->count == r->cap) {
		int ncap = r->cap ? r->cap * 2 : 256;
		struct sb_gsi *ns = realloc(r->servers, (size_t)ncap * sizeof *ns);
		if (!ns) { pthread_mutex_unlock(&r->lk); return; }
		r->servers = ns;
		r->cap = ncap;
	}
	r->servers[r->count++] = g;
	pthread_mutex_unlock(&r->lk);
}

static void *worker_main(void *arg)
{
	pthread_setname_np("valve32.servers");
	struct sb_request *r = arg;

	// 1. Fetch community trackers in parallel while main thread harvests Steam's master list.
	struct sb_addr *tlist = NULL;
	int tn = 0;
	if (r->game->n_tracker_urls > 0) {
		tlist = malloc(1500 * sizeof *tlist);
		if (tlist) tn = fetch_tracker_list(r->game, tlist, 1500, &r->cancelled);
	}

	// 2. Wait briefly for Steam master harvest on main thread (already started when request began).
	pthread_mutex_lock(&r->lk);
	while (!r->steam_done && !atomic_load(&r->cancelled)) {
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_nsec += 100000000L;
		if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
		pthread_cond_timedwait(&r->steam_ready_cv, &r->lk, &ts);
	}
	pthread_mutex_unlock(&r->lk);
	if (atomic_load(&r->cancelled)) { free(tlist); goto done; }

	// 3. Merge & deduplicate candidates: community trackers first, then low-port Steam, then multi-port Steam.
	struct sb_addr *cands = malloc(SB_MAX_CANDIDATES * sizeof *cands);
	enum { SMASK = 16383 };
	uint64_t *seen = calloc(SMASK + 1, sizeof *seen);
	int nc = 0;
	if (cands && seen) {
		for (int i = 0; i < tn && nc < SB_MAX_CANDIDATES; i++)
			if (!addr_seen(seen, SMASK, tlist[i].ip, tlist[i].port)) cands[nc++] = tlist[i];
		for (int pass = 0; pass < 2; pass++) {
			for (int i = 0; i < r->steam_n && nc < SB_MAX_CANDIDATES; i++) {
				int hi = r->steam_addrs[i].priority != 0;
				if ((pass == 0) != hi) continue;
				if (!addr_seen(seen, SMASK, r->steam_addrs[i].ip, r->steam_addrs[i].port))
					cands[nc++] = r->steam_addrs[i];
			}
		}
	}
	free(tlist);
	free(seen);
	if (!cands || nc == 0) { free(cands); goto done; }

	// 4. Parallel non-blocking UDP A2S verifier.
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) { free(cands); goto done; }
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	int rbuf = 512 * 1024;
	setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rbuf, sizeof rbuf);

	struct probe_slot slots[SB_MAX_INFLIGHT];
	memset(slots, 0, sizeof slots);
	enum { BMASK = 1023, MMASK = 4095 };
	struct ip_slot *banned_ips = calloc(BMASK + 1, sizeof *banned_ips);
	struct { uint64_t hash; uint32_t ip; } *mirrors = calloc(MMASK + 1, sizeof *mirrors);

	int next_cand = 0, inflight = 0, accepted = 0, dropped_rot = 0, dropped_invalid = 0;
	while (!atomic_load(&r->cancelled) && (next_cand < nc || inflight > 0)) {
		uint64_t now = sb_now_ms();

		// Launch new probes (rate-limited per tick) and fire delayed 2nd A2S_INFO probes.
		int sent_this_tick = 0;
		for (int i = 0; i < SB_MAX_INFLIGHT && sent_this_tick < SB_SEND_BURST; i++) {
			if (slots[i].active && slots[i].st == ST_INFO2_DELAY && now >= slots[i].t_due) {
				if (ip_table_get(banned_ips, BMASK, slots[i].addr.ip)) {
					slots[i].active = 0;
					inflight--;
					continue;
				}
				slots[i].st = ST_INFO2;
				slots[i].t_sent = now;
				slots[i].got_challenge = 0;
				send_udp(fd, slots[i].addr.ip, slots[i].addr.port, a2s_info_pkt, sizeof a2s_info_pkt);
				sent_this_tick++;
			}
		}
		while (next_cand < nc && inflight < SB_MAX_INFLIGHT && sent_this_tick < SB_SEND_BURST) {
			struct sb_addr a = cands[next_cand++];
			if (ip_table_get(banned_ips, BMASK, a.ip)) continue;
			int idx = -1;
			for (int i = 0; i < SB_MAX_INFLIGHT; i++) if (!slots[i].active) { idx = i; break; }
			if (idx < 0) break;
			slots[idx] = (struct probe_slot){
				.active = 1, .st = ST_INFO1, .addr = a, .t_sent = now,
			};
			inflight++;
			send_udp(fd, a.ip, a.port, a2s_info_pkt, sizeof a2s_info_pkt);
			sent_this_tick++;
		}

		// Wait up to 20 ms for incoming UDP replies.
		struct pollfd pfd = { .fd = fd, .events = POLLIN };
		if (poll(&pfd, 1, 20) > 0 && (pfd.revents & POLLIN)) {
			uint8_t pkt[2048];
			for (;;) {
				struct sockaddr_in from;
				socklen_t from_len = sizeof from;
				ssize_t n = recvfrom(fd, pkt, sizeof pkt, 0, (struct sockaddr *)&from, &from_len);
				if (n < 5) {
					if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
					if (n < 0) break;
					continue;
				}
				uint32_t fip = ntohl(from.sin_addr.s_addr);
				uint16_t fport = ntohs(from.sin_port);
				int idx = -1;
				for (int i = 0; i < SB_MAX_INFLIGHT; i++)
					if (slots[i].active && slots[i].addr.ip == fip && slots[i].addr.port == fport) { idx = i; break; }
				if (idx < 0) continue;

				struct probe_slot *sl = &slots[idx];
				uint64_t rnow = sb_now_ms();

				// Challenge response ('A' 0x41)
				if (n >= 9 && pkt[0] == 0xff && pkt[1] == 0xff && pkt[2] == 0xff && pkt[3] == 0xff && pkt[4] == 0x41) {
					if (sl->got_challenge) continue;
					sl->got_challenge = 1;
					sl->t_sent = rnow;
					if (sl->st == ST_INFO1 || sl->st == ST_INFO2) {
						uint8_t q[sizeof a2s_info_pkt + 4];
						memcpy(q, a2s_info_pkt, sizeof a2s_info_pkt);
						memcpy(q + sizeof a2s_info_pkt, pkt + 5, 4);
						send_udp(fd, fip, fport, q, sizeof q);
					} else if (sl->st == ST_PLAYER) {
						uint8_t q[9] = { 0xff, 0xff, 0xff, 0xff, 'U' };
						memcpy(q + 5, pkt + 5, 4);
						send_udp(fd, fip, fport, q, sizeof q);
					}
					continue;
				}

				if (sl->st == ST_INFO1) {
					struct sb_info in;
					if (!sb_parse_a2s_info(pkt, (size_t)n, &in) || !sb_info_valid(r->game, &in, &r->filters)) {
						dropped_invalid++;
						sl->active = 0;
						inflight--;
						continue;
					}
					sl->rtt_ms = (int)(rnow - sl->t_sent);
					sl->info1 = in;
					if (in.players == 0 && sl->addr.ip_ports < SB_MULTI_PORT_RECHECK) {
						add_verified_server(r, &sl->addr, &in, sl->rtt_ms);
						accepted++;
						sl->active = 0;
						inflight--;
					} else {
						sl->st = ST_INFO2_DELAY;
						sl->t_due = rnow + SB_ROTATE_DELAY_MS;
					}
				} else if (sl->st == ST_INFO2) {
					struct sb_info in2;
					if (!sb_parse_a2s_info(pkt, (size_t)n, &in2) || sb_info_rotated(&sl->info1, &in2)) {
						dropped_rot++;
						if (sl->addr.ip_ports >= SB_MULTI_PORT_BAN)
							ip_table_inc(banned_ips, BMASK, sl->addr.ip);
						sl->active = 0;
						inflight--;
						continue;
					}
					// Mirror-redirect dedup: identical (name, map) on a different IP for populated servers.
					int dup_mirror = 0;
					if (in2.players >= 12) {
						uint64_t mh = name_map_hash(in2.name, in2.map);
						uint32_t h = (uint32_t)(mh & MMASK);
						while (mirrors[h].hash && mirrors[h].hash != mh) h = (h + 1) & MMASK;
						if (mirrors[h].hash == mh && mirrors[h].ip != sl->addr.ip) dup_mirror = 1;
						else if (!mirrors[h].hash) { mirrors[h].hash = mh; mirrors[h].ip = sl->addr.ip; }
					}
					if (dup_mirror) {
						sl->active = 0;
						inflight--;
						continue;
					}
					int humans = (int)in2.players - (int)in2.bots;
					if (humans >= 4) {
						sl->info1 = in2;
						sl->st = ST_PLAYER;
						sl->t_sent = rnow;
						sl->got_challenge = 0;
						send_udp(fd, fip, fport, a2s_player_pkt, sizeof a2s_player_pkt);
					} else {
						add_verified_server(r, &sl->addr, &in2, sl->rtt_ms);
						accepted++;
						sl->active = 0;
						inflight--;
					}
				} else if (sl->st == ST_PLAYER) {
					int humans = (int)sl->info1.players - (int)sl->info1.bots;
					if (sb_check_a2s_player(pkt, (size_t)n, humans)) {
						add_verified_server(r, &sl->addr, &sl->info1, sl->rtt_ms);
						accepted++;
					} else {
						dropped_rot++;
						if (sl->addr.ip_ports >= SB_MULTI_PORT_BAN)
							ip_table_inc(banned_ips, BMASK, sl->addr.ip);
					}
					sl->active = 0;
					inflight--;
				}
			}
		}

		// Expire timed-out probes.
		now = sb_now_ms();
		for (int i = 0; i < SB_MAX_INFLIGHT; i++) {
			if (!slots[i].active || slots[i].st == ST_INFO2_DELAY) continue;
			if (now - slots[i].t_sent < SB_TIMEOUT_MS) continue;
			// Some legit servers rate-limit A2S_PLAYER under DDoS protection: if it already
			// passed double A2S_INFO stability, still accept it when A2S_PLAYER times out.
			if (slots[i].st == ST_PLAYER) {
				add_verified_server(r, &slots[i].addr, &slots[i].info1, slots[i].rtt_ms);
				accepted++;
			}
			slots[i].active = 0;
			inflight--;
		}
	}

	LOG("server_browser: app %u probed %d candidates -> %d verified (%d invalid, %d rotating/fake)\n",
	    r->game->app_id, nc, accepted, dropped_invalid, dropped_rot);
	close(fd);
	free(banned_ips);
	free(mirrors);
	free(cands);

done:
	atomic_store(&r->refreshing, 0);
	req_unref(r);
	return NULL;
}

static void start_worker(struct sb_request *r)
{
	atomic_store(&r->cancelled, 0);
	atomic_store(&r->refreshing, 1);
	atomic_fetch_add(&r->refs, 1);
	pthread_t t;
	pthread_attr_t at;
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_attr_set_qos_class_np(&at, QOS_CLASS_UTILITY, 0);
	if (pthread_create(&t, &at, worker_main, r) != 0) {
		atomic_store(&r->refreshing, 0);
		req_unref(r);
	}
	pthread_attr_destroy(&at);
}

// ---- Public interface called from src/engine/steam.c -----------------------------------------

static pthread_once_t curl_init_once = PTHREAD_ONCE_INIT;
static void init_curl_once(void) { curl_global_init(CURL_GLOBAL_DEFAULT); }

void *sb_request_internet(void *steam_mms, void *steam_req_fn, uint32_t app_id,
			  const struct sb_kv *filters, uint32_t nfilters,
			  void *resp_proxy, sb_responded_fn on_responded, sb_complete_fn on_complete)
{
	if (getenv("VALVE32_RAW_SERVERS")) return NULL;
	const struct sb_game *g = sb_find_game(app_id);
	if (!g) return NULL;
	pthread_once(&curl_init_once, init_curl_once);

	struct sb_filters f;
	memset(&f, 0, sizeof f);
	for (uint32_t i = 0; filters && i < nfilters; i++) {
		const char *k = filters[i].key, *v = filters[i].value;
		if (!strcmp(k, "gamedir") && v[0] && strcasecmp(v, g->gamedir) != 0) return NULL;
		if (!strcmp(k, "secure") && (!v[0] || strcmp(v, "0") != 0)) f.secure = 1;
		else if (!strcmp(k, "empty") && (!v[0] || strcmp(v, "0") != 0)) f.not_empty = 1;
		else if (!strcmp(k, "noplayers") && (!v[0] || strcmp(v, "0") != 0)) f.empty_only = 1;
		else if ((!strcmp(k, "full") || !strcmp(k, "notfull")) && (!v[0] || strcmp(v, "0") != 0)) f.not_full = 1;
		else if (!strcmp(k, "nopassword") && (!v[0] || strcmp(v, "0") != 0)) f.no_password = 1;
		else if (!strcmp(k, "map") && v[0]) strncpy(f.map, v, sizeof f.map - 1);
		else if (!strcmp(k, "gametagsand") && v[0]) strncpy(f.tags_and, v, sizeof f.tags_and - 1);
		else if (!strcmp(k, "gametagsnor") && v[0]) strncpy(f.tags_nor, v, sizeof f.tags_nor - 1);
	}

	struct sb_request *r = calloc(1, sizeof *r);
	if (!r) return NULL;
	r->game = g;
	r->steam_mms = steam_mms;
	r->steam_req_fn = steam_req_fn;
	r->resp_proxy = resp_proxy;
	r->on_responded = on_responded;
	r->on_complete = on_complete;
	r->filters = f;
	pthread_mutex_init(&r->lk, NULL);
	pthread_cond_init(&r->steam_ready_cv, NULL);
	atomic_store(&r->refs, 1);

	// Kick off Steam's own master request with a silent response object so we can harvest
	// the raw IP:port entries on the main thread as soon as Steam receives them.
	struct sb_kv steam_kv;
	memset(&steam_kv, 0, sizeof steam_kv);
	strncpy(steam_kv.key, "gamedir", sizeof steam_kv.key - 1);
	strncpy(steam_kv.value, g->gamedir, sizeof steam_kv.value - 1);
	struct sb_kv *steam_fl[1] = { &steam_kv };
	r->steam_req = ((void *(*)(void *, uint32_t, struct sb_kv **, uint32_t, void *))steam_req_fn)(
		steam_mms, g->app_id, steam_fl, 1, &dummy_resp_obj);
	r->steam_started_ms = sb_now_ms();
	if (!r->steam_req) r->steam_done = 1;

	pthread_mutex_lock(&active_lk);
	int placed = 0;
	for (int i = 0; i < SB_MAX_ACTIVE; i++) {
		if (!active_reqs[i]) { active_reqs[i] = r; placed = 1; atomic_fetch_add(&active_count, 1); break; }
	}
	pthread_mutex_unlock(&active_lk);
	if (!placed) {
		cancel_steam_req_on_main(r);
		req_unref(r);
		return NULL;
	}

	start_worker(r);
	return r;
}

int sb_is_ours(void *req)
{
	if (!req || !atomic_load_explicit(&active_count, memory_order_relaxed)) return 0;
	int found = 0;
	pthread_mutex_lock(&active_lk);
	for (int i = 0; i < SB_MAX_ACTIVE; i++)
		if (active_reqs[i] == req) { found = 1; break; }
	pthread_mutex_unlock(&active_lk);
	return found;
}

int sb_get_count(void *req)
{
	struct sb_request *r = req;
	pthread_mutex_lock(&r->lk);
	int n = r->count;
	pthread_mutex_unlock(&r->lk);
	return n;
}

const void *sb_get_details(void *req, int index)
{
	struct sb_request *r = req;
	static struct sb_gsi copy;
	pthread_mutex_lock(&r->lk);
	if (index < 0 || index >= r->count) { pthread_mutex_unlock(&r->lk); return NULL; }
	copy = r->servers[index];
	pthread_mutex_unlock(&r->lk);
	return &copy;
}

int sb_is_refreshing(void *req)
{
	struct sb_request *r = req;
	return !atomic_load(&r->cancelled) && (atomic_load(&r->refreshing) || !r->complete_sent);
}

void sb_cancel(void *req)
{
	struct sb_request *r = req;
	atomic_store(&r->cancelled, 1);
	r->complete_sent = 1;
	cancel_steam_req_on_main(r);
	pthread_mutex_lock(&r->lk);
	r->steam_done = 1;
	pthread_cond_signal(&r->steam_ready_cv);
	pthread_mutex_unlock(&r->lk);
}

void sb_refresh_query(void *req)
{
	struct sb_request *r = req;
	if (atomic_load(&r->refreshing)) return;
	pthread_mutex_lock(&r->lk);
	r->count = 0;
	r->delivered = 0;
	r->complete_sent = 0;
	pthread_mutex_unlock(&r->lk);
	start_worker(r);
}

void sb_refresh_server(void *req, int index)
{
	struct sb_request *r = req;
	pthread_mutex_lock(&r->lk);
	if (index < 0 || index >= r->count) { pthread_mutex_unlock(&r->lk); return; }
	uint32_t ip = r->servers[index].ip;
	uint16_t port = r->servers[index].conn_port;
	pthread_mutex_unlock(&r->lk);

	// Quick synchronous single-server A2S_INFO refresh (only triggered by user clicking Refresh on 1 row).
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) return;
	struct timeval tv = { .tv_sec = 0, .tv_usec = 500000 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	uint64_t t0 = sb_now_ms();
	send_udp(fd, ip, port, a2s_info_pkt, sizeof a2s_info_pkt);
	uint8_t pkt[2048];
	ssize_t n = recvfrom(fd, pkt, sizeof pkt, 0, NULL, NULL);
	if (n >= 9 && pkt[0] == 0xff && pkt[1] == 0xff && pkt[2] == 0xff && pkt[3] == 0xff && pkt[4] == 0x41) {
		uint8_t q[sizeof a2s_info_pkt + 4];
		memcpy(q, a2s_info_pkt, sizeof a2s_info_pkt);
		memcpy(q + sizeof a2s_info_pkt, pkt + 5, 4);
		t0 = sb_now_ms();
		send_udp(fd, ip, port, q, sizeof q);
		n = recvfrom(fd, pkt, sizeof pkt, 0, NULL, NULL);
	}
	int rtt = (int)(sb_now_ms() - t0);
	close(fd);
	struct sb_info in;
	if (n > 5 && sb_parse_a2s_info(pkt, (size_t)n, &in)) {
		pthread_mutex_lock(&r->lk);
		if (index < r->count) {
			r->servers[index].ping = rtt > 0 ? rtt : 1;
			r->servers[index].players = in.players;
			r->servers[index].max_players = in.max_players;
			r->servers[index].bot_players = in.bots;
			r->servers[index].password = in.password;
			r->servers[index].secure = in.secure;
			if (in.server_version) r->servers[index].server_version = in.server_version;
			if (in.steam_id) r->servers[index].steam_id = in.steam_id;
			strncpy(r->servers[index].map, in.map, sizeof r->servers[index].map - 1);
			strncpy(r->servers[index].server_name, in.name, sizeof r->servers[index].server_name - 1);
			strncpy(r->servers[index].game_tags, in.tags, sizeof r->servers[index].game_tags - 1);
		}
		pthread_mutex_unlock(&r->lk);
		if (r->on_responded && r->resp_proxy) r->on_responded(r->resp_proxy, r, index);
	}
}

void sb_release(void *req)
{
	struct sb_request *r = req;
	sb_cancel(r);
	atomic_store(&r->released, 1);
	pthread_mutex_lock(&active_lk);
	for (int i = 0; i < SB_MAX_ACTIVE; i++) {
		if (active_reqs[i] == r) {
			active_reqs[i] = NULL;
			atomic_fetch_sub(&active_count, 1);
			break;
		}
	}
	pthread_mutex_unlock(&active_lk);
	req_unref(r);
}

int sb_needs_steam(void)
{
	if (!atomic_load_explicit(&active_count, memory_order_relaxed)) return 0;
	int need = 0;
	pthread_mutex_lock(&active_lk);
	for (int i = 0; i < SB_MAX_ACTIVE; i++)
		if (active_reqs[i] && active_reqs[i]->steam_req) { need = 1; break; }
	pthread_mutex_unlock(&active_lk);
	return need;
}

void sb_poll(void)
{
	if (!atomic_load_explicit(&active_count, memory_order_relaxed)) return;
	struct sb_request *batch[SB_MAX_ACTIVE];
	int nb = 0;
	pthread_mutex_lock(&active_lk);
	for (int i = 0; i < SB_MAX_ACTIVE; i++) {
		if (active_reqs[i]) {
			atomic_fetch_add(&active_reqs[i]->refs, 1);
			batch[nb++] = active_reqs[i];
		}
	}
	pthread_mutex_unlock(&active_lk);

	for (int i = 0; i < nb; i++) {
		struct sb_request *r = batch[i];
		if (!atomic_load(&r->released) && !atomic_load(&r->cancelled)) {
			if (r->steam_req) harvest_steam_on_main(r);
			int sent = 0;
			while (sent < SB_DELIVER_PER_FRAME && !atomic_load(&r->released) && !atomic_load(&r->cancelled)) {
				pthread_mutex_lock(&r->lk);
				int idx = r->delivered < r->count ? r->delivered++ : -1;
				pthread_mutex_unlock(&r->lk);
				if (idx < 0) break;
				if (r->on_responded && r->resp_proxy) r->on_responded(r->resp_proxy, r, idx);
				sent++;
			}
			if (!atomic_load(&r->refreshing) && !r->complete_sent &&
			    !atomic_load(&r->released) && !atomic_load(&r->cancelled)) {
				pthread_mutex_lock(&r->lk);
				int all_sent = r->delivered >= r->count;
				int total = r->count;
				pthread_mutex_unlock(&r->lk);
				if (all_sent) {
					r->complete_sent = 1;
					if (r->on_complete && r->resp_proxy)
						r->on_complete(r->resp_proxy, r, total > 0 ? 0 : 2);
				}
			}
		}
		req_unref(r);
	}
}
#endif
