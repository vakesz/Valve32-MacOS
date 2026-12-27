// Source multiplayer games, on a server of your own (host_thread_mode 2, set in config/games.json):
// the drawing does not wait for the server.
//
// The server works out a tick on another thread while the main thread draws one frame, and
// then the main thread waits for it. With many bots a tick takes longer than a frame, so
// one frame in each tick took two or three times as long as the others. Here the server
// may go on while the next frames are drawn. The main thread waits before anything that
// needs it: the next tick, a command of the console, a change of map or state, the end of
// the server. The network code of the engine is not made for two threads. So the client
// leaves its packets until the server is done and reads them at the start of the next frame.
#include "../engine/patches.h"
#include <string.h>
#include <sys/mman.h>

#define U32(a) (*(uint32_t *)G2H(a))
// CJob: +0xc its state; CClientState: +0x130 how far it is connected; CCommandBuffer: +0x2020
// how many commands wait; CHostState: +0 the state, +4 the one it goes to
enum { JOB_STATE = 0xc, CONNECTED = 0x130, IN_GAME = 6, COMMANDS = 0x2020 };
enum { RELEASE = 0x4, YIELD_WAIT = 0x30 };	// functions of CJob and of the thread pool

static g32 pool, commands, state, back_door, put_off, was_update, was_shutdown, was_execute, was_receive, was_net_frame, was_send;
static g32 low;			// +0 a job is left running, +4 a list of one job, +16 the code
static g32 left, client;		// that job and the CClientState
static struct { g32 handler; int socket, any; } unread;	// packets the client did not read yet

static int runs(g32 job)
{
	const uint32_t s = __atomic_load_n((uint32_t *)G2H(job + JOB_STATE), __ATOMIC_ACQUIRE);
	return s == 1 || s == 2 || s == 4;		// waits, runs, put aside
}
static void finish(g32 job)
{
	const g32 threads = U32(pool);
	U32(low + 4) = job;
	if (runs(job)) gcall(U32(U32(threads) + YIELD_WAIT), 5, threads, low + 4, 1, 1, 0xffffffffu);
	gcall(U32(U32(job) + RELEASE), 1, job);
}
static void catch_up(void)
{
	const g32 job = left;
	if (!job || !on_main_thread()) return;
	left = 0;
	finish(job);
	U32(low) = 0;
	gcall(put_off, 0);		// what the server left for the main thread
	if (unread.any) {
		unread.any = 0;
		gcall(was_receive, 2, unread.socket, unread.handler);
	}
}
static int busy(void) { return left && on_main_thread(); }
static int calm(void)
{
	return U32(client + CONNECTED) == IN_GAME && U32(state) == U32(state + 4) && !U32(back_door) && !U32(commands + COMMANDS);
}

// where the main thread waited: the job, the ticks in it, the client. Returns the job to wait for.
static void t_wait(uint32_t *args, struct hres *r)
{
	const g32 job = A(0);
	RET(job);
	if (!job) return;
	if (left) {				// this frame's job has no ticks
		finish(job);
		RET(0);
		return;
	}
	client = A(2);
	if ((int)A(1) <= 0 || !runs(job) || !calm()) return;
	left = job;
	U32(low) = 1;
	RET(0);
}
static struct hfn h_wait = R("_Host_RunFrame: wait for the server (valve32 patch)", t_wait);

// before the commands of a frame: how many ticks it has
static void t_begin(uint32_t *args, struct hres *r)
{
	(void)r;
	if (left && ((int)A(0) > 0 || !runs(left) || !calm())) catch_up();
}
static struct hfn h_begin = R("_Host_RunFrame: begin (valve32 patch)", t_begin);

static void t_update(uint32_t *args, struct hres *r)
{
	if (left && !calm()) catch_up();
	RET(gcall(was_update, 2, A(0), A(1)));
}
static struct hfn h_update = R("CHostState::FrameUpdate (valve32 patch)", t_update);

static void t_shutdown(uint32_t *args, struct hres *r)
{
	(void)args;
	catch_up();
	RET(gcall(was_shutdown, 0));
}
static struct hfn h_shutdown = R("Host_ShutdownServer (valve32 patch)", t_shutdown);

static void t_execute(uint32_t *args, struct hres *r)
{
	(void)args;
	if (busy() && U32(commands + COMMANDS)) catch_up();
	RET(gcall(was_execute, 0));
}
static struct hfn h_execute = R("Cbuf_Execute (valve32 patch)", t_execute);

// NET_ProcessSocket(socket, handler)
static void t_receive(uint32_t *args, struct hres *r)
{
	RET(0);
	if (!busy()) RET(gcall(was_receive, 2, A(0), A(1)));
	else unread.socket = (int)A(0), unread.handler = A(1), unread.any = 1;
}
static struct hfn h_receive = R("NET_ProcessSocket (valve32 patch)", t_receive);

// NET_RunFrame(double): takes the time since it was last called
static void t_net_frame(uint32_t *args, struct hres *r)
{
	RET(0);
	if (!busy()) RET(gcall(was_net_frame, 2, A(0), A(1)));
}
static struct hfn h_net_frame = R("NET_RunFrame (valve32 patch)", t_net_frame);

static void t_send(uint32_t *args, struct hres *r)
{
	(void)args;
	RET(0);
	if (!busy()) RET(gcall(was_send, 0));
}
static struct hfn h_send = R("NET_SendQueuedPackets (valve32 patch)", t_send);

static uint8_t *put(uint8_t *o, const void *bytes, size_t n) { return memcpy(o, bytes, n), o + n; }
static uint8_t *branch(uint8_t *o, uint8_t op, g32 to)		// call or jmp
{
	const g32 rel = to - (H2G(o) + 5);
	*o++ = op;
	return put(o, &rel, 4);
}
static uint8_t *unless_left(uint8_t *o, const void *store)	// a store of three bytes
{
	*o++ = 0x83, *o++ = 0x3d, o = put(o, &low, 4), *o++ = 0;	// cmpl $0, low
	*o++ = 0x75, *o++ = 3;						// jne over it
	return put(o, store, 3);
}

// NET_RunFrame, which begins with subl $8, %esp in the newer build
static g32 take_over_net_frame(struct image *img)
{
	static const char name[] = "__Z12NET_RunFramed";
	static const uint8_t start[] = { 0x55, 0x89, 0xe5, 0x83, 0xec, 0x08 };
	const g32 at = macho_local_sym(img, name);
	if (!at || memcmp(G2H(at), start, sizeof start)) return patch_take_over(img, name, &h_net_frame);
	const g32 copy = low_pages(4096, PROT_READ | PROT_WRITE | PROT_EXEC);
	branch(put(G2H(copy), start, sizeof start), 0xe9, at + (g32)sizeof start);
	return patch_jump(img, name, &h_net_frame) ? copy : 0;
}

static int apply(struct image *img)
{
	// movl ticks, %eax; movl globals, %ecx; movl %eax, 0x24(%ecx); movl %esi, -0x88(%ebp);
	// movl sv(%esi), %edi; movl 0xc(%edi), %eax; movl %eax, 0x18(%ecx)
	static const uint8_t numbers[] = { 0x8b, 0x85, 0x68, 0xff, 0xff, 0xff, 0x8b, 0x8d, 0x48, 0xff, 0xff, 0xff, 0x89, 0x41, 0x24, 0x89, 0xb5, 0x78, 0xff, 0xff, 0xff, 0x8b, 0xbe };
	static const uint8_t numbers_end[] = { 0x8b, 0x47, 0x0c, 0x89, 0x41, 0x18 };
	static const uint8_t waits[] = { 0x83, 0xbd, 0x54, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x84 };	// cmpl $0, job; je
	static const uint8_t push_wait[] = { 0x83, 0xec, 0x04, 0xff, 0xb5, 0x70, 0xff, 0xff, 0xff, 0xff, 0xb5, 0x68, 0xff, 0xff, 0xff, 0xff, 0xb5, 0x54, 0xff, 0xff, 0xff };
	static const uint8_t push_ticks[] = { 0x83, 0xec, 0x08, 0xff, 0xb5, 0x68, 0xff, 0xff, 0xff };
	const g32 run = macho_local_sym(img, "__Z14_Host_RunFramef"), execute = macho_local_sym(img, "__Z12Cbuf_Executev");
	commands = macho_local_sym(img, "__ZL15s_CommandBuffer");
	state = macho_local_sym(img, "__ZL11g_HostState");
	back_door = macho_local_sym(img, "_g_pLocalNetworkBackdoor");
	put_off = macho_local_sym(img, "__Z29SV_FrameExecuteThreadDeferredv");
	pool = macho_find_any("_g_pThreadPool");
	if (!run || !execute || !commands || !state || !back_door || !put_off || !pool) return 0;

	enum { SIZE = 0x1500 };
	uint8_t *const code = G2H(run), *n = memmem(code, SIZE, numbers, sizeof numbers), *w = memmem(code, SIZE, waits, sizeof waits), *begin = NULL;
	for (uint8_t *p = code; p < code + SIZE && !begin; p++) {
		int32_t rel;
		memcpy(&rel, p + 1, 4);
		if (*p == 0xe8 && H2G(p) + 5 + (g32)rel == execute) begin = p;
	}
	if (!n || !w || !begin || memcmp(n + sizeof numbers + 4, numbers_end, sizeof numbers_end)) return 0;
	if (!(was_update = patch_take_over(img, "__ZN10CHostState11FrameUpdateEf", &h_update)) ||
	    !(was_shutdown = patch_take_over(img, "__Z19Host_ShutdownServerv", &h_shutdown)) ||
	    !(was_execute = patch_take_over(img, "__Z12Cbuf_Executev", &h_execute)) ||
	    !(was_receive = patch_take_over(img, "__Z17NET_ProcessSocketiP28IConnectionlessPacketHandler", &h_receive)) ||
	    !(was_net_frame = take_over_net_frame(img)) ||
	    !(was_send = patch_take_over(img, "__Z21NET_SendQueuedPacketsv", &h_send))) return 0;

	low = low_pages(4096, PROT_READ | PROT_WRITE | PROT_EXEC);
	uint8_t *o = (uint8_t *)G2H(low) + 16;

	const g32 to_begin = H2G(o);
	o = put(o, push_ticks, sizeof push_ticks);
	o = branch(o, 0xe8, hfn_stub(&h_begin));
	*o++ = 0x83, *o++ = 0xc4, *o++ = 12;				// add $12, %esp
	o = branch(o, 0xe9, execute);
	branch(begin, 0xe8, to_begin);

	// the server sets these numbers for each of its ticks: not while it runs
	const g32 to_numbers = H2G(o);
	o = put(o, n, 12);
	o = unless_left(o, n + 12);
	o = put(o, n + 15, 15);
	o = unless_left(o, n + 30);
	o = branch(o, 0xe9, H2G(n) + 33);
	branch(n, 0xe9, to_numbers);

	int32_t none;
	memcpy(&none, w + 9, 4);
	const g32 past = H2G(w) + 13 + (g32)none;
	const g32 to_wait = H2G(o);
	o = put(o, push_wait, sizeof push_wait);
	o = branch(o, 0xe8, hfn_stub(&h_wait));
	*o++ = 0x83, *o++ = 0xc4, *o++ = 16;				// add $16, %esp
	*o++ = 0x85, *o++ = 0xc0;					// test %eax, %eax
	*o++ = 0x74, *o++ = 5;						// je past the next jump
	o = branch(o, 0xe9, H2G(w) + 13);
	branch(o, 0xe9, past);
	branch(w, 0xe9, to_wait);
	return 1;
}

#define OVERLAP(name, hash, title) \
	const struct guest_patch name = { .library = "engine.dylib", .sha256 = hash, .game = title, \
		.what = "drawing does not wait for the server", .apply = apply }
OVERLAP(patch_css2017_overlap, "e141ccff27ac884b6335daecac64f6a1bedd6a71452d60b8100598519d51391b", "Counter-Strike: Source (2017 build)");
OVERLAP(patch_tf2_overlap, "804a648072c169980644d5bc49f497580e8402416135ee60de759fd6ca149be9", "Team Fortress 2, Day of Defeat: Source, Half-Life 2: Deathmatch, Half-Life Deathmatch: Source");
