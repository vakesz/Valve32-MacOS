// Portal 2 and Left 4 Dead: drawing on a thread of its own, as the other Source games on the
// Mac do.
//
// CMaterialSystem::AllowThreading(yes, core) says whether the setting mat_queue_mode counts.
// In the Mac builds of these two it always writes "no", so one thread does everything. The code
// for the drawing thread is all there. Here the function keeps what it is told again, and
// returns what was there before, as in Half-Life 2. And "by default" (mat_queue_mode -1) means
// with the thread; the engine says without. mat_queue_mode 0 still switches it off.
#include "../engine/patches.h"
#include <pthread.h>
#include <string.h>
#include <sys/mman.h>

#define U32(a) (*(uint32_t *)G2H(a))

// allowed, normal: where a CMaterialSystem keeps the two
static int apply(struct image *img, uint16_t allowed, uint16_t normal)
{
	const uint8_t a = (uint8_t)allowed, b = allowed >> 8, was[] = {
		0x55, 0x89, 0xe5, 0x8b, 0x45, 0x08,		// push %ebp; mov %esp, %ebp; mov 8(%ebp), %eax
		0xc6, 0x80, a, b, 0, 0, 0,			// movb $0, allowed(%eax)
		0x31, 0xc0, 0x5d, 0xc3,				// xor %eax, %eax; pop %ebp; ret
	}, now[] = {
		0x8a, 0x4d, 0x0c,				// mov 12(%ebp), %cl
		0x86, 0x88, a, b, 0, 0,				// xchg %cl, allowed(%eax)
		0x0f, 0xb6, 0xc1, 0x5d, 0xc3,			// movzbl %cl, %eax; pop %ebp; ret
	};
	const g32 at = macho_local_sym(img, "__ZN15CMaterialSystem14AllowThreadingEbi");
	if (!at || memcmp(G2H(at), was, sizeof was)) return 0;
	// in CMaterialSystem::EndFrame: mov mat_queue_mode, %edi; test %edi, %edi; jns; mov the default, %edi
	const uint8_t pick[] = { 0x8b, 0x78, 0x30, 0x85, 0xff, 0x79, 0x06, 0x8b, 0xbb, (uint8_t)normal, normal >> 8, 0, 0 };
	static const uint8_t threaded[] = { 0xbf, 2, 0, 0, 0, 0x90 };	// mov $2, %edi; nop
	const g32 end = macho_local_sym(img, "__ZN15CMaterialSystem8EndFrameEv");
	uint8_t *mode = end ? memmem(G2H(end), 0x200, pick, sizeof pick) : NULL;
	if (!mode) return 0;
	memcpy(G2H(at + 6), now, sizeof now);			// long nops follow the function
	memcpy(mode + 7, threaded, sizeof threaded);
	return 1;
}

// Left 4 Dead has one more reason for "no". When a model or a texture comes in the middle of
// play, the main thread makes its buffers at once, in the OpenGL context that the drawing
// thread is using. So before it touches the context, it waits until the frame is drawn, the
// way CMaterialSystem::ForceSingleThreaded does. The next frame begins only when it says so.
static g32 material_system, thread_pool, waited_for;
static void wait_for_drawing(void)
{
	enum { JOB = 0x2a2c, STATE = 0xc, RUN_BY = 0x14, QUEUED = 1, RUNNING = 2, YIELD_WAIT = 0x30 };
	const g32 job = material_system && pthread_main_np() ? U32(material_system + JOB) : 0;
	if (!job || (U32(job + STATE) != QUEUED && U32(job + STATE) != RUNNING)) return;
	// the main thread takes jobs itself while it waits, this one too
	if (U32(job + RUN_BY) == cpu_thread_words()[SELF_WORD]) return;
	const g32 pool = U32(thread_pool);
	U32(waited_for) = job;
	gcall(U32(U32(pool) + YIELD_WAIT), 5, pool, waited_for, 1, 1, 0xffffffff);	// CThreadPool::YieldWait
}

static g32 check, write_texels, read_texels, delete_texture;
static void t_check(uint32_t *args, struct hres *r)			// GLMContext::CheckCurrent()
{
	wait_for_drawing();
	if (cpu_thread_words()[CONTEXT_WORD] != U32(A(0) + 0x2b8)) RET(gcall(check, 1, A(0)));
}
static void t_write(uint32_t *args, struct hres *r) { wait_for_drawing(); RET(gcall(write_texels, 4, A(0), A(1), A(2), A(3))); }
static void t_read(uint32_t *args, struct hres *r) { wait_for_drawing(); RET(gcall(read_texels, 3, A(0), A(1), A(2))); }
static void t_delete(uint32_t *args, struct hres *r) { wait_for_drawing(); RET(gcall(delete_texture, 1, A(0))); }
static struct hfn h_check = R("GLMContext::CheckCurrent (valve32 patch)", t_check), h_write = R("CGLMTex::WriteTexels (valve32 patch)", t_write),
	h_read = R("CGLMTex::ReadTexels (valve32 patch)", t_read), h_delete = R("CGLMTex::~CGLMTex (valve32 patch)", t_delete);

static int apply_wait(struct image *img)
{
	thread_pool = macho_find_any("_g_pThreadPool");
	waited_for = low_pages(4096, PROT_READ | PROT_WRITE);
	return thread_pool && (check = patch_take_over(img, "__ZN10GLMContext12CheckCurrentEv", &h_check)) &&
		(write_texels = patch_take_over(img, "__ZN7CGLMTex11WriteTexelsEP14GLMTexLockDescbb", &h_write)) &&
		(read_texels = patch_take_over(img, "__ZN7CGLMTex10ReadTexelsEP14GLMTexLockDescb", &h_read)) &&
		(delete_texture = patch_take_over(img, "__ZN7CGLMTexD2Ev", &h_delete));
}

static int apply_portal2(struct image *img) { return apply(img, 0x2b81, 0x2a78); }
static int apply_l4d(struct image *img)
{
	material_system = macho_local_sym(img, "_g_MaterialSystem");
	return material_system && apply(img, 0x2a29, 0x2968);
}

#define THREADS(name, hash, title, function) \
	const struct guest_patch name = { .library = "materialsystem.dylib", .sha256 = hash, .game = title, \
		.what = "drawing runs on a thread of its own", .apply = function }
THREADS(patch_portal2_threads, "04a4f0433979c533fd1b5d7691bc7af5d65cb2affbd132723f44cb4749a7df96", "Portal 2", apply_portal2);
THREADS(patch_l4d_threads, "7e73e7895a5c2444296ec663f2ab8952fafa169c1ff28582bda4d98aec9281d6", "Left 4 Dead", apply_l4d);

const struct guest_patch patch_l4d_context = { .library = "shaderapidx9.dylib", .sha256 = "d6ca1e2cfb147dda5e155d6dff2ac9ce85b6372321e1796889aaa2d66eca658b",
	.game = "Left 4 Dead", .what = "one thread at a time uses OpenGL", .apply = apply_wait };
