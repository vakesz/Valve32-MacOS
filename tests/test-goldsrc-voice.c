// The conversion of voices against the engine's own steps, in the same precision. No game needed.
#define TEST_VOICE
#include "../src/patches/goldsrc_voice.c"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// Voice_AddIncomingData, 0x27c to 0x3fd
static int engine(const int16_t *in, int count, double *place, int16_t *out)
{
	volatile double kept, whole;
	const double step = 11025.0f / 11025.0f, end = count - 1;
	long double at = *place;
	int made = 0;
	while (!(at >= end)) {
		kept = (double)at;
		const int i = (int)at;
		whole = floor(kept);
		const long double part = (long double)kept - whole;
		out[made++] = (int16_t)(((long double)in[i + 1] - in[i]) * part + in[i]);
		at = (long double)step + kept;
	}
	kept = (double)at;
	whole = floor(kept);
	*place = (double)((long double)kept - whole);
	return made;
}

int main(void)
{
	static int16_t in[SAMPLES], a[SAMPLES], b[SAMPLES];
	double pa = 0.999, pb = pa;		// where a channel starts
	uint64_t was = 0, now = 0, samples = 0;
	srandom(1);
	for (int round = 0; round < 20000; round++) {
		static const double starts[] = { 0, 0.999, 0.5, 0.25, 0.001, 1 - 0x1p-53, 0x1p-60, 1 - 0x1p-40 };
		if (round % 50 == 0) pa = pb = round % 100 ? starts[round / 100 % 8] : (double)random() / 0x7fffffff;
		const int count = round % 7 ? (int)(random() % 2048) : (int)(random() % 4), loud = 1 << random() % 16;
		for (int i = 0; i < count; i++) in[i] = (int16_t)(random() % (2 * loud) - loud);
		if (round % 11 == 0) for (int i = 0; i < count; i++) in[i] = (int16_t)(in[i] / 1000 * 1000);
		uint64_t t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
		const int na = engine(in, count, &pa, a);
		was += clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t, t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
		const int nb = resample(in, count, &pb, b);
		now += clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t, samples += (unsigned)na;
		if (na != nb || memcmp(a, b, (size_t)na * 2) || memcmp(&pa, &pb, 8)) { printf("voice: round %d differs (%d and %d samples, %.17g and %.17g)\n", round, na, nb, pa, pb); return 1; }
	}
	printf("voice: %llu samples the same, %.1f ns each instead of %.1f\n", samples, (double)now / samples, (double)was / samples);
	return 0;
}
