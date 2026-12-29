// Streams small texture updates through a pixel buffer. GoldSrc and Source rewrite
// lightmap strips of a texture the GPU is still drawing with (every muzzle flash or
// flickering light), and a plain glTexSubImage2D then blocks Apple's MTGL thread until
// prior draw work drains. Reading the pixels from a buffer object makes the copy
// asynchronous; the texture, its contents and the order of commands stay the same.
// Changes of light maps also go through the GL queue in GoldSrc (gl_lightmaps.c).
#include "thunks.h"
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum { BUFFERS = 64, MAX_BYTES = 4 * 1024 * 1024, MAX_PACKED = 1024 * 1024 };
static os_unfair_lock upload_lock = OS_UNFAIR_LOCK_INIT;
static CGLContextObj known;		// the context the state below describes
static GLint bound, alignment, row_length, skip_rows, skip_pixels, swap_bytes, lsb_first, client_storage;
static GLuint buffers[BUFFERS];
static unsigned next;
static uint8_t packed[MAX_PACKED];	// staging buffer for strided sub-rect uploads

static void learn(CGLContextObj context)
{
	static CGLContextObj owner;	// buffer names belong to a context
	glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
	glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skip_rows);
	glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skip_pixels);
	glGetIntegerv(GL_UNPACK_SWAP_BYTES, &swap_bytes);
	glGetIntegerv(GL_UNPACK_LSB_FIRST, &lsb_first);
	glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
	glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &bound);
	glGetIntegerv(GL_UNPACK_CLIENT_STORAGE_APPLE, &client_storage);
	if (owner != context) { glGenBuffers(BUFFERS, buffers); owner = context; }
	known = context;
}

// Makes data the source of the next uploads, whose pointers count from its start. NULL: no more
void gl_upload_buffer(const void *data, uint32_t size)
{
	glBindBuffer(GL_PIXEL_UNPACK_BUFFER, data ? buffers[next++ % BUFFERS] : 0);
	if (data) glBufferData(GL_PIXEL_UNPACK_BUFFER, size, data, GL_STREAM_DRAW);
}

// Whether pixels are read from the game's memory, row after row
int gl_upload_plain(void)
{
	os_unfair_lock_lock(&upload_lock);
	CGLContextObj context = CGLGetCurrentContext();
	if (context && context != known) learn(context);
	int plain = context && !bound && !row_length && !skip_rows && !skip_pixels && !swap_bytes && !lsb_first && alignment <= 4;
	os_unfair_lock_unlock(&upload_lock);
	return plain;
}

static int texel_bytes(GLenum format, GLenum type)
{
	if (format == GL_RGBA || format == GL_BGRA) {
		if (type == GL_UNSIGNED_BYTE || type == GL_UNSIGNED_INT_8_8_8_8_REV || type == GL_UNSIGNED_INT_8_8_8_8) return 4;
		if (type == GL_UNSIGNED_SHORT) return 8;
	}
	if (format == GL_RGB || format == GL_BGR)
		return type == GL_UNSIGNED_BYTE ? 3 : 0;
	return 0;
}

static void t_glTexSubImage2D(uint32_t *args, struct hres *r)
{
	(void)r;
	GLsizei width = (GLsizei)A(4), height = (GLsizei)A(5);
	const void *pixels = G2H(A(8));
	int texel = A(0) == GL_TEXTURE_2D ? texel_bytes(A(6), A(7)) : 0;
	int stream = 0, plain = 0;
	GLint rl = 0, sr = 0, sp = 0, al = 4, cs = 0;
	const uint64_t total64 = (uint64_t)width * (uint64_t)height * (uint64_t)texel;
	if (texel && A(8) && (!playing_goldsrc || on_main_thread()) && width > 0 && height > 0 &&
	    width <= 2048 && height <= 2048 && total64 <= MAX_BYTES) {
		os_unfair_lock_lock(&upload_lock);
		CGLContextObj context = CGLGetCurrentContext();
		if (context && context != known) learn(context);
		rl = row_length, sr = skip_rows, sp = skip_pixels, al = alignment, cs = client_storage;
		plain = !rl && !sr && !sp;
		stream = context && !bound && !swap_bytes && !lsb_first && al > 0 && (al & (al - 1)) == 0 &&
		         ((size_t)width * (size_t)texel) % (size_t)al == 0 && rl >= 0 && sr >= 0 && sp >= 0 &&
		         (!rl || rl >= width) && (plain || total64 <= MAX_PACKED);
		if (playing_goldsrc && !plain) stream = 0;
		if (!stream) os_unfair_lock_unlock(&upload_lock);
	}
	if (stream) {
		if (playing_goldsrc && plain && al <= 4 && gl_batch_queue_upload(args)) {
			os_unfair_lock_unlock(&upload_lock);
			return;
		}
		if (playing_goldsrc) gl_batch_before("_glTexSubImage2D");	// the queue comes first after all
		const size_t row_bytes = (size_t)width * (size_t)texel;
		const size_t total = row_bytes * (size_t)height;
		const void *src_data = pixels;
		if (!plain) {
			const size_t stride = (((size_t)(rl ? rl : width) * (size_t)texel) + (size_t)al - 1) & ~((size_t)al - 1);
			const uint8_t *src = (const uint8_t *)pixels + (size_t)sr * stride + (size_t)sp * (size_t)texel;
			for (GLsizei y = 0; y < height; y++)
				memcpy(packed + (size_t)y * row_bytes, src + (size_t)y * stride, row_bytes);
			src_data = packed;
			if (rl) glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
			if (sr) glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
			if (sp) glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
		}
		if (cs) glPixelStorei(GL_UNPACK_CLIENT_STORAGE_APPLE, 0);
		gl_upload_buffer(src_data, (uint32_t)total);
		glTexSubImage2D(A(0), (GLint)A(1), (GLint)A(2), (GLint)A(3), width, height, A(6), A(7), NULL);
		gl_upload_buffer(NULL, 0);
		if (cs) glPixelStorei(GL_UNPACK_CLIENT_STORAGE_APPLE, cs);
		if (!plain) {
			if (rl) glPixelStorei(GL_UNPACK_ROW_LENGTH, rl);
			if (sr) glPixelStorei(GL_UNPACK_SKIP_ROWS, sr);
			if (sp) glPixelStorei(GL_UNPACK_SKIP_PIXELS, sp);
		}
		os_unfair_lock_unlock(&upload_lock);
		if (playing_goldsrc) gl_batch_texture_changed();
		return;
	}
	if (playing_goldsrc) gl_batch_before("_glTexSubImage2D");
	glTexSubImage2D(A(0), (GLint)A(1), (GLint)A(2), (GLint)A(3), width, height, A(6), A(7), pixels);
	if (playing_goldsrc) gl_batch_texture_changed();
}

// Track unpack state directly so Source's per-lightmap glPixelStorei does not trigger glGetIntegerv stalls.
static void t_glPixelStorei(uint32_t *args, struct hres *r)
{
	(void)r;
	GLenum pname = A(0);
	GLint param = (GLint)A(1);
	glPixelStorei(pname, param);
	os_unfair_lock_lock(&upload_lock);
	if (known && CGLGetCurrentContext() == known) {
		switch (pname) {
		case GL_UNPACK_ROW_LENGTH: row_length = param; break;
		case GL_UNPACK_SKIP_ROWS: skip_rows = param; break;
		case GL_UNPACK_SKIP_PIXELS: skip_pixels = param; break;
		case GL_UNPACK_ALIGNMENT: alignment = param; break;
		case GL_UNPACK_SWAP_BYTES: swap_bytes = param; break;
		case GL_UNPACK_LSB_FIRST: lsb_first = param; break;
		case GL_UNPACK_CLIENT_STORAGE_APPLE: client_storage = param; break;
		case GL_PACK_ALIGNMENT: case GL_PACK_ROW_LENGTH: case GL_PACK_SKIP_ROWS:
		case GL_PACK_SKIP_PIXELS: case GL_PACK_SWAP_BYTES: case GL_PACK_LSB_FIRST:
			break;
		default: known = NULL; break;
		}
	}
	os_unfair_lock_unlock(&upload_lock);
}
static void t_glPixelStoref(uint32_t *args, struct hres *r)
{
	(void)r;
	float v;
	memcpy(&v, args + 1, 4);
	os_unfair_lock_lock(&upload_lock);
	known = NULL;
	os_unfair_lock_unlock(&upload_lock);
	glPixelStoref(A(0), v);
}
static void t_glPopClientAttrib(uint32_t *args, struct hres *r)
{
	(void)args;
	(void)r;
	os_unfair_lock_lock(&upload_lock);
	known = NULL;
	os_unfair_lock_unlock(&upload_lock);
	gl_buffer_bindings_unknown();
	glPopClientAttrib();
}
static void t_glBindBuffer(uint32_t *args, struct hres *r)
{
	(void)r;
	if (A(0) == GL_PIXEL_UNPACK_BUFFER) {
		os_unfair_lock_lock(&upload_lock);
		if (known && CGLGetCurrentContext() == known) bound = (GLint)A(1);
		else known = NULL;
		os_unfair_lock_unlock(&upload_lock);
	}
	if (!gl_buffer_already_bound(A(0), A(1))) glBindBuffer(A(0), A(1));
	gl_buffer_bound(A(0), A(1));
}

// A new name makes the driver finish all it has been given, 10 ms and more in the middle of
// a fight where a monster of a new kind appears, with a name for each of its textures. So
// the names are asked for in advance. The engine takes every name it uses from here. It
// frees textures only between two levels: a good moment to replace the names it has used.
static int names_freed;

// The same goes for the memory of a texture. The engine draws text from pages of 256 x 256
// and makes another when a new letter finds no room, 1 to 2 ms in the middle of a fight. So
// empty ones are made along with the names (src/patches/goldsrc_text_pages.c).
enum { PAGES = 16, PAGE = 256 };
static GLuint pages[PAGES];
static int pages_left, page_wanted, page_given;
static void make_pages(CGLContextObj context)
{
	static CGLContextObj owner;
	if (owner != context) owner = context, pages_left = 0;
	if (pages_left == PAGES || !gl_upload_plain()) return;
	GLint bound_texture;
	void *empty = calloc(PAGE * PAGE, 4);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound_texture);
	glGenTextures(PAGES - pages_left, pages + pages_left);
	for (; pages_left < PAGES; pages_left++) {
		glBindTexture(GL_TEXTURE_2D, pages[pages_left]);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST), glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE), glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, PAGE, PAGE, 0, GL_RGBA, GL_UNSIGNED_BYTE, empty);
	}
	glBindTexture(GL_TEXTURE_2D, (GLuint)bound_texture);
	free(empty);
}
// The engine makes a page of text between these two calls
void gl_upload_page(int begins) { page_wanted = begins, page_given = 0; }
static void t_glTexImage2D(uint32_t *args, struct hres *r)
{
	(void)r;
	if (page_given && A(0) == GL_TEXTURE_2D && !A(1) && A(2) == GL_RGBA8 && A(3) == PAGE && A(4) == PAGE && !A(5) && A(6) == GL_RGBA && A(7) == GL_UNSIGNED_BYTE) {
		page_given = 0;		// it is as empty as the one the engine sends
		return;
	}
	glTexImage2D(A(0), (GLint)A(1), (GLint)A(2), (GLsizei)A(3), (GLsizei)A(4), (GLint)A(5), A(6), A(7), A(8) ? G2H(A(8)) : NULL);
}
void gl_upload_names_freed(void) { names_freed = 1; }
static void t_glGenTextures(uint32_t *args, struct hres *r)
{
	(void)r;
	enum { NAMES = 2048 };		// the light maps, made once, must be below 8192 (gl_lightmaps.c)
	static CGLContextObj owner;
	static GLuint names[NAMES];
	static GLsizei used;
	const GLsizei count = (GLsizei)A(0);
	CGLContextObj context = playing_goldsrc && on_main_thread() && count > 0 && count <= NAMES ? CGLGetCurrentContext() : NULL;
	if (!context) { glGenTextures(count, G2H(A(1))); return; }
	if (owner != context) {	// kept, so that no later context can be taken for this one
		if (owner) CGLReleaseContext(owner);
		owner = CGLRetainContext(context);
		used = NAMES;
	}
	if (used + count > NAMES || names_freed) glGenTextures(used, names), make_pages(context), used = names_freed = 0;
	if (page_wanted && count == 1 && pages_left) {
		*(uint32_t *)G2H(A(1)) = pages[--pages_left];
		page_given = 1;
		return;
	}
	memcpy(G2H(A(1)), names + used, (size_t)count * sizeof names[0]);
	used += count;
}

static struct hfn uploads[] = {
	R("_glGenTextures", t_glGenTextures), R("_glTexImage2D", t_glTexImage2D),
	R("_glTexSubImage2D", t_glTexSubImage2D), R("_glTexSubImage2DEXT", t_glTexSubImage2D),
	R("_glPixelStorei", t_glPixelStorei), R("_glPixelStoref", t_glPixelStoref),
	R("_glPopClientAttrib", t_glPopClientAttrib),
	R("_glBindBuffer", t_glBindBuffer), R("_glBindBufferARB", t_glBindBuffer),
};
void thunks_gl_upload_init(void) { REGISTER(uploads); }
