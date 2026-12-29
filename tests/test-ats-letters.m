// Exercise the ATSUI thunks with and without the prepared letters. No game needed.
#include "../src/engine/ats.m"
#include <sys/mman.h>

int verbose;
void die(const char *fmt, ...) { (void)fmt; abort(); }

struct result {
	uint8_t records[14 * 16];
	g32 count;
	float screen[40], ideal[24];
	int16_t image[4];
	int32_t bounds[4];
	uint8_t pixels[32 * 32 * 4];
};
static struct result *out;
static g32 *array;

g32 gcalloc(uint32_t n, uint32_t size)
{
	assert(n * size <= sizeof out->records);
	memset(out->records, 0, sizeof out->records);
	return H2G(out->records);
}

static void letter(struct style *s, UniChar ch, CGContextRef c, bool check)
{
	struct layout l = { .text = &ch, .len = 1, .style = s, .ctx = c };
	layouts[0] = &l;
	styles[0] = s;
	struct hres r;
	CGContextClearRect(c, CGRectMake(0, 0, 32, 32));
	t_ATSUDirectGetLayoutDataArrayPtrFromTextLayout((g32[]){ LBASE, 0, 100, H2G(array), H2G(&out->count) }, &r);
	t_ATSUGlyphGetScreenMetrics((g32[]){ SBASE, 4, *array, 14, 0, 0, H2G(out->screen) }, &r);
	if (check) {
		t_ATSUGlyphGetIdealMetrics((g32[]){ SBASE, 4, *array, 14, H2G(out->ideal) }, &r);
		g32 b = H2G(out->bounds);
		t_ATSUGetUnjustifiedBounds((g32[]){ LBASE, 0, 1, b, b+4, b+8, b+12 }, &r);
	}
	t_ATSUMeasureTextImage((g32[]){ LBASE, 0, 1, 0, 8<<16, H2G(out->image) }, &r);
	t_ATSUDrawText((g32[]){ LBASE, 0, 1, 0, 8<<16 }, &r);
	if (check && ch == 'A') assert(!!l.queue == (main_thread() && nahead && !memcmp(s->rgb, ahead[0]->style.rgb, sizeof s->rgb)));
	forget_line(&l);
	layouts[0] = NULL;
}

static struct result reference[256];
static void compare(struct style *s, CGContextRef c, bool save, bool fault)
{
	for (UniChar ch = 32; ch <= 255; ch++) {
		letter(s, ch, c, true);
		if (save) reference[ch] = *out;
		if (fault && ch == 'A') out->screen[0]++;
		if (memcmp(out, &reference[ch], sizeof *out)) {
			fprintf(stderr, "ATS mismatch font %u size %g U+%04X\n", s->font, s->size, ch);
			exit(1);
		}
	}
}

static void *off_main(void *ctx)
{
	@autoreleasepool {
		struct style *s = ctx;
		CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
		CGContextRef c = CGBitmapContextCreate(out->pixels, 32, 32, 8, 128, space, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
		// Off-main drawing deliberately omits the main-thread coverage adjustment.
		unsigned saved = nahead;
		nahead = 0;
		compare(s, c, true, false);
		nahead = saved;
		compare(s, c, false, false);
		CGContextRelease(c);
		CGColorSpaceRelease(space);
		forget_fonts();
	}
	return NULL;
}

static int order(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}
static void clear_lines(void)
{
	for (unsigned i = 0; i < 1024; i++) if (kept_lines[i].line) {
		CFRelease(kept_lines[i].line);
		kept_lines[i].line = NULL;
	}
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		out = mmap((void *)0x20000000, 16384, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANON, -1, 0);
		assert(out != MAP_FAILED && G2H(H2G(out)) == out);
		array = (g32 *)(out + 1);
		CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
		CGContextRef c = CGBitmapContextCreate(out->pixels, 32, 32, 8, 128, space, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
		struct style cases[] = {
			{ .font = find_font(CFSTR("Arial")), .size = 12, .rgb = {1,1,1} },
			{ .font = find_font(CFSTR("Verdana")), .size = 16, .bold = 1, .rgb = {0.5,1,0.2} },
			{ .font = find_font(CFSTR("Helvetica")), .size = 18.5, .italic = 1, .rgb = {1,0,0} },
			{ .font = find_font(CFSTR("Arial")), .size = 22, .bold = 1, .italic = 1, .rgb = {1,1,1} }
		};
		enum { rounds = 7, count = sizeof cases / sizeof *cases, samples = rounds * count };
		double times[2][2][samples];
		for (int i = 0; i < count; i++) {
			struct style *s = &cases[i];
			assert(s->font);
			draw_ahead(s);
			dispatch_sync(worker, ^{});
			assert(nahead == 1 && prepared(s));
			nahead = 0;
			compare(s, c, true, false);
			nahead = 1;
			compare(s, c, false, argc == 2 && !strcmp(argv[1], "--fault"));
			for (int j = 0; j < rounds; j++) for (int k = 0; k < 2; k++) {
				@autoreleasepool {
					nahead = (j+i+k) % 2;
					clear_lines();
					for (int repeat = 0; repeat < 2; repeat++) {
						uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
						for (UniChar ch = 32; ch <= 126; ch++) letter(s, ch, c, false);
						times[nahead][repeat][i*rounds+j] = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start) / 95000.;
					}
				}
			}
			nahead = 1;
			struct style other = *s;
			other.rgb[0] = 0.125;
			nahead = 0;
			compare(&other, c, true, false);
			nahead = 1;
			compare(&other, c, false, false);
			pthread_t thread;
			assert(!pthread_create(&thread, NULL, off_main, s));
			assert(!pthread_join(thread, NULL));
			check_fonts();
			assert(!nahead);
		}
		dispatch_sync(worker, ^{});
		CGContextRelease(c);
		CGColorSpaceRelease(space);
		puts("ATS records, metrics and pixels match for U+0020..00FF");
		for (int k = 0; k < 2; k++) {
			for (int r = 0; r < 2; r++) qsort(times[k][r], samples, sizeof(double), order);
			printf("%s ASCII median us/letter: first %.2f repeat %.2f\n", k ? "prepared" : "original", times[k][0][samples/2], times[k][1][samples/2]);
		}
	}
	return 0;
}
