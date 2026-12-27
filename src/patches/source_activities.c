// Source engine (all games but Portal 2), when the server runs in the same process, as in
// every single-player game and on one's own server: the numbers of activities and events.
//
// A model names what its sequences are for ("ACT_MP_RUN_PRIMARY") and what happens in them.
// The client and the server each number those names in a list of their own and write their
// numbers into the model, which both share. So with every change from one to the other
// they look up hundreds of names again: in Team Fortress 2 with bots 7% of all time.
// Here the numbers each side found are remembered and written back.
#include "../engine/patches.h"
#include <os/lock.h>
#include <stdlib.h>
#include <string.h>

#define U32(a) (*(uint32_t *)G2H(a))
#define U8(a) (*(uint8_t *)G2H(a))
// CStudioHdr: +0 the model (studiohdr_t), +4 its sequences together with those of other models it includes, or 0
enum { MODEL = 0, JOINED = 4 };
enum { J_LIST = 8, J_COUNT = 0x14, J_MODELS = 0x64, J_STRIDE = 16, J_MODEL = 8, J_INDEX = 12 };
enum { M_CHECKSUM = 8, M_LENGTH = 0x4c, M_SEQUENCES = 0xbc, M_FIRST = 0xc0, M_VERSION = 0xc4 };
enum { S_NAME = 8, S_FLAGS = 0xd, S_ACTIVITY = 0x10, S_EVENTS = 0x18, S_FIRST_EVENT = 0x1c, S_SIZE = 0xd4 };
enum { E_NUMBER = 4, E_KIND = 8, E_SIZE = 0x50, E_NAMED = 0x400 };
enum { NUMBERED = 0x30, MOST_MODELS = 32, SLOTS = 1024 };
// a model can come from a server: with more than this it is left to the game
enum { MOST_SEQUENCES = 1 << 16, MOST_EVENTS = 1 << 12, MOST_ROOM = 1 << 20 };

struct number { g32 at; uint32_t value; };
struct sequence { g32 at; uint32_t events, first_event; };
struct layout { uint32_t checksum, length, sequences, first; };		// of a model
struct known {
	struct known *next;
	uint32_t models, numbers, kinds;
	g32 model[MOST_MODELS];
	struct layout layout[MOST_MODELS];
	uint32_t joined, joined_count;
	struct number *number;	// first the numbers, then the kinds of events
	struct sequence *sequence;
	uint32_t sequences;
};
static struct side {
	g32 index, model_of, set_version, version, event_version;
	uint32_t is_version, is_event_version;
	struct known *known[SLOTS];
	os_unfair_lock lock;
} side[2];

static void forget(struct side *s)
{
	for (int i = 0; i < SLOTS; i++)
		for (struct known *k = s->known[i], *next; k; k = next) next = k->next, free(k->number), free(k->sequence), free(k);
	memset(s->known, 0, sizeof s->known);
}

// a model loaded later can lie at the same address and claim the same checksum
static int same_layout(const struct known *k)
{
	for (uint32_t i = 0; i < k->sequences; i++) {
		const struct sequence *q = &k->sequence[i];
		if (U32(q->at + S_EVENTS) != q->events || U32(q->at + S_FIRST_EVENT) != q->first_event) return 0;
	}
	return 1;
}

// `size` bytes at `at` lie in a model of this length
static int inside(g32 model, uint32_t length, uint64_t at, uint64_t size) { return at >= model && at + size <= (uint64_t)model + length; }

// one sequence's numbers, or the kinds of its events
static void add_sequence(struct known *k, g32 q, int kinds, uint32_t room)
{
	if (!kinds) k->sequence[k->sequences++] = (struct sequence){ q, U32(q + S_EVENTS), U32(q + S_FIRST_EVENT) }, k->number[k->numbers++] = (struct number){ q + S_ACTIVITY, U32(q + S_ACTIVITY) };
	for (uint32_t i = 0; i < U32(q + S_EVENTS) && k->numbers + k->kinds < room; i++) {
		const g32 e = q + U32(q + S_FIRST_EVENT) + i * E_SIZE;
		if (!U32(q + S_FIRST_EVENT) || !(U32(e + E_KIND) & E_NAMED)) continue;
		const g32 at = e + (kinds ? E_KIND : E_NUMBER);
		k->number[k->numbers + k->kinds] = (struct number){ at, U32(at) };
		if (kinds) k->kinds++; else k->numbers++;
	}
}

// what the game just wrote. 0 when the model is not as expected
static int learn(struct known *k, g32 header)
{
	const g32 joined = U32(header + JOINED), own = U32(header + MODEL);
	const uint32_t n = joined ? U32(joined + J_COUNT) : U32(own + M_SEQUENCES);
	uint32_t room = 0;
	if (n > MOST_SEQUENCES) return 0;
	g32 *all = malloc((n + 1) * sizeof *all);
	if (!all) return 0;
	for (uint32_t i = 0; i < n; i++) {
		g32 model = own, index = i;
		uint32_t which = 0;
		if (joined) {
			const g32 entry = U32(joined + J_LIST) + J_STRIDE * i;
			which = U32(entry + J_MODEL);
			if (which >= k->models) { free(all); return 0; }
			model = k->model[which], index = U32(entry + J_INDEX);
		}
		if (index >= U32(model + M_SEQUENCES)) { free(all); return 0; }
		const uint32_t length = k->layout[which].length;
		const uint64_t at = (uint64_t)model + U32(model + M_FIRST) + (uint64_t)S_SIZE * index;
		if (!inside(model, length, at, S_SIZE)) { free(all); return 0; }
		all[i] = (g32)at;
		const uint32_t events = U32(all[i] + S_EVENTS);
		if (events && !inside(model, length, at + (int32_t)U32(all[i] + S_FIRST_EVENT), (uint64_t)events * E_SIZE)) { free(all); return 0; }
		if (events > MOST_EVENTS || (room += 1 + 2 * events) > MOST_ROOM) { free(all); return 0; }
	}
	k->sequence = malloc((n + 1) * sizeof *k->sequence);
	k->number = malloc((room + 1) * sizeof *k->number);
	const int ok = k->sequence && k->number;
	for (uint32_t i = 0; ok && i < n; i++) add_sequence(k, all[i], 0, room - (n - 1 - i));
	for (uint32_t i = 0; ok && i < n; i++) add_sequence(k, all[i], 1, room);
	free(all);
	if (!ok) free(k->sequence), free(k->number);
	return ok;
}

static void index_model(struct side *s, g32 header)
{
	struct known new = { 0 }, *k;
	int fresh = 0;
	if (!header) return;
	const g32 joined = U32(header + JOINED);
	new.models = joined ? U32(joined + J_MODELS) : 1;
	new.joined = joined, new.joined_count = joined ? U32(joined + J_COUNT) : 0;
	if (!new.models || new.models > MOST_MODELS) { gcall(s->index, 1, header); return; }
	uint32_t hash = joined;
	for (uint32_t i = 0; i < new.models; i++) {
		const g32 m = new.model[i] = i ? gcall(s->model_of, 2, header, i) : U32(header + MODEL);
		if (!m) { gcall(s->index, 1, header); return; }
		new.layout[i] = (struct layout){ U32(m + M_CHECKSUM), U32(m + M_LENGTH), U32(m + M_SEQUENCES), U32(m + M_FIRST) };
		fresh |= !U32(m + M_VERSION);		// just loaded: nothing is written in it yet
		hash = (hash ^ m) * 0x9e3779b1u;
	}
	os_unfair_lock_lock(&s->lock);
	const uint32_t version = U32(s->version), event_version = U32(s->event_version);
	if (version != s->is_version || event_version != s->is_event_version) forget(s), s->is_version = version, s->is_event_version = event_version;
	struct known **at = &s->known[hash >> 22];
	while (*at && ((*at)->models != new.models || (*at)->joined != joined || memcmp((*at)->model, new.model, sizeof new.model))) at = &(*at)->next;
	k = *at;
	if (k && !fresh && k->joined_count == new.joined_count && !memcmp(k->layout, new.layout, sizeof new.layout) && same_layout(k)) {
		for (uint32_t i = 0; i < k->sequences; i++) U8(k->sequence[i].at + S_FLAGS) |= NUMBERED;
		for (uint32_t i = 0; i < k->numbers; i++) U32(k->number[i].at) = k->number[i].value;
		for (uint32_t i = 0; i < k->kinds; i++) U32(k->number[k->numbers + i].at) |= k->number[k->numbers + i].value;
		os_unfair_lock_unlock(&s->lock);
#ifdef CHECK_PATCHES
		static _Atomic uint32_t checked, wrong;
		struct known game = new;
		const uint32_t all = k->numbers + k->kinds;
		struct number *ours = malloc((all + 1) * sizeof *ours);
		memcpy(ours, k->number, all * sizeof *ours);
		gcall(s->index, 1, header);
		const int learned = learn(&game, header);
		if (!learned || game.numbers + game.kinds != all || memcmp(game.number, ours, all * sizeof *ours)) wrong++;
		if (++checked % 2000 == 1) fprintf(stderr, "[check] activities, %s: %u models, different %u; this one has %u sequences, %u numbers\n", s == side ? "client" : "server", checked, wrong, k->sequences, k->numbers);
		free(ours);
		if (learned) free(game.number), free(game.sequence);
#endif
		gcall(s->set_version, 2, header, version);
		return;
	}
	if (k) *at = k->next, free(k->number), free(k->sequence), free(k);
	os_unfair_lock_unlock(&s->lock);
	gcall(s->index, 1, header);
	if (U32(s->version) != version || U32(s->event_version) != event_version || U32(new.model[0] + M_VERSION) != version) return;
	k = malloc(sizeof *k);
	if (!k) return;
	*k = new;
	if (!learn(k, header)) { free(k); return; }
	os_unfair_lock_lock(&s->lock);
	k->next = s->known[hash >> 22];
	s->known[hash >> 22] = k;
	os_unfair_lock_unlock(&s->lock);
}
static void t_client(uint32_t *args, struct hres *r) { (void)r; index_model(&side[0], A(0)); }
static void t_server(uint32_t *args, struct hres *r) { (void)r; index_model(&side[1], A(0)); }
static struct hfn h_index[2] = { R("client's IndexModelSequences (valve32 patch)", t_client), R("server's IndexModelSequences (valve32 patch)", t_server) };

static int apply(struct image *img, int which)
{
	struct side *s = &side[which];
	s->model_of = macho_local_sym(img, "__ZN10CStudioHdr14GroupStudioHdrEi");
	s->set_version = macho_local_sym(img, "__ZN10CStudioHdr22SetActivityListVersionEi");
	s->version = macho_local_sym(img, "_g_nActivityListVersion");
	s->event_version = macho_local_sym(img, "_g_nEventListVersion");
	return s->model_of && s->set_version && s->version && s->event_version &&
	       (s->index = patch_take_over(img, "__Z19IndexModelSequencesP10CStudioHdr", &h_index[which]));
}
static int apply_client(struct image *img) { return apply(img, 0); }
static int apply_server(struct image *img) { return apply(img, 1); }

#define ACTIVITIES(name, client, server, title) \
	const struct guest_patch patch_##name##_client_activities = { .library = "client.dylib", .sha256 = client, .game = title, \
		.what = "remembers the numbers of activities", .apply = apply_client }, \
	patch_##name##_server_activities = { .library = "server.dylib", .sha256 = server, .game = title, \
		.what = "remembers the numbers of activities", .apply = apply_server }
ACTIVITIES(hl2, "c4ee76bdab1847da032bd0a68074171b944cadb97b0a3f4d29b2bac6a8a80e94",
	"3a9a75cf08827b26e0151754002ad9a2f6cf383479662abc4c7b4e9c9095375c", "Half-Life 2 (Nov 2024 build)");
ACTIVITIES(episodic, "4ba62d1956056474a8f4db1e87a3a2dd352cb87742404c0afd7ad5a34e9e7d52",
	"10893380d48a2ce3590454debe9bde091880eee511aad38d0b7fdf82635cf6c7", "Half-Life 2 episodes (Nov 2024 build)");
ACTIVITIES(lostcoast, "7ef48902089012a7dd71b52ab96a452c7afa5972567acd236e7a171f57f58f90",
	"324c40f8f7116097b9504c47d919230d9fb0fcb691d2068691f28831fe0addaf", "Lost Coast (Nov 2024 build)");
ACTIVITIES(hl1, "c8643886ce39eafe83bd66878df1e497070ef211634409f6c24e40d82989e78b",
	"ffdbb9c2e4157389491c29d95b9feec0f722c394576082faacf3af7f8c9b9014", "Half-Life: Source (Nov 2024 build)");
ACTIVITIES(portal, "7123b779c90e28f02864d4a86fd38b292f2e4fb28bbbf9278e90bf441982c1af",
	"c3ae2eaf59f3d71ed781bd3a173aa9f62d894252f3fcd02afd75468bd2075571", "Portal (Nov 2024 build)");
ACTIVITIES(css2017, "5576b87a955d57294e4a76f0cb7c395af61a01e20f736d72bf596d3b38b436ff",
	"d05b78bf1f008c089be6dbf831c32c2070fb1915ffd95f69a62553a750573d51", "Counter-Strike: Source (2017 build)");
ACTIVITIES(tf2, "c5f4d7a35c029967b81f4d56edd63f8c744c39657fa14879e85c81083d470e81",
	"8a09fea6e93a6d17b99861aaf2eb1319f3e1752849f321db0ce32211d749d3bd", "Team Fortress 2");
ACTIVITIES(hl2mp, "3a93b2de78d072ec67d46ec8ab8434981ae3a17b3612072401a645c17dda6d74",
	"7decfef72934c8e9dd1e3646446af3c46de4a61510f76a852958a09451dc7985", "Half-Life 2: Deathmatch");
ACTIVITIES(dods, "6cd9c87a0190791fc086819b2faf1c5a5375d2ef93bfaf85b8142ded1d1af11d",
	"532871714e7af02caf0423d02df0ce3d3c3c8fea7cbf3f731e958c0924e867a6", "Day of Defeat: Source");
ACTIVITIES(hl1mp, "273facea53abb860e594ab8525e80375f1061276285723f2c3635dc05063d0b2",
	"6a03e7f009c51687d5237646c4b6ec41df1acc1e2e3d41a271481cfb2994bfb3", "Half-Life Deathmatch: Source");
