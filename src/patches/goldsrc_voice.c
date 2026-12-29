// Players' voices: the engine converts each packet of speech to its own rate one sample at a
// time, with two changes of the rounding mode, floor() and a write of two bytes to the
// channel's buffer for each. That took 0.6 ms for each packet of one player. This makes the
// same samples in one pass and writes them together.
//
// Before that Steam unpacks the speech, which now and then took up to 14 ms of a frame. Its
// answer is now awaited on another thread, and the packet goes on in the first frame that has
// it. The game plays a voice 0.2 s after it began, so this cannot be heard.
#include "../engine/patches.h"
#include <string.h>
#ifndef TEST_VOICE
extern int *steam_speech;	// src/engine/steam.c: a call to unpack speech may answer later
#endif

enum {
	FROM = 0x275, TO = 0x405,			// Voice_AddIncomingData: the conversion, and what follows
	BUFFER = 4, POSITION = 0x5638, EMPTY = 0x5642,	// CVoiceChannel: whose it is, its CCircularBuffer, where to go on, whether it has run dry
	CHANNEL = 0x567c, CHANNELS = 5,			// its size, and how many there are
	SAMPLES = 0x1000,
	PACKET = 0x2000, WAITING = 32,
	UNPACK = 11, RATE = 11025,			// ISteamUser::DecompressVoice
	ACTIVE = 5,					// cls.state: in a game
};

// close enough to a whole number for the last bits to decide on which side of it
static int is_near(double x)
{
	const double off = x - (int)x;
	return (off < 1e-6 && off > -1e-6) || off > 1 - 1e-6 || off < 1e-6 - 1;
}
// Reads in between the samples from place on, one apart; returns how many it made. The game
// calculates with 64 bits of precision and cuts the rest off, which only shows next to a
// whole number: there this does the same. Rosetta takes ten times as long for that.
static int resample(const int16_t *in, int count, double *place, int16_t *out)
{
	double at = *place, was = at;
	const double end = count - 1;
	int made = 0;
	while (made < SAMPLES) {
		int i, ended;
		if (made && is_near(at)) {
			const long double exact = 1 + (long double)was;
			i = (int)exact, ended = !(exact < end);
		} else i = (int)at, ended = !(at < end);
		if (ended || !(at >= 0)) break;
		const double part = at - (int)at;
		const int a = in[i], b = in[i + 1];
		const double about = a + (b - a) * part;
		out[made++] = (int16_t)(a == b ? a : !is_near(about) ? (int)about : (int)((long double)(b - a) * part + a));
		was = at, at = 1 + at;
	}
	*place = at - (int)at;
	return made;
}

#ifndef TEST_VOICE
static g32 put, add, idle, get_channel, assign_channel, steam_user, channels, state, by_steam, own_microphone;
// Packets on their way, oldest first. done: 1 when unpacked, -1 if that failed
static struct packet { uint32_t entity, size; int done; g32 data, speech, bytes; } packets[WAITING];
static unsigned first, waiting;
static const struct packet *now;		// the one that goes on

// (CVoiceChannel *, const short *samples, int count)
static void convert(uint32_t *a, struct hres *r)
{
	static g32 made;
	if (!made) made = gmalloc(SAMPLES * 2);
	double place;
	memcpy(&place, G2H(a[0] + POSITION), 8);
	const int n = resample(G2H(a[1]), (int)a[2], &place, G2H(made));
	memcpy(G2H(a[0] + POSITION), &place, 8);
	if (n) gcall(put, 3, a[0] + BUFFER, made, (uint32_t)n * 2);
	r->rax = 0;
}

// what Voice_AddIncomingData gets for SteamUser() while a packet goes on: the answer that is here
static void unpacked(uint32_t *a, struct hres *r)
{
	const uint32_t bytes = *(uint32_t *)G2H(now->bytes);
	r->rax = now->done != 1 || bytes > a[4];
	if (r->rax) return;
	memcpy(G2H(a[3]), G2H(now->speech), bytes);
	*(uint32_t *)G2H(a[5]) = bytes;
}
static void user(uint32_t *a, struct hres *r)
{
	static struct hfn native = R("valve32_goldsrc_voice_unpacked", unpacked);
	static g32 fake;
	(void)a;
	if (!now) { r->rax = gcall(steam_user, 0); return; }
	if (!fake) {
		fake = gcalloc(UNPACK + 2, 4);
		*(g32 *)G2H(fake) = fake + 4;
		*(g32 *)G2H(fake + 4 + UNPACK * 4) = hfn_stub(&native);
	}
	r->rax = fake;
}

static void deliver(void)
{
	while (waiting && __atomic_load_n(&packets[first].done, __ATOMIC_ACQUIRE)) {
		const struct packet *p = &packets[first];
		first = (first + 1) % WAITING, waiting--;
		int32_t channel = (int32_t)gcall(get_channel, 1, p->entity);
		if (channel == -1 && *(int *)G2H(state) == ACTIVE) channel = (int32_t)gcall(assign_channel, 1, p->entity);
		if (channel < 0) continue;
		now = p;
		gcall(add, 4, (uint32_t)channel, p->data, p->size, 0);
		now = NULL;
	}
}

// int Voice_AddIncomingData(int channel, const char *data, int count, int sequence)
static void incoming(uint32_t *a, struct hres *r)
{
	if (waiting == WAITING) deliver();
	struct packet *p = &packets[(first + waiting) % WAITING];
	const g32 steam = *(uint8_t *)G2H(by_steam) && !*(uint8_t *)G2H(own_microphone) && a[0] < CHANNELS && a[2] && a[2] <= PACKET && waiting < WAITING ? (g32)gcall(steam_user, 0) : 0;
	if (!steam) { r->rax = gcall(add, 4, a[0], a[1], a[2], a[3]); return; }
	const g32 channel = channels + a[0] * CHANNEL;
	if (!p->data) p->data = gmalloc(PACKET), p->speech = gmalloc(SAMPLES * 2), p->bytes = gmalloc(4);
	p->entity = *(uint32_t *)G2H(channel), p->size = a[2], p->done = 0;
	*(uint8_t *)G2H(channel + EMPTY) = 0;		// more is coming
	memcpy(G2H(p->data), G2H(a[1]), a[2]);
	*(uint32_t *)G2H(p->bytes) = 0;
	waiting++;
	steam_speech = &p->done;
	gcall(((g32 *)G2H(*(g32 *)G2H(steam)))[UNPACK], 7, steam, p->data, p->size, p->speech, SAMPLES * 2, p->bytes, RATE);
	steam_speech = NULL;
	r->rax = a[0];
}

// void Voice_Idle(float seconds), in every frame
static void each_frame(uint32_t *a, struct hres *r)
{
	deliver();
	r->rax = gcall(idle, 1, a[0]);
}

static int install(struct image *img)
{
	static struct hfn native = R("valve32_goldsrc_voice", convert), native_user = R("valve32_goldsrc_voice_user", user);
	static struct hfn native_add = R("valve32_goldsrc_voice_incoming", incoming), native_idle = R("valve32_goldsrc_voice_idle", each_frame);
	enum { PIC = 0x11, MICROPHONE = 0x20, BY_STEAM = 0xaf, USER = 0xc2, METHOD = 0xfb };
	static const uint8_t from[] = { 0xdd, 0x84, 0x3b }, rate[] = { 0x8b, 0x83 };	// fldl POSITION(channel); movl rate(%ebx), %eax
	static const uint8_t to[] = { 0x0f, 0xbe, 0x84, 0x35 };				// movsbl samples(%ebp,%esi), %eax
	static const uint8_t flag[] = { 0x80, 0xbb }, method[] = { 0xff, 0x51, UNPACK * 4 };	// cmpb $0, flag(%ebx); calll *UNPACK*4(%ecx)
	const g32 fn = macho_local_sym(img, "_Voice_AddIncomingData");
	put = macho_local_sym(img, "__ZN15CCircularBuffer5WriteEPvi");
	get_channel = macho_local_sym(img, "_Voice_GetChannel"), assign_channel = macho_local_sym(img, "_Voice_AssignChannel"), state = macho_local_sym(img, "_cls");
	if (!fn || !put || !get_channel || !assign_channel || !state) return 0;
	const uint8_t *code_of = G2H(fn);
	if (memcmp(code_of + FROM, from, sizeof from) || memcmp(code_of + FROM + 7, rate, sizeof rate) || memcmp(code_of + TO, to, sizeof to)) return 0;
	if (memcmp(code_of + MICROPHONE, flag, 2) || memcmp(code_of + BY_STEAM, flag, 2) || code_of[USER] != 0xe8 || memcmp(code_of + METHOD, method, sizeof method)) return 0;
	uint32_t channel, own, by;
	memcpy(&channel, code_of + FROM + 3, 4), memcpy(&own, code_of + FROM + 9, 4);
	channel -= POSITION;
	if (*(uint32_t *)G2H(fn + PIC + own) != RATE) return 0;	// the rate of the speech too, so a step is 1
	channels = fn + PIC + channel;
	memcpy(&by, code_of + MICROPHONE + 2, 4), own_microphone = fn + PIC + by;
	memcpy(&by, code_of + BY_STEAM + 2, 4), by_steam = fn + PIC + by;
	memcpy(&by, code_of + USER + 1, 4), steam_user = fn + USER + 5 + by;
	if (!(add = patch_take_over(img, "_Voice_AddIncomingData", &native_add)) || !(idle = patch_take_over(img, "_Voice_Idle", &native_idle))) return 0;
	uint8_t code[] = {
		0x56,					// pushl %esi: how many
		0x8d, 0x85, 0xf0, 0xdf, 0xff, 0xff, 0x50,	// leal -0x2010(%ebp), %eax; pushl %eax: the samples
		0x8d, 0x84, 0x3b, 0, 0, 0, 0, 0x50,	// leal channel(%ebx,%edi), %eax; pushl %eax
		0xe8, 0, 0, 0, 0, 0x83, 0xc4, 12,	// call convert; addl $12, %esp
		0xe9, 0, 0, 0, 0,			// jmp TO
	};
	const g32 at = fn + FROM, call = hfn_stub(&native) - (at + 21), on = fn + TO - (at + sizeof code);
	memcpy(code + 11, &channel, 4), memcpy(code + 17, &call, 4), memcpy(code + sizeof code - 4, &on, 4);
	memcpy(G2H(at), code, sizeof code);
	by = hfn_stub(&native_user) - (fn + USER + 5);
	memcpy(G2H(fn + USER + 1), &by, 4);
	return 1;
}

const struct guest_patch patch_goldsrc_voice = {
	.library = "hw.dylib",
	.sha256 = "df2a9e439cd6bbd0110741336e96b97824c777e092e6c4cb8e6fce75c41fbd6a", .tested_games = ALL_GOLDSRC,
	.game = "GoldSrc",
	.what = "unpacks players' voices on another thread and converts them at once",
	.apply = install,
};
#endif
