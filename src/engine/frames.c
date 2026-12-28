// Frame times, for VALVE32_FRAMESTATS=1 and VALVE32_FRAMECSV=<file>: measured where
// every game shows its frame, -[NSOpenGLContext flushBuffer] (see objc.m).
#include "valve32.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static int compare(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

// VALVE32_PLAYTRACE=<file>: what makes play feel smooth or not, one line each with the time:
// F a frame the game finished, S the same frame handed to the screen by the driver's thread,
// M a mouse movement with its age in ms and its size, P bytes that came from the network.
static FILE *trace;
static void trace_screen(void) { fprintf(trace, "S %.6f\n", now()); }
void playtrace_start(void)
{
	const char *path = getenv("VALVE32_PLAYTRACE");
	if (!path || !(trace = fopen(path, "w"))) return;
	setvbuf(trace, NULL, _IOFBF, 1 << 20);
	if (&valve32_on_present) valve32_on_present = trace_screen;
}
void playtrace_mouse(double made, double x, double y)
{
	if (trace) fprintf(trace, "M %.6f %.3f %g %g\n", now(), (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9 - made) * 1000, x, y);
}
void playtrace_packet(int bytes) { if (trace && bytes > 0) fprintf(trace, "P %.6f %d\n", now(), bytes); }

uint32_t frames_shown;
void frame_shown(void)
{
	frames_shown++;
	static int on = -1;
	static double last, started, frames[8192];
	static unsigned count, written;
	static FILE *csv;
	if (on < 0) {
		on = getenv("VALVE32_FRAMESTATS") != NULL;
		const char *path = getenv("VALVE32_FRAMECSV");
		if (on && path) csv = fopen(path, "w");
	}
	if (guestprof_on) guestprof_frame();
	if (trace) {
		fprintf(trace, "F %.6f\n", now());
		if (!(frames_shown % 256)) fflush(trace);
	}
	if (!on) return;
	double t = now();
	if (csv && last) {
		fprintf(csv, "%.9f,%.9f\n", t, (t - last) * 1000);
		if (!(++written % 120)) fflush(csv);
	}
	if (last && count < sizeof frames / sizeof *frames) frames[count++] = (t - last) * 1000;
	last = t;
	if (!started) started = t;
	if (t - started < 5 || !count) return;
	qsort(frames, count, sizeof *frames, compare);
	fprintf(stderr, "[frames] %.1f FPS; median %.2f ms; p99 %.2f ms; max %.2f ms (%u frames)\n",
	        count / (t - started), frames[count / 2], frames[(count - 1) * 99 / 100], frames[count - 1], count);
	count = 0;
	started = t;
}
