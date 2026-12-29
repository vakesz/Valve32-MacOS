// Streams small texture updates through a pixel buffer. GoldSrc rewrites
// lightmap strips of a texture the GPU is still drawing with (every muzzle
// flash), and a plain glTexSubImage2D then blocks until that work is done.
// Reading the pixels from a buffer object makes the copy asynchronous; the
// texture, its contents and the order of commands stay the same.
// Changes of light maps go through the GL queue where they can (gl_lightmaps.c).
// Both are for the GoldSrc games only.
#include "thunks.h"
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum { BUFFERS = 64, MAX_BYTES = 256 * 1024 };
static CGLContextObj known;		// the context the state below describes
static GLint bound, alignment, other;	// other: any nonzero row length, skip or byte order
static GLuint buffers[BUFFERS];
static unsigned next;

static void learn(CGLContextObj context)
{
	static const GLenum names[] = { GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SWAP_BYTES, GL_UNPACK_LSB_FIRST };
	static CGLContextObj owner;	// buffer names belong to a context
	other = 0;
	for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
		GLint v = 0;
		glGetIntegerv(names[i], &v);
		other |= v;
	}
	glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
	glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &bound);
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
	CGLContextObj context = CGLGetCurrentContext();
	if (context && context != known) learn(context);
	return context && !bound && !other && alignment <= 4;
}

static void t_glTexSubImage2D(uint32_t *args, struct hres *r)
{
	(void)r;
	GLsizei width = (GLsizei)A(4), height = (GLsizei)A(5);
	const void *pixels = G2H(A(8));
	int texel = A(7) != GL_UNSIGNED_BYTE ? 0 : A(6) == GL_RGBA || A(6) == GL_BGRA ? 4 : A(6) == GL_RGB || A(6) == GL_BGR ? 3 : 0;
	int stream = 0;
	if (playing_goldsrc && texel && A(8) && on_main_thread() && width > 0 && height > 0 &&
	    width <= 1024 && height <= 1024 && width * height * texel <= MAX_BYTES) {
		CGLContextObj context = CGLGetCurrentContext();
		if (context && context != known) learn(context);
		stream = context && !bound && !other && width * texel % alignment == 0;
	}
	if (stream && alignment <= 4 && gl_batch_queue_upload(args)) return;
	gl_batch_before("_glTexSubImage2D");	// the queue comes first after all
	if (stream) {
		gl_upload_buffer(pixels, (uint32_t)(width * height * texel));
		glTexSubImage2D(A(0), (GLint)A(1), (GLint)A(2), (GLint)A(3), width, height, A(6), A(7), NULL);
		gl_upload_buffer(NULL, 0);
	} else glTexSubImage2D(A(0), (GLint)A(1), (GLint)A(2), (GLint)A(3), width, height, A(6), A(7), pixels);
	gl_batch_texture_changed();
}

// Calls that can change unpack state make the next upload look it up again.
static void t_glPixelStorei(uint32_t *args, struct hres *r) { (void)r; known = NULL; glPixelStorei(A(0), (GLint)A(1)); }
static void t_glPixelStoref(uint32_t *args, struct hres *r) { (void)r; float v; memcpy(&v, args + 1, 4); known = NULL; glPixelStoref(A(0), v); }
static void t_glPopClientAttrib(uint32_t *args, struct hres *r) { (void)args; (void)r; known = NULL; gl_buffer_bindings_unknown(); glPopClientAttrib(); }
static void t_glBindBuffer(uint32_t *args, struct hres *r) { (void)r; if (A(0) == GL_PIXEL_UNPACK_BUFFER) known = NULL; glBindBuffer(A(0), A(1)); gl_buffer_bound(A(0), A(1)); }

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
