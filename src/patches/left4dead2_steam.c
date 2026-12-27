// Left 4 Dead 2: is Steam still running?
//
// The menus ask in every frame, also while nothing of them is seen. The answer comes from the
// Steam process, by way of launchd, and takes up to a millisecond. Once a second is enough.
#include "../engine/patches.h"
#include <time.h>

static g32 ask;
static void t_running(uint32_t *args, struct hres *r)
{
	static _Thread_local uint64_t until;
	static _Thread_local uint32_t answer;
	(void)args;
	const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	if (now >= until) {
		answer = (uint32_t)gcall(ask, 0);
		until = now + 1000000000;
	}
	RET(answer);
}
static struct hfn h_running = R("SteamAPI_IsSteamRunning (valve32 patch)", t_running);

static int apply(struct image *img) { return (ask = patch_take_over(img, "_SteamAPI_IsSteamRunning", &h_running)) != 0; }

const struct guest_patch patch_l4d2_steam = { .library = "libsteam_api.dylib", .sha256 = "ec37fb77f51288e11db93b526308b1f166c2803a6b83274a5536e6821c40403c",
	.game = "Left 4 Dead 2", .what = "Steam is asked once a second whether it runs", .apply = apply };
