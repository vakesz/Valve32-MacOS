// QuickTime, as much as the Left 4 Dead games need to play their movies (the
// intro and the picture behind the menu): 64-bit macOS has no QuickTime at all.
//
// The game opens a movie, gives it an offscreen GWorld, starts it, and then
// asks for each picture by calling UpdateMovie and reading the GWorld's
// pixels. Here an AVPlayer plays the movie, sound included, and UpdateMovie
// copies the picture due now. The game keeps its own clock and only uses the
// movie's to learn when the next picture is due.
#import <AVFoundation/AVFoundation.h>
#include "thunks.h"

#define U32AT(a) (*(uint32_t *)G2H(a))
#define U16AT(a) (*(uint16_t *)G2H(a))

enum { SCALE = 24000 };				// movie time units in a second

// ---- GWorlds: a window port's record as in quickdraw.m ------------------------------------
// +0 'gwld', +4 master pointer (= PixMapHandle) -> +8 PixMap: baseAddr 0, rowBytes 4, bounds 6
enum { G_MASTER = 4, G_PIXMAP = 8, G_SIZE = 64 };

static void t_QTNewGWorld(uint32_t *args, struct hres *r)
{
	// (GWorldPtr *out, OSType format, const Rect *bounds, ctable, device, flags)
	const int w = (int16_t)U16AT(A(2) + 6) - (int16_t)U16AT(A(2) + 2), h = (int16_t)U16AT(A(2) + 4) - (int16_t)U16AT(A(2));
	if (A(1) != 'BGRA' || w <= 0 || h <= 0 || w > 4095) { RET(paramErr); return; }
	const g32 g = gcalloc(1, G_SIZE), pm = g + G_PIXMAP, bits = gmalloc((uint32_t)(w * h * 4));
	for (int i = 0; i < w * h; i++) U32AT(bits + (uint32_t)i * 4) = 0xff000000;
	U32AT(g) = 'gwld';
	U32AT(g + G_MASTER) = pm;
	U32AT(pm) = bits;
	U16AT(pm + 4) = (uint16_t)(0x8000 | (w * 4));
	memcpy(G2H(pm + 6), G2H(A(2)), 8);
	U16AT(pm + 32) = 32;
	U32AT(pm + 38) = 'BGRA';
	U32AT(A(0)) = g;
	RET(0);
}
static void t_DisposeGWorld(uint32_t *args, struct hres *r)
{
	if (A(0)) { gfree(U32AT(A(0) + G_PIXMAP)); gfree(A(0)); }
	RET(0);
}
static void t_GetGWorldPixMap(uint32_t *args, struct hres *r) { RET(A(0) ? A(0) + G_MASTER : 0); }
static void t_true(uint32_t *args, struct hres *r) { (void)args; RET(1); }
static void t_noErr(uint32_t *args, struct hres *r) { (void)args; RET(0); }

// ---- files --------------------------------------------------------------------------------
// The game turns a path into an FSRef, that into an FSSpec, and opens the
// FSSpec. There are no FSSpecs any more: this one carries a number.
static char *opened[16];
static unsigned opens;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
static void t_FSGetCatalogInfo(uint32_t *args, struct hres *r)
{
	// (ref, which, info, name, spec, parent)
	const OSStatus e = FSGetCatalogInfo(G2H(A(0)), A(1), A(2) ? G2H(A(2)) : NULL, A(3) ? G2H(A(3)) : NULL, NULL,
					    A(5) ? G2H(A(5)) : NULL);
	if (!e && A(4)) {
		char path[PATH_MAX];
		if (FSRefMakePath(G2H(A(0)), (UInt8 *)path, sizeof path)) { RET(fnfErr); return; }
		const unsigned n = opens++ % 16;
		free(opened[n]);
		opened[n] = strdup(path);
		memset(G2H(A(4)), 0, 70);
		U16AT(A(4)) = (uint16_t)(n + 1);
	}
	RET(e);
}
#pragma clang diagnostic pop
static void t_OpenMovieFile(uint32_t *args, struct hres *r)
{
	const unsigned n = U16AT(A(0));
	if (!n || n > 16 || !opened[n - 1]) { RET(fnfErr); return; }
	U16AT(A(1)) = (uint16_t)n;
	RET(0);
}

// ---- movies -------------------------------------------------------------------------------
struct movie {
	AVPlayer *player;
	AVPlayerItemVideoOutput *out;
	double rate;				// pictures in a second
	int duration, w, h;
	g32 world;
};
static struct movie movies[16];			// a Movie is its place here, from 1
static int error;

static struct movie *movie_of(uint32_t m)
{
	struct movie *v = m && m <= 16 && movies[m - 1].player ? &movies[m - 1] : NULL;
	error = v ? 0 : invalidMovie;
	return v;
}

static void on_main(void (^what)(void))
{
	if ([NSThread isMainThread]) what();
	else dispatch_async(dispatch_get_main_queue(), what);
}

static void t_NewMovieFromFile(uint32_t *args, struct hres *r)
{
	// (Movie *out, refnum, resid, name, flags, changed)
	const unsigned n = A(1) & 0xffff;
	unsigned i = 0;
	while (i < 16 && movies[i].player) i++;
	U32AT(A(0)) = 0;
	if (i == 16 || !n || n > 16 || !opened[n - 1]) { RET(error = couldNotResolveDataRef); return; }
	@autoreleasepool {
		NSURL *url = [NSURL fileURLWithFileSystemRepresentation:opened[n - 1] isDirectory:NO relativeToURL:nil];
		AVURLAsset *asset = [AVURLAsset URLAssetWithURL:url options:nil];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
		AVAssetTrack *track = [asset tracksWithMediaType:AVMediaTypeVideo].firstObject;
#pragma clang diagnostic pop
		if (!track) { RET(error = couldNotResolveDataRef); return; }
		struct movie *m = &movies[i];
		m->w = (int)track.naturalSize.width;
		m->h = (int)track.naturalSize.height;
		m->rate = track.nominalFrameRate > 0 ? (double)track.nominalFrameRate : 24;
		m->duration = (int)(CMTimeGetSeconds(asset.duration) * SCALE);
		m->world = 0;
		m->out = [[AVPlayerItemVideoOutput alloc] initWithPixelBufferAttributes:@{
			(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA) }];
		AVPlayerItem *item = [AVPlayerItem playerItemWithAsset:asset];
		[item addOutput:m->out];
		m->player = [[AVPlayer alloc] initWithPlayerItem:item];
		m->player.actionAtItemEnd = AVPlayerActionAtItemEndPause;
		m->player.preventsDisplaySleepDuringVideoPlayback = NO;
		m->player.muted = quiet;
	}
	U32AT(A(0)) = i + 1;
	RET(error = 0);
}
static void t_DisposeMovie(uint32_t *args, struct hres *r)
{
	struct movie *m = movie_of(A(0));
	if (m) {
		AVPlayer *player = m->player;
		AVPlayerItemVideoOutput *out = m->out;
		memset(m, 0, sizeof *m);
		on_main(^{ [player pause]; [player release]; [out release]; });
	}
	RET(0);
}
static void t_StartMovie(uint32_t *args, struct hres *r)
{
	struct movie *m = movie_of(A(0));
	if (m) { AVPlayer *player = m->player; on_main(^{ [player play]; }); }
	RET(0);
}
static void t_StopMovie(uint32_t *args, struct hres *r)
{
	struct movie *m = movie_of(A(0));
	if (m) { AVPlayer *player = m->player; on_main(^{ [player pause]; }); }
	RET(0);
}
static void t_SetMovieTimeValue(uint32_t *args, struct hres *r)
{
	struct movie *m = movie_of(A(0));
	if (m) {
		AVPlayer *player = m->player;
		const CMTime t = CMTimeMake((int32_t)A(1), SCALE);
		// a movie that has just been started is where the game wants it already
		if (fabs(CMTimeGetSeconds(player.currentTime) - CMTimeGetSeconds(t)) > 0.2)
			on_main(^{ [player seekToTime:t toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero]; [player play]; });
	}
	RET(0);
}
static void t_SetMovieVolume(uint32_t *args, struct hres *r)
{
	struct movie *m = movie_of(A(0));		// 8.8 fixed point, negative is silent
	const int v = (int16_t)A(1);
	if (m) m->player.volume = v <= 0 ? 0 : v >= 256 ? 1 : (float)v / 256;
	RET(0);
}
static void t_SetMovieGWorld(uint32_t *args, struct hres *r)
{
	struct movie *m = movie_of(A(0));
	if (m) m->world = A(1);
	RET(0);
}
static void t_UpdateMovie(uint32_t *args, struct hres *r)
{
	struct movie *m = movie_of(A(0));
	if (m && m->world) @autoreleasepool {
		const CMTime now = m->player.currentTime;
		CVPixelBufferRef pic = [m->out hasNewPixelBufferForItemTime:now] ?
			[m->out copyPixelBufferForItemTime:now itemTimeForDisplay:NULL] : NULL;
		if (pic) {
			const g32 pm = m->world + G_PIXMAP;
			const size_t row = U16AT(pm + 4) & 0x7fff, lines = (size_t)((int16_t)U16AT(pm + 10) - (int16_t)U16AT(pm + 6));
			CVPixelBufferLockBaseAddress(pic, kCVPixelBufferLock_ReadOnly);
			const uint8_t *from = CVPixelBufferGetBaseAddress(pic);
			const size_t step = CVPixelBufferGetBytesPerRow(pic);
			const size_t n = MIN(row, CVPixelBufferGetWidth(pic) * 4), h = MIN(lines, CVPixelBufferGetHeight(pic));
			uint8_t *to = G2H(U32AT(pm));
			for (size_t y = 0; y < h; y++) memcpy(to + y * row, from + y * step, n);
			CVPixelBufferUnlockBaseAddress(pic, kCVPixelBufferLock_ReadOnly);
			CVPixelBufferRelease(pic);
		}
	}
	RET(error);
}
static void t_GetMovieNaturalBoundsRect(uint32_t *args, struct hres *r)
{
	struct movie *m = movie_of(A(0));
	const uint16_t rect[4] = { 0, 0, m ? (uint16_t)m->h : 0, m ? (uint16_t)m->w : 0 };
	memcpy(G2H(A(1)), rect, sizeof rect);
	RET(0);
}
static void t_GetMovieNextInterestingTime(uint32_t *args, struct hres *r)
{
	// (movie, flags, ntypes, types, time, rate, *time, *duration): when the next picture is due
	enum { nextTimeEdgeOK = 1 << 14 };
	struct movie *m = movie_of(A(0));
	int next = -1;
	const int t = (int32_t)A(4);
	if (m) {
		const double each = SCALE / m->rate;
		next = A(1) & nextTimeEdgeOK && t <= 0 ? 0 : (int)(each * (floor(t / each) + 1));
		if (next <= t && t > 0) next = (int)(each * (floor(t / each) + 2));	// rounded down
		if (next >= m->duration) { next = -1; error = invalidTime; }
	}
	if (A(6)) U32AT(A(6)) = (uint32_t)next;
	if (A(7)) U32AT(A(7)) = m ? (uint32_t)(SCALE / m->rate) : 0;
	RET(0);
}
static void t_GetMovieTimeScale(uint32_t *args, struct hres *r) { (void)args; RET(SCALE); }
static void t_GetMovieDuration(uint32_t *args, struct hres *r) { struct movie *m = movie_of(A(0)); RET(m ? m->duration : 0); }
static void t_GetMoviePreferredRate(uint32_t *args, struct hres *r) { (void)args; RET(1 << 16); }
static void t_GetMoviesError(uint32_t *args, struct hres *r) { (void)args; RET(error); }
static void t_Fix2Long(uint32_t *args, struct hres *r) { RET(((int32_t)A(0) + 0x8000) >> 16); }
static void t_QTAudioContextCreate(uint32_t *args, struct hres *r) { U32AT(A(3)) = gcalloc(1, 16); RET(0); }
static void t_QTAudioContextRelease(uint32_t *args, struct hres *r) { gfree(A(0)); RET(0); }

static struct hfn movie[] = {
	R("_EnterMovies", t_noErr), R("_ExitMovies", t_noErr), R("_GetMoviesError", t_GetMoviesError),
	R("_FSGetCatalogInfo", t_FSGetCatalogInfo), R("_OpenMovieFile", t_OpenMovieFile), R("_CloseMovieFile", t_noErr),
	R("_NewMovieFromFile", t_NewMovieFromFile), R("_DisposeMovie", t_DisposeMovie),
	R("_StartMovie", t_StartMovie), R("_StopMovie", t_StopMovie), R("_MoviesTask", t_noErr), R("_UpdateMovie", t_UpdateMovie),
	R("_SetMovieTimeValue", t_SetMovieTimeValue), R("_SetMovieVolume", t_SetMovieVolume), R("_SetMovieGWorld", t_SetMovieGWorld),
	R("_SetMovieAudioContext", t_noErr), R("_GetMovieNaturalBoundsRect", t_GetMovieNaturalBoundsRect),
	R("_GetMovieNextInterestingTime", t_GetMovieNextInterestingTime), R("_GetMovieTimeScale", t_GetMovieTimeScale),
	R("_GetMovieDuration", t_GetMovieDuration), R("_GetMoviePreferredRate", t_GetMoviePreferredRate),
	R("_QTAudioContextCreateForAudioDevice", t_QTAudioContextCreate), R("_QTAudioContextRelease", t_QTAudioContextRelease),
	R("_QTNewGWorld", t_QTNewGWorld), R("_DisposeGWorld", t_DisposeGWorld), R("_GetGWorldPixMap", t_GetGWorldPixMap),
	R("_SetGWorld", t_noErr), R("_LockPixels", t_true), R("_UnlockPixels", t_noErr),
	R("_QTSetPixMapHandleGammaLevel", t_noErr), R("_QTSetPixMapHandleRequestedGammaLevel", t_noErr),
	R("_Fix2Long", t_Fix2Long),
};

void thunks_movie_init(void) { REGISTER(movie); }
