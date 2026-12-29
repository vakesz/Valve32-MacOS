#include <pthread.h>
// valve32 — run 32-bit i386 Mac programs on Apple Silicon.
//   valve32 [-v] [--trace name,name] [--as path] [-L dir]... program [args...]
//   valve32 [-v] -L dir --tier0-test dylib
#include "valve32.h"
#include "thunks.h"
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <limits.h>
#include <time.h>
#include <sys/mman.h>
#include <mach-o/dyld.h>
#include <CoreFoundation/CoreFoundation.h>

int verbose, playing_goldsrc, quiet, muted;
extern int trace_calls, unresolved_count;
extern const char *trace_only;
g32 g_argv, g_envp, g_apple, g_progname;
int g_argc;
extern char **environ;
void set_exe_path(const char *p);

void die(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "[valve32] fatal: ");
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	_exit(1);
}

static g32 guest_strv(char **v, int n)
{
	g32 arr = gcalloc((uint32_t)n + 1, 4);
	for (int i = 0; i < n; i++) ((g32 *)G2H(arr))[i] = gstrdup(v[i]);
	return arr;
}

static const char *as;
static void setup_process(int argc, char **argv)
{
	char rp[PATH_MAX];
	if (!realpath(argv[0], rp)) snprintf(rp, sizeof rp, "%s", argv[0]);
	// --as <path>: where the program is told it was started from.
	// A game whose depot lost its launcher stub can run another game's
	// identical stub (hl2_osx) while finding its own folder.
	if (as) {
		snprintf(rp, sizeof rp, "%s", as);
		LOG("the program is told it is %s\n", rp);
	}
	set_exe_path(rp);
	int ne = 0;
	while (environ[ne]) ne++;
	g_argc = argc;
	g_argv = guest_strv(argv, argc);
	if (as) ((g32 *)G2H(g_argv))[0] = gstrdup(rp);	// the program's argv[0] only
	g_envp = guest_strv(environ, ne);
	char ex[PATH_MAX + 20];
	snprintf(ex, sizeof ex, "executable_path=%s", rp);
	char *ap[1] = { ex };
	g_apple = guest_strv(ap, 1);
	const char *leaf = strrchr(argv[0], '/');
	g_progname = gstrdup(leaf ? leaf + 1 : argv[0]);
}

static int tier0_test(char *path)
{
	char *av[1] = { path };
	setup_process(1, av);
	struct image *img = macho_load(path);
	fprintf(stderr, "[valve32] loaded %s, %d unresolved imports\n", path, unresolved_count);
	macho_run_initializers(img);
	fprintf(stderr, "[valve32] initializers done\n");

	g32 ft = macho_sym(img, "_Plat_FloatTime");
	double t0 = gcall_fp(ft, 0);
	usleep(250000);
	double t1 = gcall_fp(ft, 0);
	fprintf(stderr, "[valve32] Plat_FloatTime: %.6f -> %.6f (slept 0.25 s, delta %.3f)\n", t0, t1, t1 - t0);

	g32 msg = macho_sym(img, "_Msg");
	g32 fmt = gstrdup("Msg from 32-bit tier0: %s %d %.2f\n");
	g32 s = gstrdup("hello");
	double pi = 3.14159;
	uint32_t pw[2];
	memcpy(pw, &pi, 8);
	uint32_t a[5] = { fmt, s, 42, pw[0], pw[1] };
	gcallv(msg, 5, a, NULL);
	fflush(stdout);
	return 0;
}

// Foo.app -> Foo.app/Contents/MacOS/<CFBundleExecutable>
static int bundle_executable(const char *path, char *out, size_t n)
{
	size_t l = strlen(path);
	while (l && path[l - 1] == '/') l--;
	if (l < 4 || strncmp(path + l - 4, ".app", 4)) return 0;
	char plist[PATH_MAX];
	snprintf(plist, sizeof plist, "%.*s/Contents/Info.plist", (int)l, path);
	CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)plist, (CFIndex)strlen(plist), false);
	CFReadStreamRef st = CFReadStreamCreateWithFile(NULL, url);
	CFRelease(url);
	if (!st || !CFReadStreamOpen(st)) die("%s: cannot read Contents/Info.plist", path);
	CFPropertyListRef pl = CFPropertyListCreateWithStream(NULL, st, 0, kCFPropertyListImmutable, NULL, NULL);
	CFReadStreamClose(st);
	CFRelease(st);
	CFStringRef name = pl ? CFDictionaryGetValue(pl, CFSTR("CFBundleExecutable")) : NULL;
	char nm[256];
	if (!name || !CFStringGetCString(name, nm, sizeof nm, kCFStringEncodingUTF8)) die("%s: no CFBundleExecutable", path);
	snprintf(out, n, "%.*s/Contents/MacOS/%s", (int)l, path, nm);
	CFRelease(pl);
	return 1;
}

// Our 32-bit runtime library (guest/libvalve32rt.dylib) fills in what the old
// libstdc++/libgcc provided as 32-bit code. It lives next to the engine.
static void load_runtime(void)
{
	char self[PATH_MAX], exe[PATH_MAX], rt[PATH_MAX];
	uint32_t n = sizeof self;
	if (_NSGetExecutablePath(self, &n)) die("cannot find own path");
	if (!realpath(self, exe)) snprintf(exe, sizeof exe, "%s", self);	// wrappers run a symlink to us
	char *slash = strrchr(exe, '/');
	*slash = 0;
	snprintf(rt, sizeof rt, "%s/guest/libvalve32rt.dylib", exe);
	if (!macho_load(rt)) die("cannot load %s (run make)", rt);
	snprintf(rt, sizeof rt, "%s/guest/libvalve32cxx.dylib", exe);	// C++ exceptions + RTTI
	if (!macho_load(rt)) die("cannot load %s (run make)", rt);
	snprintf(rt, sizeof rt, "%s/guest/libvalve32cxx2.dylib", exe);	// LLVM libc++ (/usr/lib/libc++.1.dylib)
	if (!macho_load(rt)) die("cannot load %s (run make)", rt);
	snprintf(rt, sizeof rt, "%s/guest/libvalve32ios.dylib", exe);	// iostreams
	if (!macho_load(rt)) die("cannot load %s (run make)", rt);
}

// Enter an LC_UNIXTHREAD executable at "start" with the stack the kernel
// would build: esp -> argc, argv[], 0, envp[], 0, apple[], 0. A 3-byte shim
// drops the return address gcall pushes, then jumps to start. start never
// returns; it calls exit().
static void run_entry(g32 entry)
{
	uint32_t na = 0, ne = 0, np = 0;
	while (((g32 *)G2H(g_argv))[na]) na++;
	while (((g32 *)G2H(g_envp))[ne]) ne++;
	while (((g32 *)G2H(g_apple))[np]) np++;
	uint32_t n = 1 + na + 1 + ne + 1 + np + 1;
	uint32_t *v = calloc(n, 4), k = 0;
	v[k++] = na;
	for (uint32_t j = 0; j < na; j++) v[k++] = ((g32 *)G2H(g_argv))[j];
	k++;
	for (uint32_t j = 0; j < ne; j++) v[k++] = ((g32 *)G2H(g_envp))[j];
	k++;
	for (uint32_t j = 0; j < np; j++) v[k++] = ((g32 *)G2H(g_apple))[j];
	k++;
	g32 shim = low_pages(16, PROT_READ | PROT_WRITE | PROT_EXEC);
	uint8_t *p = G2H(shim);
	int32_t rel = (int32_t)(entry - (shim + 8));
	p[0] = 0x83; p[1] = 0xc4; p[2] = 0x04;		// add $4, %esp
	p[3] = 0xe9; memcpy(p + 4, &rel, 4);		// jmp start
	LOG("entering %#x with %u args\n", entry, na);
	gcallv(shim, (int)n, v, NULL);
	die("start returned");
}

static void *churn_thread(void *fn) { gcall((g32)(uintptr_t)fn, 1, 1); return NULL; }

// The drawing changes in src/ are made for and tested with Valve's own games on this engine.
static int goldsrc_game(int n, char **v)
{
	if (n < 1) return 0;
	const char *leaf = strrchr(v[0], '/');
	if (strcmp(leaf ? leaf + 1 : v[0], "hl_osx")) return 0;
	static const struct { const char *folder; int game; } games[] = {
		{ "cstrike", CS16 }, { "valve", HALF_LIFE }, { "tfc", TFC }, { "dod", DOD }, { "dmc", DMC }, { "gearbox", OPPOSING_FORCE },
		{ "ricochet", RICOCHET }, { "bshift", BLUE_SHIFT }, { "czero", CONDITION_ZERO }, { "czeror", DELETED_SCENES },
	};
	for (int k = 1; k + 1 < n; k++) {
		if (strcmp(v[k], "-game")) continue;
		for (size_t g = 0; g < sizeof games / sizeof *games; g++) if (!strcmp(v[k + 1], games[g].folder)) return games[g].game;
		return 0;
	}
	return HALF_LIFE;	// without -game it is Half-Life
}
extern int valve32_fast_present __attribute__((weak_import));	// present.c, a library of its own

static char **own_args;		// as this run got them: Valve32's options, the program, its arguments
static int own_options;		// how many come before the program's arguments

// see patches.h
void restart_program(const char *command_line)
{
	char self[PATH_MAX];
	uint32_t size = sizeof self;
	if (_NSGetExecutablePath(self, &size)) die("cannot find own path");
	char *text = strdup(command_line), *to = text;
	char **v = calloc((size_t)own_options + strlen(text) + 2, sizeof *v);
	if (!text || !v) die("no memory to start again");
	for (int k = 0; k < own_options; k++) v[k] = own_args[k];
	int n = own_options - 1;	// its first word stands for the program, which own_args names
	for (const char *from = text; *from;) {
		while (*from == ' ') from++;
		if (!*from) break;
		char *word = to;
		int quoted = 0;
		for (; *from && (quoted || *from != ' '); from++) {
			if (*from == '"') quoted = !quoted;
			else *to++ = *from;
		}
		if (*from) from++;		// before the end mark, which may land on it
		*to++ = 0;
		if (n >= own_options) v[n] = word;
		n++;
	}
	fprintf(stderr, "[valve32] starting again: %s\n", command_line);
	fflush(NULL);
	// what stays open and blocked would reach the new run
	for (int fd = getdtablesize() - 1; fd > 2; fd--) fcntl(fd, F_SETFD, FD_CLOEXEC);
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	execv(self, v);
	die("cannot start again: %s", strerror(errno));
}

int main(int argc, char **argv)
{
	int i = 1;
	quiet = getenv("VALVE32_QUIET") != NULL;
	muted = quiet || getenv("VALVE32_MUTE");
	// SDL looks for game controllers every three seconds and waits 1 ms for an answer.
	// It never gets one: see the HID manager in apple2.m
	setenv("SDL_JOYSTICK_HIDAPI", "0", 0);
	char *tier0 = NULL, *deps = NULL, *selftest = NULL;
	int selftest_gl = 0, selftest_source_gl = 0;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-v")) verbose = 1;
		else if (!strcmp(argv[i], "--trace") && i + 1 < argc) trace_calls = 1, trace_only = argv[++i];
		else if (!strcmp(argv[i], "--as") && i + 1 < argc) as = argv[++i];
		else if (!strcmp(argv[i], "-L") && i + 1 < argc) macho_add_search_dir(argv[++i]);
		else if (!strcmp(argv[i], "--tier0-test") && i + 1 < argc) tier0 = argv[++i];
		else if (!strcmp(argv[i], "--deps") && i + 1 < argc) deps = argv[++i];
		else if (!strcmp(argv[i], "--selftest") && i + 1 < argc) selftest = argv[++i];
		else if (!strcmp(argv[i], "--selftest-gl")) selftest_gl = 1;
		else if (!strcmp(argv[i], "--selftest-source-gl")) selftest_source_gl = 1;
		else die("unknown option %s", argv[i]);
	}
	if (selftest_gl && selftest_source_gl) die("cannot combine --selftest-gl and --selftest-source-gl");
	if (i >= argc && !tier0 && !deps && !selftest && !selftest_source_gl) die("usage: valve32-engine [-v] [--trace names] [-L dir] program [args...]");
	playing_goldsrc = selftest_gl ? CS16 : goldsrc_game(argc - i, argv + i);
	if (&valve32_fast_present) valve32_fast_present = playing_goldsrc != 0;
	low_init();
	cpu_init();
	thunks_init();
	load_runtime();
	if (tier0) return tier0_test(tier0);
	if (selftest_source_gl && !selftest) return gl_source_batch_test() ? 0 : 1;
	if (selftest) {
		char *av[1] = { selftest };
		setup_process(1, av);
		struct image *img = macho_load(selftest);
		int f = (int)gcall(macho_sym(img, "_test_flat"), 1, 5);
		fprintf(stderr, "test_flat(5) = %d (want 6)\n", f);
		int n = (int)gcall(macho_sym(img, "_test_nested"), 1, 5);
		fprintf(stderr, "test_nested(5) = %d (want 13)\n", n);
		int d = (int)gcall(macho_sym(img, "_test_deep"), 1, 3);
		fprintf(stderr, "test_deep(3) = %d (want 104)\n", d);
		struct timespec t0, t1;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		gcall(macho_sym(img, "_test_bench"), 1, 1000000);
		clock_gettime(CLOCK_MONOTONIC, &t1);
		double host_ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 1e6;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		gcall(macho_sym(img, "_test_bench_guest"), 1, 1000000);
		clock_gettime(CLOCK_MONOTONIC, &t1);
		double guest_ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 1e6;
		fprintf(stderr, "guest->host call: %.0f ns each; guest->guest call: %.1f ns each\n", host_ns, guest_ns);
		// address space reuse: 40 GB of big blocks, a churning mixed heap,
		// and 2000 short threads with 8 MB guest stacks each
		for (int k = 0; k < 40000; k++) gfree(gmalloc(1 << 20));
		static g32 keep[1024];
		for (int k = 0; k < 1000000; k++) {
			int j = (int)(arc4random() % 1024);
			gfree(keep[j]);
			uint32_t sz = arc4random() % 4 ? arc4random() % 4096 : arc4random() % (4 << 20);
			keep[j] = gmalloc(sz);
			*(uint8_t *)G2H(keep[j]) = 1;
		}
		for (int k = 0; k < 1024; k++) { gfree(keep[k]); keep[k] = 0; }
		g32 flat = macho_sym(img, "_test_flat");
		for (int k = 0; k < 2000; k++) {
			pthread_t t;
			pthread_create(&t, NULL, churn_thread, (void *)(uintptr_t)flat);
			pthread_join(t, NULL);
		}
		fprintf(stderr, "allocator churn: ok\n");
		int cg = (int)gcall(macho_sym(img, "_test_cg"), 0);
		fprintf(stderr, "CoreGraphics types: %s\n", cg ? "ok" : "WRONG");
		if (!cg) return 1;
		char ex[PATH_MAX];
		snprintf(ex, sizeof ex, "%s", selftest);
		strcpy(strrchr(ex, '/') + 1, "extest.dylib");
		struct image *xi = macho_load(ex);
		int e1 = (int)gcall(macho_sym(xi, "_test_throw_int"), 0);
		int e2 = (int)gcall(macho_sym(xi, "_test_throw_deep"), 0);
		int e3 = (int)gcall(macho_sym(xi, "_test_rethrow"), 0);
		int e4 = (int)gcall(macho_sym(xi, "_test_dynamic_cast"), 0);
		fprintf(stderr, "exceptions: int %d (7), deep %d (42), rethrow %d (5), dynamic_cast %d (1)\n", e1, e2, e3, e4);
		if (!(e1 == 7 && e2 == 42 && e3 == 5 && e4 == 1)) return 1;
		if (!fastlibc_test()) return 1;
		fprintf(stderr, "libc functions in guest code: ok\n");
		if (!curl_test()) return 1;
		if (!selftest_gl) fprintf(stderr, "OpenGL: not tested (valve32 selftest gl does that)\n");
		else if (!gl_batch_test()) return 1;
		if (selftest_source_gl && !gl_source_batch_test()) return 1;
		return !(f == 6 && n == 13 && d == 104);
	}
	if (deps) {	// load the tree, report what is missing, run nothing
		char *av[1] = { deps };
		setup_process(1, av);
		macho_load(deps);
		fprintf(stderr, "[valve32] %d unresolved imports\n", unresolved_count);
		return 0;
	}
	own_options = i + 1;
	own_args = calloc((size_t)argc + 1, sizeof *own_args);
	if (!own_args) die("no memory");
	memcpy(own_args, argv, (size_t)argc * sizeof *own_args);

	// an .app bundle: run its CFBundleExecutable, look for libraries in its
	// Frameworks folder, and make it the guest's main bundle
	static char exe[PATH_MAX];
	if (bundle_executable(argv[i], exe, sizeof exe)) {
		set_guest_bundle(argv[i]);
		argv[i] = exe;
	}
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s", argv[i]);
	char *slash = strrchr(dir, '/');
	if (slash) {
		*slash = 0;
		char fw[PATH_MAX + 16];
		snprintf(fw, sizeof fw, "%s/../Frameworks", dir);
		macho_add_search_dir(fw);
		macho_add_search_dir(dir);
	}

	setup_process(argc - i, argv + i);
	struct image *img = macho_load(argv[i]);
	if (!img) die("cannot load %s", argv[i]);
	low_exe_placed(0);	// a position-independent program: nothing is fixed below EXE_ZONE
	g32 entry = macho_entry(img), mainfn = macho_main(img);
	if (!entry && !mainfn) die("%s has no entry point", argv[i]);
	// dyld fills in the crt1 globals an executable defines
	g32 a;
	if ((a = macho_sym(img, "_NXArgc"))) *(int32_t *)G2H(a) = g_argc;
	if ((a = macho_sym(img, "_NXArgv"))) *(g32 *)G2H(a) = g_argv;
	if ((a = macho_sym(img, "_environ"))) *(g32 *)G2H(a) = g_envp;
	if ((a = macho_sym(img, "___progname"))) *(g32 *)G2H(a) = g_progname;
	extern void valve32_early_app(void);	// objc.m
	valve32_early_app();
	macho_run_initializers(img);
	guestprof_start();
	playtrace_start();
	if (mainfn) {		// LC_MAIN: dyld calls main(argc, argv, envp, apple) and exits with its result
		LOG("calling main at %#x\n", mainfn);
		int rc = (int)gcall(mainfn, 4, (uint32_t)g_argc, g_argv, g_envp, g_apple);
		extern void run_guest_atexit(void);
		run_guest_atexit();
		fflush(NULL);
		exit(rc);
	}
	run_entry(entry);
}
