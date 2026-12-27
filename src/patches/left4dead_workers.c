// Left 4 Dead and Left 4 Dead 2: worker threads take a job as soon as there is one.
//
// A worker has three things to wait for: jobs of its own, jobs that all share, and calls
// from the main thread ("stop, a map is being loaded"). On Windows it waits for all of them
// at once. The Mac version has no such wait and looks at one after the other, sleeping up to
// 10 ms (Left 4 Dead) or 100 ms (Left 4 Dead 2) at one of them: a shared job could lie for
// 10 ms, the main thread waited 110 ms for a worker to stop, and a new job woke only one
// worker however many followed. Here a worker without work sleeps until any of the three
// has something, and every new job wakes one that sleeps.
#include "../engine/patches.h"
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

#define U32(a) (*(uint32_t *)G2H(a))
#define SET(event) (atomic_load((_Atomic int *)G2H((event) + 0x4c)) > 0)	// CThreadEvent

// CJobThread: a call has come, its own queue, where the shared one is
enum { CALLED = 0xcc, OWN = 0x180 };
static uint32_t shared_at, event_at;		// the latter in a CJobQueue: set while it has jobs

struct sleeper { g32 worker, shared; int woken; pthread_cond_t wake; struct sleeper *next; };
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct sleeper *sleepers;		// under the lock; the last to fall asleep is first
static _Atomic int sleeping;

static int has_work(g32 worker, g32 shared)
{
	return SET(worker + CALLED) || SET(worker + OWN + event_at) || SET(shared + event_at);
}

// in CJobThread::Run, where it waited: (this)
static void t_wait(uint32_t *args, struct hres *r)
{
	struct sleeper me = { .worker = A(0), .shared = U32(A(0) + shared_at), .wake = PTHREAD_COND_INITIALIZER };
	RET(1);
	if (has_work(me.worker, me.shared)) return;
	pthread_mutex_lock(&lock);
	me.next = sleepers;
	sleepers = &me;
	atomic_fetch_add(&sleeping, 1);		// from here on it is woken; so look again
	struct timespec most = { 0, 100000000 };	// as long as the game waits at most
	if (!has_work(me.worker, me.shared))
		while (!me.woken && !pthread_cond_timedwait_relative_np(&me.wake, &lock, &most));
	atomic_fetch_sub(&sleeping, 1);
	for (struct sleeper **p = &sleepers; *p; p = &(*p)->next) if (*p == &me) { *p = me.next; break; }
	pthread_mutex_unlock(&lock);
	pthread_cond_destroy(&me.wake);
}
static struct hfn h_wait = R("CJobThread::Run, waiting (valve32 patch)", t_wait);

static void wake(g32 worker, g32 queue)
{
	if (!atomic_load(&sleeping)) return;
	pthread_mutex_lock(&lock);
	for (struct sleeper *s = sleepers; s; s = s->next)
		if (!s->woken && (s->worker == worker || s->shared == queue || s->worker + OWN == queue)) {
			s->woken = 1;
			pthread_cond_signal(&s->wake);
			break;
		}
	pthread_mutex_unlock(&lock);
}

static g32 push, wait_for_reply;
// CJobQueue::Push(this, job, limit)
static void t_push(uint32_t *args, struct hres *r)
{
	RET(gcall(push, 3, A(0), A(1), A(2)));
	wake(0, A(0));
}
static struct hfn h_push = R("CJobQueue::Push (valve32 patch)", t_push);
// CWorkerThread::WaitForReply(this, how long, function): the main thread has just called
static void t_wait_for_reply(uint32_t *args, struct hres *r)
{
	wake(A(0), 0);
	RET(gcall(wait_for_reply, 3, A(0), A(1), A(2)));
}
static struct hfn h_wait_for_reply = R("CWorkerThread::WaitForReply (valve32 patch)", t_wait_for_reply);

static int apply_to(struct image *img, uint32_t from, uint32_t to, const uint8_t first[8], uint32_t shared, uint32_t event)
{
	const g32 run = macho_local_sym(img, "__ZN10CJobThread3RunEv");
	if (!run || memcmp(G2H(run + from), first, 8)) return 0;
	shared_at = shared;
	event_at = event;
	push = patch_take_over(img, "__ZN9CJobQueue4PushEP4CJobi", &h_push);
	if (!push) return 0;
	uint8_t *p = G2H(run + from);
	const g32 rel = hfn_stub(&h_wait) - (run + from + 8);
	memcpy(p, (uint8_t[]){ 0x89, 0x34, 0x24, 0xe8 }, 4);	// movl %esi, (%esp); call
	memcpy(p + 4, &rel, 4);
	p[8] = 0xeb;						// jmp past the waits
	p[9] = (uint8_t)(to - from - 10);
	return 1;
}
static int apply_one(struct image *img)
{
	// movl -0x20(%ebp), %eax; movl %eax, (%esp); movl $10, 4(%esp)
	return apply_to(img, 0x68, 0x98, (const uint8_t[]){ 0x8b, 0x45, 0xe0, 0x89, 0x04, 0x24, 0xc7, 0x44 }, 0x250, 0x70);
}
static int apply_two(struct image *img)
{
	// movl 0x280(%esi), %eax; addl $0xa8, %eax
	return apply_to(img, 0x60, 0xaf, (const uint8_t[]){ 0x8b, 0x86, 0x80, 0x02, 0, 0, 0x05, 0xa8 }, 0x280, 0xa8);
}
static int apply_calls(struct image *img)
{
	wait_for_reply = patch_take_over(img, "__ZN13CWorkerThread12WaitForReplyEjPFjjPKP12CThreadEventijE", &h_wait_for_reply);
	return wait_for_reply != 0;
}

#define PATCH(name, lib, hash, title, line, function) \
	const struct guest_patch name = { .library = lib, .sha256 = hash, .game = title, .what = line, .apply = function }
PATCH(patch_l4d_workers, "libvstdlib.dylib", "8c29558863e5f7df6c71b21a9bfb8e35071491878e117e2c584d5166cb37f26e", "Left 4 Dead", "worker threads start jobs at once", apply_one);
PATCH(patch_l4d2_workers, "libvstdlib.dylib", "30b31481c7fdf2ad6612609b38ff9309c9287e4d762eb6a9cedb13ca2149bd00", "Left 4 Dead 2", "worker threads start jobs at once", apply_two);
PATCH(patch_l4d_worker_calls, "libtier0.dylib", "d6857e0117d498936a5dad027b6a15104aa23e75b5d0ed418b3db403fe119751", "Left 4 Dead", "worker threads answer at once", apply_calls);
PATCH(patch_l4d2_worker_calls, "libtier0.dylib", "6a6c6260e2c015e6424ba97ec630aff40a34eba3d1eefdd6bfe4f6a5f6e77762", "Left 4 Dead 2", "worker threads answer at once", apply_calls);
