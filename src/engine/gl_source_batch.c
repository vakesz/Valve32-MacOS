// Command recorder for Source engine OpenGL calls (non-GoldSrc).
// Hot void draw/state calls stay in 32-bit guest code and append 32-byte commands
// into a low-memory ring/buffer, eliminating guest->host transitions on the drawing thread.
#include "thunks.h"
#include <OpenGL/OpenGL.h>
#include <OpenGL/CGLContext.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

enum {
	SRC_CMD_CAP = 16384,
	SRC_FLOAT_CAP = 65536,
	SRC_MAX_UNIFORM_VECS = 256,
	SRC_UNITS = 16,
	SRC_VAAS = 16,
	SRC_CAPS = 24,
	SRC_NEAR_BUFS = 65536,
	SRC_STUB_PAGE_SIZE = 4096,
	SRC_MEMORY = 0x100000,		// the game's memory starts here (low_exe_placed)
	SRC_CLIENT = 1, SRC_STALE = 2,
};

enum src_op {
	SOP_BIND_BUFFER = 0,
	SOP_DRAW_RANGE_ELEMENTS,
	SOP_VERTEX_ATTRIB_POINTER,
	SOP_BIND_TEXTURE,
	SOP_UNIFORM_4FV,
	SOP_ACTIVE_TEXTURE,
	SOP_USE_PROGRAM,
	SOP_ENABLE,
	SOP_DISABLE,
	SOP_FRONT_FACE,
	SOP_COLOR_MASK,
	SOP_ENABLE_VAA,
	SOP_DISABLE_VAA,
	SOP_SCISSOR,
	SOP_DEPTH_MASK,
	SOP_DEPTH_FUNC,
	SOP_BLEND_FUNC,
	SOP_VIEWPORT,
	SOP_DEPTH_RANGE,
	SOP_CLEAR_COLOR,
	SOP_POLYGON_OFFSET,
	SOP_ALPHA_FUNC,
	SOP_COUNT
};

struct src_cmd {
	uint32_t op;
	uint32_t a[6];
	uint32_t pad;
};

struct src_recorder {
	_Atomic uint32_t active;
	g32 stack_lo;
	g32 stack_hi;
	g32 write;
	g32 fwrite;
	g32 in_reach;
	g32 near_of_buf;
	// Arrays in the game's own memory, which it may change after the draw: such a draw does
	// not wait. SRC_CLIENT: one may be in use. SRC_STALE: one is set, though turned off.
	uint32_t client;
	uint32_t bound[2];		// the array and the element buffer bound last, or 0: none or not known
	uint32_t pad[6];
	struct src_cmd cmds[SRC_CMD_CAP];
	float fbuf[SRC_FLOAT_CAP][4];
};

_Static_assert(sizeof(struct src_cmd) == 32, "src_cmd must be 32 bytes");
_Static_assert(offsetof(struct src_recorder, active) == 0, "active offset");
_Static_assert(offsetof(struct src_recorder, stack_lo) == 4, "stack_lo offset");
_Static_assert(offsetof(struct src_recorder, stack_hi) == 8, "stack_hi offset");
_Static_assert(offsetof(struct src_recorder, write) == 12, "write offset");
_Static_assert(offsetof(struct src_recorder, fwrite) == 16, "fwrite offset");
_Static_assert(offsetof(struct src_recorder, in_reach) == 20, "in_reach offset");
_Static_assert(offsetof(struct src_recorder, near_of_buf) == 24, "near_of_buf offset");
_Static_assert((offsetof(struct src_recorder, cmds) & 31) == 0, "cmds alignment");
_Static_assert((offsetof(struct src_recorder, fbuf) & 15) == 0, "fbuf 16-byte alignment");

struct src_op_spec {
	const char *name;
	uint8_t op;
	uint8_t nargs;
};

static const struct src_op_spec src_ops[] = {
	{ "_glBindBuffer",                 SOP_BIND_BUFFER,           2 },
	{ "_glBindBufferARB",              SOP_BIND_BUFFER,           2 },
	{ "_glDrawRangeElements",          SOP_DRAW_RANGE_ELEMENTS,   6 },
	{ "_glDrawRangeElementsEXT",       SOP_DRAW_RANGE_ELEMENTS,   6 },
	{ "_glVertexAttribPointer",        SOP_VERTEX_ATTRIB_POINTER, 6 },
	{ "_glVertexAttribPointerARB",     SOP_VERTEX_ATTRIB_POINTER, 6 },
	{ "_glBindTexture",                SOP_BIND_TEXTURE,          2 },
	{ "_glUniform4fv",                 SOP_UNIFORM_4FV,           3 },
	{ "_glUniform4fvARB",              SOP_UNIFORM_4FV,           3 },
	{ "_glActiveTexture",              SOP_ACTIVE_TEXTURE,        1 },
	{ "_glActiveTextureARB",           SOP_ACTIVE_TEXTURE,        1 },
	{ "_glUseProgram",                 SOP_USE_PROGRAM,           1 },
	{ "_glUseProgramObjectARB",        SOP_USE_PROGRAM,           1 },
	{ "_glEnable",                     SOP_ENABLE,                1 },
	{ "_glDisable",                    SOP_DISABLE,               1 },
	{ "_glFrontFace",                  SOP_FRONT_FACE,            1 },
	{ "_glColorMask",                  SOP_COLOR_MASK,            4 },
	{ "_glEnableVertexAttribArray",    SOP_ENABLE_VAA,            1 },
	{ "_glEnableVertexAttribArrayARB", SOP_ENABLE_VAA,            1 },
	{ "_glDisableVertexAttribArray",   SOP_DISABLE_VAA,           1 },
	{ "_glDisableVertexAttribArrayARB",SOP_DISABLE_VAA,           1 },
	{ "_glScissor",                    SOP_SCISSOR,               4 },
	{ "_glDepthMask",                  SOP_DEPTH_MASK,            1 },
	{ "_glDepthFunc",                  SOP_DEPTH_FUNC,            1 },
	{ "_glBlendFunc",                  SOP_BLEND_FUNC,            2 },
	{ "_glViewport",                   SOP_VIEWPORT,              4 },
	{ "_glDepthRange",                 SOP_DEPTH_RANGE,           4 },
	{ "_glClearColor",                 SOP_CLEAR_COLOR,           4 },
	{ "_glPolygonOffset",              SOP_POLYGON_OFFSET,        2 },
	{ "_glAlphaFunc",                  SOP_ALPHA_FUNC,            2 },
};

struct vaa_ptr_state {
	uint8_t ok;
	GLint size;
	GLenum type;
	GLboolean normalized;
	GLsizei stride;
	uint32_t ptr;
	GLuint array_buf;
};

struct src_state {
	GLenum unit;
	uint8_t unit_ok;
	GLenum real_unit;
	uint8_t real_unit_ok;

	GLuint tex[SRC_UNITS];
	uint8_t tex_ok[SRC_UNITS];

	GLuint prog;
	uint8_t prog_ok;

	GLenum front_face;
	uint8_t front_face_ok;

	uint8_t cmask[4];
	uint8_t cmask_ok;

	GLenum cap_id[SRC_CAPS];
	int8_t cap_val[SRC_CAPS];
	int ncaps;

	uint8_t vaa_on[SRC_VAAS];
	uint8_t vaa_on_ok[SRC_VAAS];

	struct vaa_ptr_state vaa_ptr[SRC_VAAS];

	GLuint array_buf;
	uint8_t array_buf_ok;

	GLint scissor[4];
	uint8_t scissor_ok;

	uint8_t depth_mask;
	uint8_t depth_mask_ok;

	GLenum depth_func;
	uint8_t depth_func_ok;

	GLenum blend_s, blend_d;
	uint8_t blend_ok;
};

static struct src_recorder *rec;
static g32 cmds_base, fbuf_base;
static g32 stub_page;
static uint32_t stub_used;

static os_unfair_lock owner_lock = OS_UNFAIR_LOCK_INIT;
static pthread_t owner_thread;
static _Atomic uintptr_t owner_tid;
static int have_owner;
static CGLContextObj owner_ctx;
static _Atomic int foreign_dirty;

static struct src_state st;
static uint8_t client_array[SRC_VAAS];	// whether the pointer set last is into the game's memory
static uint64_t src_issued, src_skipped;

static void st_reset_all(void)
{
	memset(&st, 0, sizeof st);
	for (int i = 0; i < SRC_CAPS; i++) st.cap_val[i] = -1;
}

static void st_reset_client_arrays(void)
{
	memset(st.vaa_on_ok, 0, sizeof st.vaa_on_ok);
	memset(st.vaa_ptr, 0, sizeof st.vaa_ptr);
	st.array_buf_ok = 0;
}

static void note_array(GLuint idx, uint32_t ptr)
{
	const int buffered = st.array_buf_ok ? st.array_buf != 0 : 0;
	if (idx < SRC_VAAS) client_array[idx] = ptr >= SRC_MEMORY && !buffered;
}

static void bound_unknown(void) { rec->bound[0] = rec->bound[1] = 0; }

static void look_for_client_arrays(void)
{
	uint32_t is = 0;
	for (int i = 0; i < SRC_VAAS; i++)
		if (client_array[i]) is |= st.vaa_on_ok[i] && !st.vaa_on[i] ? SRC_STALE : SRC_STALE | SRC_CLIENT;
	rec->client = is;
}

static int active_unit_index(void)
{
	if (!st.unit_ok || st.unit < GL_TEXTURE0 || st.unit >= GL_TEXTURE0 + SRC_UNITS) return -1;
	return (int)(st.unit - GL_TEXTURE0);
}

static void commit_unit(void)
{
	if (st.unit_ok && (!st.real_unit_ok || st.real_unit != st.unit)) {
		glActiveTexture(st.unit);
		st.real_unit = st.unit;
		st.real_unit_ok = 1;
		src_issued++;
	}
}

static int is_global_cap(GLenum cap)
{
	switch (cap) {
	case GL_BLEND:
	case GL_DEPTH_TEST:
	case GL_CULL_FACE:
	case GL_SCISSOR_TEST:
	case GL_STENCIL_TEST:
	case GL_ALPHA_TEST:
	case GL_POLYGON_OFFSET_FILL:
	case GL_POLYGON_OFFSET_LINE:
	case GL_POLYGON_OFFSET_POINT:
	case GL_MULTISAMPLE:
	case GL_SAMPLE_ALPHA_TO_COVERAGE:
	case GL_SAMPLE_ALPHA_TO_ONE:
	case GL_SAMPLE_COVERAGE:
	case GL_DITHER:
	case GL_FOG:
	case GL_COLOR_LOGIC_OP:
	case GL_VERTEX_PROGRAM_POINT_SIZE:
	case GL_CLIP_PLANE0:
	case GL_CLIP_PLANE1:
	case GL_CLIP_PLANE2:
	case GL_CLIP_PLANE3:
	case GL_CLIP_PLANE4:
	case GL_CLIP_PLANE5:
		return 1;
	default:
		return 0;
	}
}

static int8_t *cap_slot(GLenum cap)
{
	for (int i = 0; i < st.ncaps; i++)
		if (st.cap_id[i] == cap) return &st.cap_val[i];
	if (st.ncaps >= SRC_CAPS) return NULL;
	st.cap_id[st.ncaps] = cap;
	st.cap_val[st.ncaps] = -1;
	return &st.cap_val[st.ncaps++];
}

static void cap_invalidate(GLenum cap)
{
	for (int i = 0; i < st.ncaps; i++)
		if (st.cap_id[i] == cap) { st.cap_val[i] = -1; return; }
}

static void flush(void)
{
	gl_special_before_flush();
	if (atomic_exchange_explicit(&foreign_dirty, 0, memory_order_relaxed))
		st_reset_all();
	const struct src_cmd *end = G2H(rec->write);
	for (const struct src_cmd *c = rec->cmds; c < end; c++) {
		switch (c->op) {
		case SOP_BIND_BUFFER: {
			GLenum target = c->a[0];
			GLuint buf = c->a[1];
			if (!gl_buffer_already_bound(target, buf)) {
				glBindBuffer(target, buf);
				src_issued++;
			} else {
				src_skipped++;
			}
			gl_buffer_bound_quiet(target, buf);
			if (target == GL_ARRAY_BUFFER) {
				st.array_buf = buf;
				st.array_buf_ok = 1;
			}
			break;
		}
		case SOP_DRAW_RANGE_ELEMENTS:
			glDrawRangeElements(c->a[0], c->a[1], c->a[2], (GLsizei)c->a[3],
			                    c->a[4], (const GLvoid *)(uintptr_t)c->a[5]);
			src_issued++;
			break;
		case SOP_VERTEX_ATTRIB_POINTER: {
			GLuint idx = c->a[0];
			GLint size = (GLint)c->a[1];
			GLenum type = c->a[2];
			GLboolean norm = (c->a[3] & 0xff) != 0;
			GLsizei stride = (GLsizei)c->a[4];
			uint32_t ptr = c->a[5];
			note_array(idx, ptr);
			if (idx < SRC_VAAS && st.array_buf_ok) {
				struct vaa_ptr_state *v = &st.vaa_ptr[idx];
				if (v->ok && v->size == size && v->type == type &&
				    v->normalized == norm && v->stride == stride &&
				    v->ptr == ptr && v->array_buf == st.array_buf) {
					src_skipped++;
					break;
				}
				v->ok = 1;
				v->size = size;
				v->type = type;
				v->normalized = norm;
				v->stride = stride;
				v->ptr = ptr;
				v->array_buf = st.array_buf;
			} else if (idx < SRC_VAAS) {
				st.vaa_ptr[idx].ok = 0;
			}
			glVertexAttribPointer(idx, size, type, norm, stride, (const GLvoid *)(uintptr_t)ptr);
			src_issued++;
			break;
		}
		case SOP_BIND_TEXTURE: {
			GLenum target = c->a[0];
			GLuint tex = c->a[1];
			int u = active_unit_index();
			if (target == GL_TEXTURE_2D && u >= 0) {
				if (st.tex_ok[u] && st.tex[u] == tex) {
					src_skipped++;
					break;
				}
				st.tex_ok[u] = 1;
				st.tex[u] = tex;
			}
			commit_unit();
			glBindTexture(target, tex);
			src_issued++;
			break;
		}
		case SOP_UNIFORM_4FV:
			glUniform4fv((GLint)c->a[0], (GLsizei)c->a[1], (const GLfloat *)G2H(c->a[2]));
			src_issued++;
			break;
		case SOP_ACTIVE_TEXTURE: {
			GLenum u = c->a[0];
			if (u >= GL_TEXTURE0 && u < GL_TEXTURE0 + SRC_UNITS) {
				if (st.unit_ok && st.unit == u) {
					src_skipped++;
					break;
				}
				st.unit = u;
				st.unit_ok = 1;
			} else {
				commit_unit();
				st.unit_ok = 0;
				st.real_unit_ok = 0;
				glActiveTexture(u);
				src_issued++;
			}
			break;
		}
		case SOP_USE_PROGRAM: {
			GLuint prog = c->a[0];
			if (st.prog_ok && st.prog == prog) {
				src_skipped++;
				break;
			}
			st.prog_ok = 1;
			st.prog = prog;
			glUseProgram(prog);
			src_issued++;
			break;
		}
		case SOP_ENABLE:
		case SOP_DISABLE: {
			GLenum cap = c->a[0];
			int on = c->op == SOP_ENABLE;
			if (is_global_cap(cap)) {
				int8_t *slot = cap_slot(cap);
				if (slot && *slot == on) {
					src_skipped++;
					break;
				}
				if (slot) *slot = (int8_t)on;
			} else {
				commit_unit();
			}
			if (on) glEnable(cap);
			else glDisable(cap);
			src_issued++;
			break;
		}
		case SOP_FRONT_FACE: {
			GLenum mode = c->a[0];
			if (mode == GL_CW || mode == GL_CCW) {
				if (st.front_face_ok && st.front_face == mode) {
					src_skipped++;
					break;
				}
				st.front_face_ok = 1;
				st.front_face = mode;
			}
			glFrontFace(mode);
			src_issued++;
			break;
		}
		case SOP_COLOR_MASK: {
			uint8_t r = (c->a[0] & 0xff) != 0;
			uint8_t g = (c->a[1] & 0xff) != 0;
			uint8_t b = (c->a[2] & 0xff) != 0;
			uint8_t a = (c->a[3] & 0xff) != 0;
			if (st.cmask_ok && st.cmask[0] == r && st.cmask[1] == g &&
			    st.cmask[2] == b && st.cmask[3] == a) {
				src_skipped++;
				break;
			}
			st.cmask_ok = 1;
			st.cmask[0] = r;
			st.cmask[1] = g;
			st.cmask[2] = b;
			st.cmask[3] = a;
			glColorMask(r, g, b, a);
			src_issued++;
			break;
		}
		case SOP_ENABLE_VAA:
		case SOP_DISABLE_VAA: {
			GLuint idx = c->a[0];
			uint8_t on = c->op == SOP_ENABLE_VAA;
			if (idx < SRC_VAAS) {
				if (st.vaa_on_ok[idx] && st.vaa_on[idx] == on) {
					src_skipped++;
					break;
				}
				st.vaa_on_ok[idx] = 1;
				st.vaa_on[idx] = on;
			}
			if (on) glEnableVertexAttribArray(idx);
			else glDisableVertexAttribArray(idx);
			src_issued++;
			break;
		}
		case SOP_SCISSOR: {
			GLint x = (GLint)c->a[0], y = (GLint)c->a[1];
			GLsizei w = (GLsizei)c->a[2], h = (GLsizei)c->a[3];
			if (st.scissor_ok && st.scissor[0] == x && st.scissor[1] == y &&
			    st.scissor[2] == w && st.scissor[3] == h) {
				src_skipped++;
				break;
			}
			if (w >= 0 && h >= 0) {
				st.scissor_ok = 1;
				st.scissor[0] = x;
				st.scissor[1] = y;
				st.scissor[2] = w;
				st.scissor[3] = h;
			}
			glScissor(x, y, w, h);
			src_issued++;
			break;
		}
		case SOP_DEPTH_MASK: {
			uint8_t dm = (c->a[0] & 0xff) != 0;
			if (st.depth_mask_ok && st.depth_mask == dm) {
				src_skipped++;
				break;
			}
			st.depth_mask_ok = 1;
			st.depth_mask = dm;
			glDepthMask(dm);
			src_issued++;
			break;
		}
		case SOP_DEPTH_FUNC: {
			GLenum fn = c->a[0];
			if (fn >= GL_NEVER && fn <= GL_ALWAYS) {
				if (st.depth_func_ok && st.depth_func == fn) {
					src_skipped++;
					break;
				}
				st.depth_func_ok = 1;
				st.depth_func = fn;
			}
			glDepthFunc(fn);
			src_issued++;
			break;
		}
		case SOP_BLEND_FUNC: {
			GLenum sf = c->a[0], df = c->a[1];
			if (st.blend_ok && st.blend_s == sf && st.blend_d == df) {
				src_skipped++;
				break;
			}
			st.blend_ok = 1;
			st.blend_s = sf;
			st.blend_d = df;
			glBlendFunc(sf, df);
			src_issued++;
			break;
		}
		case SOP_VIEWPORT:
			glViewport((GLint)c->a[0], (GLint)c->a[1], (GLsizei)c->a[2], (GLsizei)c->a[3]);
			src_issued++;
			break;
		case SOP_DEPTH_RANGE: {
			double z0, z1;
			uint64_t b0 = (uint64_t)c->a[0] | ((uint64_t)c->a[1] << 32);
			uint64_t b1 = (uint64_t)c->a[2] | ((uint64_t)c->a[3] << 32);
			memcpy(&z0, &b0, 8);
			memcpy(&z1, &b1, 8);
			glDepthRange(z0, z1);
			src_issued++;
			break;
		}
		case SOP_CLEAR_COLOR: {
			float f[4];
			memcpy(f, c->a, 16);
			glClearColor(f[0], f[1], f[2], f[3]);
			src_issued++;
			break;
		}
		case SOP_POLYGON_OFFSET: {
			float f[2];
			memcpy(f, c->a, 8);
			glPolygonOffset(f[0], f[1]);
			src_issued++;
			break;
		}
		case SOP_ALPHA_FUNC: {
			float ref;
			memcpy(&ref, &c->a[1], 4);
			glAlphaFunc(c->a[0], ref);
			src_issued++;
			break;
		}
		default:
			break;
		}
	}
	commit_unit();
	look_for_client_arrays();
	rec->write = cmds_base;
	rec->fwrite = fbuf_base;
}

static void deactivate_locked(void)
{
	atomic_store_explicit(&rec->active, 0, memory_order_release);
	atomic_store_explicit(&owner_tid, 0, memory_order_release);
	rec->stack_lo = 0;
	rec->stack_hi = 0;
	have_owner = 0;
	owner_ctx = NULL;
	st_reset_all();
}

static int is_harmless_gl_call(const char *name)
{
	static const char *const harmless[] = {
		"_glTexSubImage2D", "_glTexSubImage2DEXT",
		"_glTexImage2D",
		"_glCompressedTexImage2D", "_glCompressedTexImage2DARB",
		"_glCompressedTexSubImage2D", "_glCompressedTexSubImage2DARB",
		"_glTexParameteri", "_glTexParameterf", "_glTexParameteriv", "_glTexParameterfv",
		"_glPixelStorei", "_glPixelStoref",
		"_glGenTextures", "_glGenBuffers", "_glGenBuffersARB",
		"_glGenQueries", "_glGenQueriesARB", "_glDeleteQueries", "_glDeleteQueriesARB",
		"_glBeginQuery", "_glBeginQueryARB", "_glEndQuery", "_glEndQueryARB",
		"_glGetQueryObjectiv", "_glGetQueryObjectivARB",
		"_glGetQueryObjectuiv", "_glGetQueryObjectuivARB",
		"_glBufferData", "_glBufferDataARB",
		"_glBufferSubData", "_glBufferSubDataARB",
		"_glBufferParameteriAPPLE",
		"_glMapBuffer", "_glMapBufferARB",
		"_glUnmapBuffer", "_glUnmapBufferARB",
		"_glFlushMappedBufferRangeAPPLE",
		"_glGetBufferPointerv", "_glGetBufferPointervARB",
		"_glGetBufferParameteriv", "_glGetBufferParameterivARB",
		"_glDrawArrays", "_glDrawElements",
		"_glDrawRangeElements", "_glDrawRangeElementsEXT", "_glDrawRangeElementsBaseVertex",
		"_glMultiDrawElements", "_glMultiDrawElementsEXT",
		"_glUniform1f", "_glUniform1fv", "_glUniform1i", "_glUniform1iv",
		"_glUniform2f", "_glUniform2fv", "_glUniform2i", "_glUniform2iv",
		"_glUniform3f", "_glUniform3fv", "_glUniform3i", "_glUniform3iv",
		"_glUniform4f", "_glUniform4fv", "_glUniform4i", "_glUniform4iv",
		"_glUniformMatrix2fv", "_glUniformMatrix3fv", "_glUniformMatrix4fv",
		"_glUniform1fARB", "_glUniform1fvARB", "_glUniform1iARB", "_glUniform1ivARB",
		"_glUniform2fARB", "_glUniform2fvARB", "_glUniform2iARB", "_glUniform2ivARB",
		"_glUniform3fARB", "_glUniform3fvARB", "_glUniform3iARB", "_glUniform3ivARB",
		"_glUniform4fARB", "_glUniform4fvARB", "_glUniform4iARB", "_glUniform4ivARB",
		"_glUniformMatrix2fvARB", "_glUniformMatrix3fvARB", "_glUniformMatrix4fvARB",
		"_glClear", "_glClearColor", "_glClearDepth", "_glClearStencil",
		"_glViewport", "_glDepthRange", "_glPolygonOffset", "_glAlphaFunc", "_glFlush", "_glFinish", "_glReadPixels",
		"_glGetError", "_glGetIntegerv", "_glGetFloatv", "_glGetBooleanv", "_glGetString",
		"_glIsEnabled", "_glGetPointerv", "_glGetPointervEXT",
		"_glGetVertexAttribPointerv", "_glGetVertexAttribPointervARB",
		"_glGetObjectParameterivARB",
		"_glGetUniformLocation", "_glGetUniformLocationARB",
		"_glGetAttribLocation", "_glGetAttribLocationARB",
		"_glGetInfoLogARB", "_glGetAttachedObjectsARB",
		"_glBindFramebuffer", "_glBindFramebufferEXT",
		"_glFramebufferTexture2D", "_glFramebufferTexture2DEXT",
		"_glCheckFramebufferStatus", "_glCheckFramebufferStatusEXT",
		"_glBlitFramebuffer", "_glBlitFramebufferEXT",
	};
	for (size_t i = 0; i < sizeof harmless / sizeof harmless[0]; i++)
		if (!strcmp(name, harmless[i])) return 1;
	return 0;
}

static void invalidate_after_call(const struct hfn *h, const uint32_t *args)
{
	const char *n = h->name;
	if (is_harmless_gl_call(n)) return;

	if (!strcmp(n, "_glBindBuffer") || !strcmp(n, "_glBindBufferARB")) {
		if (args[0] == GL_PIXEL_PACK_BUFFER || args[0] == GL_PIXEL_UNPACK_BUFFER) return;
		st.array_buf_ok = 0;
		return;
	}
	if (!strcmp(n, "_glDeleteTextures")) {
		GLsizei count = (GLsizei)args[0];
		const GLuint *names = args[1] ? G2H(args[1]) : NULL;
		if (!names || count < 0) {
			memset(st.tex_ok, 0, sizeof st.tex_ok);
			return;
		}
		for (GLsizei i = 0; i < count; i++)
			for (int u = 0; u < SRC_UNITS; u++)
				if (st.tex_ok[u] && st.tex[u] == names[i]) st.tex_ok[u] = 0;
		return;
	}
	if (!strcmp(n, "_glDeleteBuffers") || !strcmp(n, "_glDeleteBuffersARB")) {
		GLsizei count = (GLsizei)args[0];
		const GLuint *names = args[1] ? G2H(args[1]) : NULL;
		if (!names || count < 0) {
			st.array_buf_ok = 0;
			memset(st.vaa_ptr, 0, sizeof st.vaa_ptr);
			return;
		}
		for (GLsizei i = 0; i < count; i++) {
			if (st.array_buf_ok && st.array_buf == names[i]) st.array_buf_ok = 0;
			for (int k = 0; k < SRC_VAAS; k++)
				if (st.vaa_ptr[k].ok && st.vaa_ptr[k].array_buf == names[i]) st.vaa_ptr[k].ok = 0;
		}
		return;
	}
	if (!strcmp(n, "_glDeleteProgram") || !strcmp(n, "_glDeleteObjectARB") ||
	    !strcmp(n, "_glLinkProgram") || !strcmp(n, "_glLinkProgramARB")) {
		st.prog_ok = 0;
		return;
	}
	if (!strcmp(n, "_glPopClientAttrib") || !strcmp(n, "_glBindVertexArrayAPPLE")) {
		st_reset_client_arrays();
		return;
	}
	if (!strcmp(n, "_glPopAttrib")) {
		st_reset_all();
		return;
	}
	// Host fallbacks for queued ops.
	if (!strcmp(n, "_glBindTexture")) {
		if (args[0] == GL_TEXTURE_2D) {
			int u = active_unit_index();
			if (u >= 0) st.tex_ok[u] = 0;
			else memset(st.tex_ok, 0, sizeof st.tex_ok);
		}
		return;
	}
	if (!strcmp(n, "_glActiveTexture") || !strcmp(n, "_glActiveTextureARB")) {
		st.unit_ok = 0;
		st.real_unit_ok = 0;
		return;
	}
	if (!strcmp(n, "_glUseProgram") || !strcmp(n, "_glUseProgramObjectARB")) {
		st.prog_ok = 0;
		return;
	}
	if (!strcmp(n, "_glEnable") || !strcmp(n, "_glDisable")) {
		if (is_global_cap(args[0])) cap_invalidate(args[0]);
		return;
	}
	if (!strcmp(n, "_glFrontFace")) { st.front_face_ok = 0; return; }
	if (!strcmp(n, "_glColorMask")) { st.cmask_ok = 0; return; }
	if (!strcmp(n, "_glEnableVertexAttribArray") || !strcmp(n, "_glEnableVertexAttribArrayARB") ||
	    !strcmp(n, "_glDisableVertexAttribArray") || !strcmp(n, "_glDisableVertexAttribArrayARB")) {
		if (args[0] < SRC_VAAS) st.vaa_on_ok[args[0]] = 0;
		else memset(st.vaa_on_ok, 0, sizeof st.vaa_on_ok);
		return;
	}
	if (!strcmp(n, "_glVertexAttribPointer") || !strcmp(n, "_glVertexAttribPointerARB")) {
		if (args[0] < SRC_VAAS) st.vaa_ptr[args[0]].ok = 0;
		else memset(st.vaa_ptr, 0, sizeof st.vaa_ptr);
		return;
	}
	if (!strcmp(n, "_glScissor")) { st.scissor_ok = 0; return; }
	if (!strcmp(n, "_glDepthMask")) { st.depth_mask_ok = 0; return; }
	if (!strcmp(n, "_glDepthFunc")) { st.depth_func_ok = 0; return; }
	if (!strcmp(n, "_glBlendFunc")) { st.blend_ok = 0; return; }

	// Unrecognized GL call: conservatively invalidate all cached state.
	st_reset_all();
}

void gl_source_batch_before(const char *name)
{
	(void)name;
	if (!rec || atomic_load_explicit(&owner_tid, memory_order_relaxed) != (uintptr_t)pthread_self()) return;
	if (!atomic_load_explicit(&rec->active, memory_order_acquire)) return;
	os_unfair_lock_lock(&owner_lock);
	if (atomic_load_explicit(&rec->active, memory_order_relaxed) &&
	    have_owner && pthread_equal(pthread_self(), owner_thread)) {
		CGLContextObj cur = CGLGetCurrentContext();
		if (cur != owner_ctx) {
			if (rec->write != cmds_base && owner_ctx) {
				CGLSetCurrentContext(owner_ctx);
				flush();
				CGLSetCurrentContext(cur);
			}
			deactivate_locked();
		} else if (rec->write != cmds_base) {
			flush();
		} else if (atomic_exchange_explicit(&foreign_dirty, 0, memory_order_relaxed)) {
			st_reset_all();
		}
	}
	os_unfair_lock_unlock(&owner_lock);
}

void gl_source_batch_after(const struct hfn *h, const uint32_t *args, uint32_t result)
{
	(void)result;
	if (!rec || !h->gl) return;
	CGLContextObj cur = CGLGetCurrentContext();
	os_unfair_lock_lock(&owner_lock);
	int active = atomic_load_explicit(&rec->active, memory_order_relaxed);
	if (active) {
		if (!have_owner || !pthread_equal(pthread_self(), owner_thread)) {
			if (cur == owner_ctx) {
				deactivate_locked();
				active = 0;
			}
			atomic_store_explicit(&foreign_dirty, 1, memory_order_relaxed);
		} else if (cur != owner_ctx) {
			if (rec->write != cmds_base && owner_ctx) {
				CGLSetCurrentContext(owner_ctx);
				flush();
				CGLSetCurrentContext(cur);
			}
			deactivate_locked();
			active = 0;
		} else {
			if (!strncmp(h->name, "_glVertexAttribPointer", 22)) note_array(args[0], args[5]);
			invalidate_after_call(h, args);
			look_for_client_arrays();
			if (!st.array_buf_ok || !strcmp(h->name, "_glDeleteBuffers") || !strcmp(h->name, "_glDeleteBuffersARB")) bound_unknown();
		}
	}
	if (!active && cur) {
		g32 lo = 0, hi = 0;
		cpu_guest_stack_bounds(&lo, &hi);
		if (lo < hi) {
			gl_special_check_context();
			owner_thread = pthread_self();
			atomic_store_explicit(&owner_tid, (uintptr_t)owner_thread, memory_order_release);
			owner_ctx = cur;
			have_owner = 1;
			rec->stack_lo = lo;
			rec->stack_hi = hi;
			rec->write = cmds_base;
			rec->fwrite = fbuf_base;
			st_reset_all();
			static CGLContextObj arrays_of;		// a context keeps its arrays while it is not current
			if (arrays_of != cur) memset(client_array, 0, sizeof client_array), arrays_of = cur;
			look_for_client_arrays();
			bound_unknown();
			atomic_store_explicit(&foreign_dirty, 0, memory_order_relaxed);
			atomic_store_explicit(&rec->active, 1, memory_order_release);
		}
	}
	os_unfair_lock_unlock(&owner_lock);
}

void gl_source_batch_context_changed(void *ctx)
{
	if (!rec) return;
	CGLContextObj c = ctx;
	os_unfair_lock_lock(&owner_lock);
	if (have_owner) {
		if (pthread_equal(pthread_self(), owner_thread)) {
			if (c != owner_ctx) {
				if (rec->write != cmds_base && CGLGetCurrentContext() == owner_ctx)
					flush();
				rec->write = cmds_base;
				rec->fwrite = fbuf_base;
				deactivate_locked();
			}
		} else if (c && c == owner_ctx) {
			atomic_store_explicit(&foreign_dirty, 1, memory_order_relaxed);
			rec->write = cmds_base;
			rec->fwrite = fbuf_base;
			deactivate_locked();
		}
	}
	os_unfair_lock_unlock(&owner_lock);
}

void gl_source_batch_context_destroyed(void *ctx)
{
	if (!rec || !ctx) return;
	CGLContextObj c = ctx;
	os_unfair_lock_lock(&owner_lock);
	if (have_owner && owner_ctx == c) {
		if (pthread_equal(pthread_self(), owner_thread) &&
		    rec->write != cmds_base && CGLGetCurrentContext() == c)
			flush();
		rec->write = cmds_base;
		rec->fwrite = fbuf_base;
		deactivate_locked();
	}
	os_unfair_lock_unlock(&owner_lock);
}

void gl_source_batch_stack_freed(g32 lo)
{
	if (!rec || !lo) return;
	os_unfair_lock_lock(&owner_lock);
	if (have_owner && rec->stack_lo == lo) {
		if (pthread_equal(pthread_self(), owner_thread) &&
		    rec->write != cmds_base && owner_ctx && CGLGetCurrentContext() == owner_ctx)
			flush();
		rec->write = cmds_base;
		rec->fwrite = fbuf_base;
		deactivate_locked();
	}
	os_unfair_lock_unlock(&owner_lock);
}

static void ensure_recorder(void)
{
	if (rec) return;
	const uint32_t rec_bytes = (uint32_t)((sizeof *rec + 4095u) & ~4095u);
	rec = G2H(low_pages(rec_bytes, PROT_READ | PROT_WRITE));
	cmds_base = H2G(rec->cmds);
	fbuf_base = H2G(rec->fbuf);
	rec->write = cmds_base;
	rec->fwrite = fbuf_base;
	gl_special_near_tables(&rec->in_reach, &rec->near_of_buf);
	stub_page = low_pages(SRC_STUB_PAGE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC);
	stub_used = 0;
	st_reset_all();
}

g32 gl_source_batch_stub(const char *name, g32 fallback)
{
	const struct src_op_spec *spec = NULL;
	for (size_t i = 0; i < sizeof src_ops / sizeof src_ops[0]; i++) {
		if (!strcmp(name, src_ops[i].name)) { spec = &src_ops[i]; break; }
	}
	if (!spec) return fallback;
	ensure_recorder();

	uint8_t buf[256];
	uint8_t *p = buf;
	uint8_t *br[8];
	int nbr = 0;

#define BYTE(x) (*p++ = (uint8_t)(x))
#define IMM(x) do { uint32_t v_ = (uint32_t)(x); memcpy(p, &v_, 4); p += 4; } while (0)
#define JCC32(op2) do { BYTE(0x0f); BYTE(op2); br[nbr++] = p; IMM(0); } while (0)

	const g32 code = stub_page + stub_used;
	const g32 cmds_end = H2G(rec->cmds + SRC_CMD_CAP);
	const g32 fbuf_end = H2G(rec->fbuf + SRC_FLOAT_CAP);

	// Common ownership/active gate (caller-saved eax/ecx/edx only, no lock).
	BYTE(0x89); BYTE(0xe0);                           // mov eax, esp
	BYTE(0x3b); BYTE(0x05); IMM(H2G(&rec->stack_lo)); // cmp eax, [stack_lo]
	JCC32(0x82);                                      // jb to_host
	BYTE(0x3b); BYTE(0x05); IMM(H2G(&rec->stack_hi)); // cmp eax, [stack_hi]
	JCC32(0x83);                                      // jae to_host
	BYTE(0x83); BYTE(0x3d); IMM(H2G(&rec->active)); BYTE(1); // cmpl $1, [active]
	JCC32(0x85);                                      // jne to_host

	if (spec->op == SOP_BIND_BUFFER) {
		BYTE(0x8b); BYTE(0x4c); BYTE(0x24); BYTE(4);       // mov ecx, [esp+4] (target)
		BYTE(0x8d); BYTE(0x91); IMM(-(int32_t)GL_ARRAY_BUFFER); // lea edx, [ecx - GL_ARRAY_BUFFER]
		BYTE(0x83); BYTE(0xfa); BYTE(1);                   // cmp edx, 1
		JCC32(0x87);                                       // ja to_host (non ARRAY/ELEMENT)
		BYTE(0xa1); IMM(H2G(&rec->write));                 // mov eax, [write]
		BYTE(0x3d); IMM(cmds_end);                         // cmp eax, cmds_end
		JCC32(0x83);                                       // jae to_host
		BYTE(0xc7); BYTE(0x00); IMM(SOP_BIND_BUFFER);      // mov [eax], SOP_BIND_BUFFER
		BYTE(0x89); BYTE(0x48); BYTE(4);                   // mov [eax+4], ecx (target)
		BYTE(0x8b); BYTE(0x4c); BYTE(0x24); BYTE(8);       // mov ecx, [esp+8] (buf)
		BYTE(0x89); BYTE(0x48); BYTE(8);                   // mov [eax+8], ecx (buf)
		BYTE(0x83); BYTE(0xc0); BYTE(sizeof(struct src_cmd)); // add eax, 32
		BYTE(0xa3); IMM(H2G(&rec->write));                 // mov [write], eax
		BYTE(0x89); BYTE(0x0c); BYTE(0x95); IMM(H2G(rec->bound)); // mov [bound + edx*4], ecx
		BYTE(0x31); BYTE(0xc0);                            // xor eax, eax
		BYTE(0x81); BYTE(0xf9); IMM(SRC_NEAR_BUFS);        // cmp ecx, 65536
		BYTE(0x73); BYTE(7);                               // jae +7 (skip mov)
		BYTE(0x8b); BYTE(0x04); BYTE(0x8d); IMM(rec->near_of_buf); // mov eax, [near_of_buf + ecx*4]
		BYTE(0x89); BYTE(0x04); BYTE(0x95); IMM(rec->in_reach);    // mov [in_reach + edx*4], eax
		BYTE(0xc3);                                        // ret
	} else if (spec->op == SOP_UNIFORM_4FV) {
		BYTE(0x8b); BYTE(0x4c); BYTE(0x24); BYTE(8);       // mov ecx, [esp+8] (count)
		BYTE(0x8d); BYTE(0x41); BYTE(0xff);                // lea eax, [ecx-1]
		BYTE(0x3d); IMM(SRC_MAX_UNIFORM_VECS - 1);         // cmp eax, 255
		JCC32(0x87);                                       // ja to_host
		BYTE(0x8b); BYTE(0x54); BYTE(0x24); BYTE(12);      // mov edx, [esp+12] (ptr)
		BYTE(0x85); BYTE(0xd2);                            // test edx, edx
		JCC32(0x84);                                       // jz to_host
		BYTE(0xc1); BYTE(0xe1); BYTE(4);                   // shl ecx, 4 (bytes)
		BYTE(0xa1); IMM(H2G(&rec->fwrite));                // mov eax, [fwrite]
		BYTE(0x01); BYTE(0xc1);                            // add ecx, eax (new_fwrite)
		BYTE(0x81); BYTE(0xf9); IMM(fbuf_end);             // cmp ecx, fbuf_end
		JCC32(0x87);                                       // ja to_host
		BYTE(0x81); BYTE(0x3d); IMM(H2G(&rec->write)); IMM(cmds_end); // cmpl [write], cmds_end
		JCC32(0x83);                                       // jae to_host
		BYTE(0x89); BYTE(0x0d); IMM(H2G(&rec->fwrite));    // mov [fwrite], ecx
		BYTE(0x50);                                        // push eax (old_fwrite)
		uint8_t *loop = p;
		BYTE(0x0f); BYTE(0x10); BYTE(0x02);                // movups xmm0, [edx]
		BYTE(0x0f); BYTE(0x29); BYTE(0x00);                // movaps [eax], xmm0
		BYTE(0x83); BYTE(0xc2); BYTE(16);                  // add edx, 16
		BYTE(0x83); BYTE(0xc0); BYTE(16);                  // add eax, 16
		BYTE(0x39); BYTE(0xc8);                            // cmp eax, ecx
		BYTE(0x72);                                        // jb loop
		{ uint8_t rel_loop = (uint8_t)(loop - (p + 1)); BYTE(rel_loop); }
		BYTE(0x5a);                                        // pop edx (old_fwrite)
		BYTE(0xa1); IMM(H2G(&rec->write));                 // mov eax, [write]
		BYTE(0xc7); BYTE(0x00); IMM(SOP_UNIFORM_4FV);      // mov [eax], SOP_UNIFORM_4FV
		BYTE(0x8b); BYTE(0x4c); BYTE(0x24); BYTE(4);       // mov ecx, [esp+4] (loc)
		BYTE(0x89); BYTE(0x48); BYTE(4);                   // mov [eax+4], ecx
		BYTE(0x8b); BYTE(0x4c); BYTE(0x24); BYTE(8);       // mov ecx, [esp+8] (count)
		BYTE(0x89); BYTE(0x48); BYTE(8);                   // mov [eax+8], ecx
		BYTE(0x89); BYTE(0x50); BYTE(12);                  // mov [eax+12], edx (snapshot ptr)
		BYTE(0x83); BYTE(0xc0); BYTE(sizeof(struct src_cmd)); // add eax, 32
		BYTE(0xa3); IMM(H2G(&rec->write));                 // mov [write], eax
		BYTE(0xc3);                                        // ret
	} else {
		if (spec->op == SOP_DRAW_RANGE_ELEMENTS || spec->op == SOP_ENABLE_VAA) {
			BYTE(0xf7); BYTE(0x05); IMM(H2G(&rec->client)); IMM(spec->op == SOP_ENABLE_VAA ? SRC_STALE : SRC_CLIENT); // testl flag, [client]
			JCC32(0x85);                                   // jne to_host
		}
		if (spec->op == SOP_DRAW_RANGE_ELEMENTS) {
			BYTE(0x83); BYTE(0x3d); IMM(H2G(&rec->bound[1])); BYTE(0); // cmpl [bound + 4], 0
			BYTE(0x75); BYTE(14);                          // jne +14
			BYTE(0x81); BYTE(0x7c); BYTE(0x24); BYTE(24); IMM(SRC_MEMORY); // cmp [esp+24], SRC_MEMORY (indices)
			JCC32(0x83);                                   // jae to_host
		}
		BYTE(0xa1); IMM(H2G(&rec->write));                 // mov eax, [write]
		BYTE(0x3d); IMM(cmds_end);                         // cmp eax, cmds_end
		JCC32(0x83);                                       // jae to_host
		BYTE(0xc7); BYTE(0x00); IMM(spec->op);             // mov [eax], op
		for (uint8_t i = 0; i < spec->nargs; i++) {
			BYTE(0x8b); BYTE(0x4c); BYTE(0x24); BYTE(4 + i * 4); // mov ecx, [esp+4+4*i]
			BYTE(0x89); BYTE(0x48); BYTE(4 + i * 4);             // mov [eax+4+4*i], ecx
		}
		if (spec->op == SOP_VERTEX_ATTRIB_POINTER) {
			BYTE(0x83); BYTE(0x3d); IMM(H2G(&rec->bound[0])); BYTE(0); // cmpl [bound], 0
			BYTE(0x75); BYTE(15);                          // jne +15
			BYTE(0x81); BYTE(0xf9); IMM(SRC_MEMORY);       // cmp ecx, SRC_MEMORY (the pointer)
			BYTE(0x72); BYTE(7);                           // jb +7
			BYTE(0x83); BYTE(0x0d); IMM(H2G(&rec->client)); BYTE(SRC_CLIENT | SRC_STALE); // orl flags, [client]
		}
		BYTE(0x83); BYTE(0xc0); BYTE(sizeof(struct src_cmd)); // add eax, 32
		BYTE(0xa3); IMM(H2G(&rec->write));                 // mov [write], eax
		BYTE(0xc3);                                        // ret
	}

	uint8_t *to_host = p;
	for (int i = 0; i < nbr; i++) {
		int32_t rel = (int32_t)(to_host - (br[i] + 4));
		memcpy(br[i], &rel, 4);
	}
	BYTE(0xe9); IMM(fallback - (code + (g32)(p - buf) + 4)); // jmp fallback

#undef JCC32
#undef IMM
#undef BYTE

	const uint32_t len = (uint32_t)(p - buf);
	if (stub_used + len > SRC_STUB_PAGE_SIZE) die("source GL stub page full");
	memcpy(G2H(code), buf, len);
	stub_used += (len + 3u) & ~3u;
	return code;
}

// ---- self-test (--selftest-source-gl) ---------------------------------------

struct src_test_ctx {
	int ok;
	CGLContextObj ctx1, ctx2;
	GLuint tex_a, tex_b, fbo, fbo_tex, prog, vbo, ibo;
};

static GLuint compile_test_shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	GLint ok = 0;
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[512];
		glGetShaderInfoLog(s, sizeof log, NULL, log);
		fprintf(stderr, "[source-gl test] shader compile failed: %s\n", log);
		glDeleteShader(s);
		return 0;
	}
	return s;
}

static GLuint build_test_program(void)
{
	const char *vs_src =
		"#version 120\n"
		"attribute vec2 aPos;\n"
		"attribute vec2 aUv;\n"
		"varying vec2 vUv;\n"
		"void main() { vUv = aUv; gl_Position = vec4(aPos, 0.0, 1.0); }\n";
	const char *fs_src =
		"#version 120\n"
		"uniform sampler2D uTex;\n"
		"uniform vec4 uColor[2];\n"
		"varying vec2 vUv;\n"
		"void main() { gl_FragColor = texture2D(uTex, vUv) * (uColor[0] + uColor[1]); }\n";
	GLuint vs = compile_test_shader(GL_VERTEX_SHADER, vs_src);
	GLuint fs = compile_test_shader(GL_FRAGMENT_SHADER, fs_src);
	if (!vs || !fs) {
		if (vs) glDeleteShader(vs);
		if (fs) glDeleteShader(fs);
		return 0;
	}
	GLuint p = glCreateProgram();
	glAttachShader(p, vs);
	glAttachShader(p, fs);
	glBindAttribLocation(p, 0, "aPos");
	glBindAttribLocation(p, 1, "aUv");
	glLinkProgram(p);
	glDeleteShader(vs);
	glDeleteShader(fs);
	GLint linked = 0;
	glGetProgramiv(p, GL_LINK_STATUS, &linked);
	if (!linked) {
		char log[512];
		glGetProgramInfoLog(p, sizeof log, NULL, log);
		fprintf(stderr, "[source-gl test] program link failed: %s\n", log);
		glDeleteProgram(p);
		return 0;
	}
	return p;
}

static int make_offscreen_ctx(CGLContextObj *out)
{
	CGLPixelFormatAttribute attrs[] = { kCGLPFAAllowOfflineRenderers, kCGLPFAColorSize, 24, kCGLPFADepthSize, 16, 0 };
	CGLPixelFormatObj pf = NULL;
	GLint npix = 0;
	if (CGLChoosePixelFormat(attrs, &pf, &npix) != kCGLNoError || !pf) return 0;
	CGLError e = CGLCreateContext(pf, NULL, out);
	CGLDestroyPixelFormat(pf);
	return e == kCGLNoError && *out != NULL;
}

static void *src_foreign_thread(void *arg)
{
	CGLContextObj ctx = arg;
	CGLContextObj prev = CGLGetCurrentContext();
	CGLSetCurrentContext(ctx);
	gcall(host_lookup("_glGetError"), 0);
	CGLSetCurrentContext(prev);
	return NULL;
}

static void *src_test_worker(void *arg)
{
	struct src_test_ctx *t = arg;
	int ok = 1;

	if (on_main_thread()) {
		fprintf(stderr, "[source-gl test] worker unexpectedly on main thread\n");
		t->ok = 0;
		return NULL;
	}

	g32 fn_bind_buf = host_lookup("_glBindBuffer");
	g32 fn_bind_buf_arb = host_lookup("_glBindBufferARB");
	g32 fn_draw = host_lookup("_glDrawRangeElements");
	g32 fn_draw_ext = host_lookup("_glDrawRangeElementsEXT");
	g32 fn_vap = host_lookup("_glVertexAttribPointer");
	g32 fn_vap_arb = host_lookup("_glVertexAttribPointerARB");
	g32 fn_bind_tex = host_lookup("_glBindTexture");
	g32 fn_uni = host_lookup("_glUniform4fv");
	g32 fn_uni_arb = host_lookup("_glUniform4fvARB");
	g32 fn_act = host_lookup("_glActiveTexture");
	g32 fn_act_arb = host_lookup("_glActiveTextureARB");
	g32 fn_prog = host_lookup("_glUseProgram");
	g32 fn_prog_arb = host_lookup("_glUseProgramObjectARB");
	g32 fn_en = host_lookup("_glEnable");
	g32 fn_dis = host_lookup("_glDisable");
	g32 fn_ff = host_lookup("_glFrontFace");
	g32 fn_cm = host_lookup("_glColorMask");
	g32 fn_enva = host_lookup("_glEnableVertexAttribArray");
	g32 fn_enva_arb = host_lookup("_glEnableVertexAttribArrayARB");
	g32 fn_disva = host_lookup("_glDisableVertexAttribArray");
	g32 fn_disva_arb = host_lookup("_glDisableVertexAttribArrayARB");
	g32 fn_sc = host_lookup("_glScissor");
	g32 fn_dm = host_lookup("_glDepthMask");
	g32 fn_df = host_lookup("_glDepthFunc");
	g32 fn_bf = host_lookup("_glBlendFunc");
	g32 fn_map = host_lookup("_glMapBuffer");
	g32 fn_unmap = host_lookup("_glUnmapBuffer");
	g32 fn_buf_data = host_lookup("_glBufferData");
	g32 fn_buf_param = host_lookup("_glBufferParameteriAPPLE");
	g32 fn_del_buf = host_lookup("_glDeleteBuffers");
	g32 fn_del_buf_arb = host_lookup("_glDeleteBuffersARB");
	g32 fn_del_tex = host_lookup("_glDeleteTextures");
	g32 fn_del_prog = host_lookup("_glDeleteProgram");
	g32 fn_link = host_lookup("_glLinkProgram");
	g32 fn_pop_attr = host_lookup("_glPopAttrib");
	g32 fn_pop_cattr = host_lookup("_glPopClientAttrib");
	g32 fn_bind_vao = host_lookup("_glBindVertexArrayAPPLE");
	g32 fn_sub = host_lookup("_glTexSubImage2D");
	g32 fn_finish = host_lookup("_glFinish");
	g32 fn_err = host_lookup("_glGetError");
	g32 fn_set_ctx = host_lookup("_CGLSetCurrentContext");
	g32 fn_destroy_ctx = host_lookup("_CGLDestroyContext");
	g32 fn_line_w = host_lookup("_glLineWidth");

	if (!rec) { fprintf(stderr, "[source-gl test] recorder not initialized\n"); t->ok = 0; return NULL; }
	if (stub_used > SRC_STUB_PAGE_SIZE) { t->ok = 0; return NULL; }
	fprintf(stderr, "[source-gl test] stub page used %u/%u bytes\n", stub_used, SRC_STUB_PAGE_SIZE);

	g32 g_ctx1 = hobj_wrap(t->ctx1);
	gcall(fn_set_ctx, 1, g_ctx1);
	// Trigger latching on this non-main worker thread.
	gcall(fn_err, 0);
	if (!atomic_load(&rec->active) || !have_owner || !pthread_equal(pthread_self(), owner_thread) || owner_ctx != t->ctx1) {
		fprintf(stderr, "[source-gl test] failed to latch worker thread owner\n");
		ok = 0;
	}

	enum { SIDE = 32 };
	glGenTextures(1, &t->fbo_tex);
	glBindTexture(GL_TEXTURE_2D, t->fbo_tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIDE, SIDE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glGenFramebuffersEXT(1, &t->fbo);
	glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, t->fbo);
	glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, t->fbo_tex, 0);
	if (glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT) {
		fprintf(stderr, "[source-gl test] FBO incomplete\n");
		t->ok = 0;
		return NULL;
	}
	glViewport(0, 0, SIDE, SIDE);
	glDisable(GL_DITHER);

	t->prog = build_test_program();
	if (!t->prog) { t->ok = 0; return NULL; }
	GLint loc_tex = glGetUniformLocation(t->prog, "uTex");
	GLint loc_col = glGetUniformLocation(t->prog, "uColor");
	glUseProgram(t->prog);
	glUniform1i(loc_tex, 1);

	const uint8_t white_px[4] = { 255, 255, 255, 255 };
	const uint8_t tex_data[4] = { 200, 150, 250, 255 };
	glGenTextures(1, &t->tex_a);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, t->tex_a);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white_px);

	glGenTextures(1, &t->tex_b);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, t->tex_b);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, tex_data);
	glActiveTexture(GL_TEXTURE0);

	// Quad vertices: pos(x,y), uv(s,t)
	static const float verts[4][4] = {
		{ -1, -1, 0, 0 }, {  1, -1, 1, 0 },
		{  1,  1, 1, 1 }, { -1,  1, 0, 1 },
	};
	static const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
	glGenBuffers(1, &t->vbo);
	glGenBuffers(1, &t->ibo);
	glBindBuffer(GL_ARRAY_BUFFER, t->vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t->ibo);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices, GL_STATIC_DRAW);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

	// 1. Pixel parity: direct host vs batched guest (core + ARB/EXT aliases).
	uint8_t pix_ref[SIDE * SIDE * 4], pix_bat[SIDE * SIDE * 4];
	const float ucols[2][4] = { { 0.5f, 0.4f, 0.2f, 1.0f }, { 0.5f, 0.2f, 0.6f, 0.0f } };
	glClearColor(0.05f, 0.05f, 0.05f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	glUseProgram(t->prog);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, t->tex_b);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glDepthFunc(GL_LEQUAL);
	glFrontFace(GL_CCW);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glEnable(GL_SCISSOR_TEST);
	glScissor(4, 4, 24, 24);
	glBindBuffer(GL_ARRAY_BUFFER, t->vbo);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t->ibo);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
	glUniform4fv(loc_col, 2, &ucols[0][0]);
	glDrawRangeElements(GL_TRIANGLES, 0, 3, 6, GL_UNSIGNED_SHORT, (void *)0);
	glDisableVertexAttribArray(1);
	glDisableVertexAttribArray(0);
	glDisable(GL_SCISSOR_TEST);
	glFinish();
	glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, pix_ref);

	g32 g_ucols = gcalloc(2, 16);
	memcpy(G2H(g_ucols), ucols, sizeof ucols);
	glClear(GL_COLOR_BUFFER_BIT);
	gcall(fn_finish, 0);
	for (int pass = 0; pass < 2 && ok; pass++) {
		g32 bb = pass ? fn_bind_buf_arb : fn_bind_buf;
		g32 dr = pass ? fn_draw_ext : fn_draw;
		g32 vp = pass ? fn_vap_arb : fn_vap;
		g32 un = pass ? fn_uni_arb : fn_uni;
		g32 ac = pass ? fn_act_arb : fn_act;
		g32 pr = pass ? fn_prog_arb : fn_prog;
		g32 ea = pass ? fn_enva_arb : fn_enva;
		g32 da = pass ? fn_disva_arb : fn_disva;

		glClear(GL_COLOR_BUFFER_BIT);
		gcall(fn_finish, 0);
		// Flip state through the queue/bridge reset so pass 1 genuinely executes every op.
		glUseProgram(0);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, t->tex_a);
		glDisable(GL_BLEND);
		glDisable(GL_SCISSOR_TEST);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
		gl_buffer_bindings_unknown();
		st_reset_all();
		gcall(fn_err, 0);

		gcall(pr, 1, t->prog);
		gcall(ac, 1, GL_TEXTURE1);
		gcall(fn_bind_tex, 2, GL_TEXTURE_2D, t->tex_b);
		gcall(fn_en, 1, GL_BLEND);
		gcall(fn_bf, 2, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		gcall(fn_dis, 1, GL_DEPTH_TEST);
		gcall(fn_dm, 1, GL_FALSE);
		gcall(fn_df, 1, GL_LEQUAL);
		gcall(fn_ff, 1, GL_CCW);
		gcall(fn_cm, 4, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		gcall(fn_en, 1, GL_SCISSOR_TEST);
		gcall(fn_sc, 4, 4, 4, 24, 24);
		gcall(bb, 2, GL_ARRAY_BUFFER, t->vbo);
		gcall(bb, 2, GL_ELEMENT_ARRAY_BUFFER, t->ibo);
		gcall(ea, 1, 0);
		gcall(ea, 1, 1);
		gcall(vp, 6, 0, 2, GL_FLOAT, GL_FALSE, 16, 0);
		gcall(vp, 6, 1, 2, GL_FLOAT, GL_FALSE, 16, 8);
		gcall(un, 3, (uint32_t)loc_col, 2, g_ucols);
		gcall(dr, 6, GL_TRIANGLES, 0, 3, 6, GL_UNSIGNED_SHORT, 0);
		gcall(da, 1, 1);
		gcall(da, 1, 0);
		gcall(fn_dis, 1, GL_SCISSOR_TEST);
		if (rec->write == cmds_base) {
			fprintf(stderr, "[source-gl test] pass %d did not queue commands\n", pass);
			ok = 0;
		}
		gcall(fn_finish, 0);
		glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, pix_bat);
		if (memcmp(pix_ref, pix_bat, sizeof pix_ref) || pix_ref[(16 * SIDE + 16) * 4 + 3] == 0) {
			fprintf(stderr, "[source-gl test] pixel parity failed (pass %d)\n", pass);
			ok = 0;
		}
	}

	// 2. Uniform snapshot overwrite & fallbacks (count==0, count==257, ptr==0).
	{
		const float green[2][4] = { { 0, 1, 0, 1 }, { 0, 0, 0, 0 } };
		const float red[2][4]   = { { 1, 0, 0, 1 }, { 0, 0, 0, 0 } };
		g32 g_unaligned = gcalloc(1, 3 * 16 + 4);
		g32 g_uptr = g_unaligned + 4; // intentionally not 16-byte aligned (tests movups)
		memcpy(G2H(g_uptr), green, sizeof green);

		glClear(GL_COLOR_BUFFER_BIT);
		gcall(fn_finish, 0);
		gcall(fn_prog, 1, t->prog);
		gcall(fn_act, 1, GL_TEXTURE0);
		gcall(fn_bind_tex, 2, GL_TEXTURE_2D, t->tex_a);
		gcall(fn_finish, 0);
		glUniform1i(loc_tex, 0);
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, t->vbo);
		gcall(fn_bind_buf, 2, GL_ELEMENT_ARRAY_BUFFER, t->ibo);
		gcall(fn_enva, 1, 0);
		gcall(fn_enva, 1, 1);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, GL_FALSE, 16, 0);
		gcall(fn_vap, 6, 1, 2, GL_FLOAT, GL_FALSE, 16, 8);
		gcall(fn_uni, 3, (uint32_t)loc_col, 2, g_uptr);
		// Overwrite guest memory before flush: snapshot must retain green.
		memcpy(G2H(g_uptr), red, sizeof red);
		gcall(fn_draw, 6, GL_TRIANGLES, 0, 3, 6, GL_UNSIGNED_SHORT, 0);
		gcall(fn_finish, 0);
		uint8_t px[4] = { 0 };
		glReadPixels(16, 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
		if (px[0] != 0 || px[1] != 255 || px[2] != 0) {
			fprintf(stderr, "[source-gl test] uniform snapshot overwrite failed: %u,%u,%u\n", px[0], px[1], px[2]);
			ok = 0;
		}
		glUniform1i(loc_tex, 1);

		// Arrays and indices in the game's memory: the draw does not wait, others do again after.
		g32 g_verts = gcalloc(4, 16), g_idx = gcalloc(6, 2);
		memcpy(G2H(g_verts), verts, sizeof verts), memcpy(G2H(g_idx), indices, sizeof indices);
		glUniform4fv(loc_col, 2, &green[0][0]);
		for (int k = 0; k < 2; k++) {
			glUniform1i(loc_tex, 0);
			glClear(GL_COLOR_BUFFER_BIT);
			gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, k ? t->vbo : 0);
			gcall(fn_bind_buf, 2, GL_ELEMENT_ARRAY_BUFFER, 0);
			gcall(fn_vap, 6, 0, 2, GL_FLOAT, GL_FALSE, 16, k ? 0 : g_verts);
			gcall(fn_vap, 6, 1, 2, GL_FLOAT, GL_FALSE, 16, k ? 8 : g_verts + 8);
			gcall(fn_draw, 6, GL_TRIANGLES, 0, 3, 6, GL_UNSIGNED_SHORT, g_idx);
			if (rec->write != cmds_base) { fprintf(stderr, "[source-gl test] a draw from the game's memory waited (%d)\n", k); ok = 0; }
			memset(G2H(g_verts), 0, sizeof verts), memset(G2H(g_idx), 0, sizeof indices);
			glReadPixels(16, 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
			if (px[0] != 0 || px[1] != 255 || px[2] != 0) { fprintf(stderr, "[source-gl test] draw from the game's memory (%d): %u,%u,%u\n", k, px[0], px[1], px[2]); ok = 0; }
			memcpy(G2H(g_verts), verts, sizeof verts), memcpy(G2H(g_idx), indices, sizeof indices);
		}
		gcall(fn_bind_buf, 2, GL_ELEMENT_ARRAY_BUFFER, t->ibo);
		gcall(fn_draw, 6, GL_TRIANGLES, 0, 3, 6, GL_UNSIGNED_SHORT, 0);
		if (rec->write == cmds_base) { fprintf(stderr, "[source-gl test] a draw from buffers no longer waits\n"); ok = 0; }
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, 0);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, GL_FALSE, 16, g_verts);	// set, but off: only turning it on goes to the host
		gcall(fn_disva, 1, 0);
		gcall(fn_finish, 0);
		if (rec->client != SRC_STALE) { fprintf(stderr, "[source-gl test] a disabled array counts as in use\n"); ok = 0; }
		gcall(fn_enva, 1, 0);
		if (rec->write != cmds_base || !(rec->client & SRC_CLIENT)) { fprintf(stderr, "[source-gl test] an old array turned on again was missed\n"); ok = 0; }
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, t->vbo);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, GL_FALSE, 16, 0);
		gcall(fn_finish, 0);
		if (rec->client) { fprintf(stderr, "[source-gl test] arrays in buffers count as the game's memory\n"); ok = 0; }
		gfree(g_verts), gfree(g_idx);
		glUniform1i(loc_tex, 1);

		// Fallbacks must flush the queue (rec->write becomes cmds_base).
		g32 g_big = gcalloc(257, 16);
		gcall(fn_ff, 1, GL_CCW);
		if (rec->write == cmds_base) ok = 0;
		gcall(fn_uni, 3, (uint32_t)loc_col, 0, g_uptr);
		if (rec->write != cmds_base) { fprintf(stderr, "[source-gl test] count==0 did not fall back\n"); ok = 0; }
		gcall(fn_ff, 1, GL_CCW);
		gcall(fn_uni, 3, (uint32_t)loc_col, 257, g_big);
		if (rec->write != cmds_base) { fprintf(stderr, "[source-gl test] count==257 did not fall back\n"); ok = 0; }
		gcall(fn_ff, 1, GL_CCW);
		gcall(fn_uni, 3, (uint32_t)-1, 1, 0);
		if (rec->write != cmds_base) { fprintf(stderr, "[source-gl test] ptr==NULL did not fall back\n"); ok = 0; }
		while (glGetError() != GL_NO_ERROR) {}
		gfree(g_big);
		gfree(g_unaligned);
	}
	gfree(g_ucols);

	// 3. glTexSubImage2D ordering (must flush queued active texture + bind before upload).
	{
		const uint8_t init_a[4] = { 10, 20, 30, 255 };
		const uint8_t init_b[4] = { 40, 50, 60, 255 };
		const uint8_t new_a[4]  = { 111, 222, 33, 255 };
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, t->tex_a);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, init_a);
		glActiveTexture(GL_TEXTURE1);
		glBindTexture(GL_TEXTURE_2D, t->tex_b);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, init_b);
		st_reset_all();
		gcall(fn_finish, 0);

		g32 g_px = gcalloc(1, 4);
		memcpy(G2H(g_px), new_a, 4);
		gcall(fn_act, 1, GL_TEXTURE0);
		gcall(fn_bind_tex, 2, GL_TEXTURE_2D, t->tex_a);
		// Queue must flush BEFORE glTexSubImage2D executes!
		gcall(fn_sub, 9, GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, g_px);
		if (rec->write != cmds_base) {
			fprintf(stderr, "[source-gl test] glTexSubImage2D did not flush queue\n");
			ok = 0;
		}
		uint8_t got_a[4] = { 0 }, got_b[4] = { 0 };
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, t->tex_a);
		glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, got_a);
		glActiveTexture(GL_TEXTURE1);
		glBindTexture(GL_TEXTURE_2D, t->tex_b);
		glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, got_b);
		if (memcmp(got_a, new_a, 4) || memcmp(got_b, init_b, 4)) {
			fprintf(stderr, "[source-gl test] glTexSubImage2D ordering failed\n");
			ok = 0;
		}
		gfree(g_px);
	}

	// 4. State deduplication + invalidation.
	{
		gcall(fn_finish, 0);
		// Force clean baseline via unrecognized call.
		gcall(fn_line_w, 1, 0x3f800000);
		gcall(fn_act, 1, GL_TEXTURE0);
		gcall(fn_bind_tex, 2, GL_TEXTURE_2D, t->tex_a);
		gcall(fn_prog, 1, t->prog);
		gcall(fn_en, 1, GL_BLEND);
		gcall(fn_bf, 2, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		gcall(fn_ff, 1, GL_CCW);
		gcall(fn_cm, 4, 1, 1, 1, 1);
		gcall(fn_sc, 4, 0, 0, SIDE, SIDE);
		gcall(fn_dm, 1, 1);
		gcall(fn_df, 1, GL_LESS);
		gcall(fn_enva, 1, 0);
		gcall(fn_disva, 1, 1);
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, t->vbo);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, 0, 16, 0);
		gcall(fn_finish, 0);

		uint64_t iss0 = src_issued, skp0 = src_skipped;
		// Repeat all identical state + ping-pong active texture U0->U1->U0.
		gcall(fn_act, 1, GL_TEXTURE1);
		gcall(fn_en, 1, GL_BLEND);
		gcall(fn_act, 1, GL_TEXTURE0);
		gcall(fn_bind_tex, 2, GL_TEXTURE_2D, t->tex_a);
		gcall(fn_prog, 1, t->prog);
		gcall(fn_bf, 2, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		gcall(fn_ff, 1, GL_CCW);
		gcall(fn_cm, 4, 2, 3, 4, 5); // normalized to 1,1,1,1
		gcall(fn_sc, 4, 0, 0, SIDE, SIDE);
		gcall(fn_dm, 1, 7);          // normalized to 1
		gcall(fn_df, 1, GL_LESS);
		gcall(fn_enva, 1, 0);
		gcall(fn_disva, 1, 1);
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, t->vbo);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, 2, 16, 0); // normalized GL_TRUE vs 0 -> different!
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, 0, 16, 0); // matches baseline!
		gcall(fn_finish, 0);
		// Wait: previous call changed vaa_ptr[0] to norm=1, so reset it and re-verify pure skip.
		iss0 = src_issued; skp0 = src_skipped;
		gcall(fn_act, 1, GL_TEXTURE1);
		gcall(fn_en, 1, GL_BLEND);
		gcall(fn_act, 1, GL_TEXTURE0);
		gcall(fn_bind_tex, 2, GL_TEXTURE_2D, t->tex_a);
		gcall(fn_prog, 1, t->prog);
		gcall(fn_bf, 2, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		gcall(fn_ff, 1, GL_CCW);
		gcall(fn_cm, 4, 2, 3, 4, 5);
		gcall(fn_sc, 4, 0, 0, SIDE, SIDE);
		gcall(fn_dm, 1, 7);
		gcall(fn_df, 1, GL_LESS);
		gcall(fn_enva, 1, 0);
		gcall(fn_disva, 1, 1);
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, t->vbo);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, 0, 16, 0);
		gcall(fn_finish, 0);
		if (src_issued != iss0 || src_skipped != skp0 + 13) {
			fprintf(stderr, "[source-gl test] dedup mismatch: issued +%llu skipped +%llu\n",
			        (unsigned long long)(src_issued - iss0), (unsigned long long)(src_skipped - skp0));
			ok = 0;
		}

		// Non-allowlisted per-unit cap (GL_TEXTURE_2D) must NOT dedup and must commit unit.
		iss0 = src_issued;
		gcall(fn_act, 1, GL_TEXTURE1);
		gcall(fn_en, 1, GL_TEXTURE_2D);
		gcall(fn_en, 1, GL_TEXTURE_2D);
		gcall(fn_finish, 0);
		if (src_issued - iss0 != 3) {
			fprintf(stderr, "[source-gl test] per-unit cap dedup bug: issued +%llu\n",
			        (unsigned long long)(src_issued - iss0));
			ok = 0;
		}
		GLint cur_unit = 0;
		glGetIntegerv(GL_ACTIVE_TEXTURE, &cur_unit);
		if (cur_unit != GL_TEXTURE1) { fprintf(stderr, "[source-gl test] active unit not committed\n"); ok = 0; }

		// Uniform4fv must NOT be deduplicated.
		g32 g_u = gcalloc(1, 16);
		iss0 = src_issued;
		gcall(fn_uni, 3, (uint32_t)loc_col, 1, g_u);
		gcall(fn_uni, 3, (uint32_t)loc_col, 1, g_u);
		gcall(fn_finish, 0);
		gfree(g_u);
		if (src_issued - iss0 != 2) { fprintf(stderr, "[source-gl test] uniform4fv wrongly deduplicated\n"); ok = 0; }

		// Changing GL_ARRAY_BUFFER must defeat vaa_ptr dedup!
		GLuint vbo2 = 0;
		glGenBuffers(1, &vbo2);
		glBindBuffer(GL_ARRAY_BUFFER, vbo2);
		glBufferData(GL_ARRAY_BUFFER, 64, NULL, GL_STATIC_DRAW);
		glBindBuffer(GL_ARRAY_BUFFER, t->vbo);
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, t->vbo);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, 0, 16, 0);
		gcall(fn_finish, 0);
		iss0 = src_issued;
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, vbo2);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, 0, 16, 0);
		gcall(fn_finish, 0);
		if (src_issued - iss0 != 2) { fprintf(stderr, "[source-gl test] vaa_ptr ignored array_buf change\n"); ok = 0; }

		// Invalidations: glDeleteTextures, glDeleteBuffers/ARB, glLinkProgram, glDeleteProgram,
		// glPopAttrib, glPopClientAttrib, glBindVertexArrayAPPLE, unrecognized GL call.
		gcall(fn_bind_tex, 2, GL_TEXTURE_2D, t->tex_b);
		gcall(fn_finish, 0);
		GLuint tmp_tex = 0;
		glGenTextures(1, &tmp_tex);
		g32 g_name = gcalloc(1, 4);
		*(GLuint *)G2H(g_name) = tmp_tex;
		gcall(fn_bind_tex, 2, GL_TEXTURE_2D, tmp_tex);
		gcall(fn_finish, 0);
		gcall(fn_del_tex, 2, 1, g_name);
		if (st.tex_ok[1]) { fprintf(stderr, "[source-gl test] glDeleteTextures did not invalidate tex_ok\n"); ok = 0; }

		*(GLuint *)G2H(g_name) = vbo2;
		gcall(fn_del_buf, 2, 1, g_name);
		if (st.array_buf_ok || st.vaa_ptr[0].ok) { fprintf(stderr, "[source-gl test] glDeleteBuffers did not invalidate\n"); ok = 0; }
		GLuint vbo3 = 0;
		glGenBuffers(1, &vbo3);
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, vbo3);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, 0, 16, 0);
		gcall(fn_finish, 0);
		*(GLuint *)G2H(g_name) = vbo3;
		gcall(fn_del_buf_arb, 2, 1, g_name);
		if (st.array_buf_ok || st.vaa_ptr[0].ok) { fprintf(stderr, "[source-gl test] glDeleteBuffersARB did not invalidate\n"); ok = 0; }
		gfree(g_name);

		gcall(fn_prog, 1, t->prog);
		gcall(fn_finish, 0);
		gcall(fn_link, 1, t->prog);
		if (st.prog_ok) { fprintf(stderr, "[source-gl test] glLinkProgram did not invalidate prog_ok\n"); ok = 0; }

		GLuint tmp_prog = glCreateProgram();
		gcall(fn_prog, 1, tmp_prog);
		gcall(fn_finish, 0);
		gcall(fn_del_prog, 1, tmp_prog);
		if (st.prog_ok) { fprintf(stderr, "[source-gl test] glDeleteProgram did not invalidate prog_ok\n"); ok = 0; }

		gcall(fn_en, 1, GL_BLEND);
		gcall(fn_finish, 0);
		glPushAttrib(GL_ENABLE_BIT);
		gcall(fn_pop_attr, 0);
		if (st.ncaps != 0) { fprintf(stderr, "[source-gl test] glPopAttrib did not reset state\n"); ok = 0; }

		gcall(fn_enva, 1, 0);
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, t->vbo);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, 0, 16, 0);
		gcall(fn_finish, 0);
		glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
		gcall(fn_pop_cattr, 0);
		if (st.vaa_on_ok[0] || st.vaa_ptr[0].ok || st.array_buf_ok) {
			fprintf(stderr, "[source-gl test] glPopClientAttrib did not reset client arrays\n");
			ok = 0;
		}

		GLuint vao = 0;
		glGenVertexArraysAPPLE(1, &vao);
		gcall(fn_enva, 1, 0);
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, t->vbo);
		gcall(fn_vap, 6, 0, 2, GL_FLOAT, 0, 16, 0);
		gcall(fn_finish, 0);
		gcall(fn_bind_vao, 1, vao);
		if (st.vaa_on_ok[0] || st.vaa_ptr[0].ok || st.array_buf_ok) {
			fprintf(stderr, "[source-gl test] glBindVertexArrayAPPLE did not reset client arrays\n");
			ok = 0;
		}
		gcall(fn_bind_vao, 1, 0);
		glDeleteVertexArraysAPPLE(1, &vao);

		gcall(fn_ff, 1, GL_CW);
		gcall(fn_finish, 0);
		gcall(fn_line_w, 1, 0x3f800000);
		if (st.front_face_ok) { fprintf(stderr, "[source-gl test] unrecognized GL call did not reset state\n"); ok = 0; }
	}

	// 5. Command and float overflow (>16384 cmds, >65536 vec4s).
	{
		gcall(fn_finish, 0);
		for (int i = 0; i < SRC_CMD_CAP + 200; i++)
			gcall(fn_ff, 1, (i & 1) ? GL_CW : GL_CCW);
		gcall(fn_finish, 0);
		GLint ff = 0;
		glGetIntegerv(GL_FRONT_FACE, &ff);
		if (ff != GL_CW) { fprintf(stderr, "[source-gl test] command overflow wrong final state: %#x\n", ff); ok = 0; }

		g32 g_big = gcalloc(SRC_MAX_UNIFORM_VECS, 16);
		float *bp = G2H(g_big);
		// 257 * 256 = 65792 > SRC_FLOAT_CAP (65536)
		for (int i = 0; i < 257; i++) {
			bp[0] = (float)(i == 256 ? 0 : 1);
			bp[1] = (float)(i == 256 ? 1 : 0);
			bp[2] = 0.0f;
			bp[3] = 1.0f;
			gcall(fn_uni, 3, (uint32_t)loc_col, SRC_MAX_UNIFORM_VECS, g_big);
		}
		gfree(g_big);
		gcall(fn_finish, 0);
		GLfloat got_u[4] = { 0 };
		glGetUniformfv(t->prog, loc_col, got_u);
		if (got_u[0] != 0.0f || got_u[1] != 1.0f || got_u[3] != 1.0f) {
			fprintf(stderr, "[source-gl test] float overflow wrong uniform: %.1f,%.1f,%.1f,%.1f\n",
			        got_u[0], got_u[1], got_u[2], got_u[3]);
			ok = 0;
		}
	}

	// 6. near_of_buf[], in_reach[0..1], zero-host-call glMapBuffer(WRITE_ONLY),
	//    READ_ONLY flush, glBufferData, glDeleteBuffers, PIXEL_UNPACK_BUFFER, VAO.
	{
		g32 *in_reach_tbl = G2H(rec->in_reach);
		g32 *near_tbl = G2H(rec->near_of_buf);
		GLuint nb = 0, ib = 0, pxb = 0;
		glGenBuffers(1, &nb);
		glGenBuffers(1, &ib);
		glGenBuffers(1, &pxb);
		gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, nb);
		gcall(fn_buf_param, 3, GL_ARRAY_BUFFER, GL_BUFFER_SERIALIZED_MODIFY_APPLE, 0);
		gcall(fn_buf_param, 3, GL_ARRAY_BUFFER, GL_BUFFER_FLUSHING_UNMAP_APPLE, 0);
		gcall(fn_buf_data, 4, GL_ARRAY_BUFFER, 1 << 16, 0, GL_DYNAMIC_DRAW);
		for (int i = 0; i < 8; i++) {
			g32 p = (g32)gcall(fn_map, 2, GL_ARRAY_BUFFER, GL_WRITE_ONLY);
			if (!p) { ok = 0; break; }
			gcall(fn_unmap, 1, GL_ARRAY_BUFFER);
		}
		if (nb < SRC_NEAR_BUFS && near_tbl[nb]) {
			g32 want_near = near_tbl[nb];
			if (in_reach_tbl[0] != want_near) {
				fprintf(stderr, "[source-gl test] in_reach[0] mismatch after come_near\n");
				ok = 0;
			}
			// Rebind via guest stub and confirm zero-host-call map/unmap (queue NOT flushed!).
			gcall(fn_finish, 0);
			gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, nb);
			g32 w_before = rec->write;
			if (w_before != cmds_base + sizeof(struct src_cmd)) {
				fprintf(stderr, "[source-gl test] bind_buf did not queue\n");
				ok = 0;
			}
			g32 mp = (g32)gcall(fn_map, 2, GL_ARRAY_BUFFER, GL_WRITE_ONLY);
			g32 ur = (g32)gcall(fn_unmap, 1, GL_ARRAY_BUFFER);
			if (mp != want_near || ur != GL_TRUE || rec->write != w_before) {
				fprintf(stderr, "[source-gl test] fast map/unmap hit host (mp=%#x want=%#x w=%#x/%#x)\n",
				        mp, want_near, rec->write, w_before);
				ok = 0;
			}
			// Also verify ELEMENT_ARRAY_BUFFER updates in_reach[1].
			gcall(fn_bind_buf, 2, GL_ELEMENT_ARRAY_BUFFER, nb);
			if (in_reach_tbl[1] != want_near) {
				fprintf(stderr, "[source-gl test] SOP_BIND_BUFFER did not update in_reach[1]\n");
				ok = 0;
			}
			// glBindVertexArrayAPPLE must clear in_reach[1].
			GLuint vao = 0;
			glGenVertexArraysAPPLE(1, &vao);
			gcall(fn_bind_vao, 1, vao);
			if (in_reach_tbl[1] != 0) {
				fprintf(stderr, "[source-gl test] glBindVertexArrayAPPLE did not clear in_reach[1]\n");
				ok = 0;
			}
			gcall(fn_bind_vao, 1, 0);
			glDeleteVertexArraysAPPLE(1, &vao);

			// PIXEL_UNPACK_BUFFER falls back to host without touching in_reach[0].
			gcall(fn_bind_buf, 2, GL_ARRAY_BUFFER, nb);
			gcall(fn_bind_buf, 2, GL_PIXEL_UNPACK_BUFFER, pxb);
			GLint got_pxb = 0;
			glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &got_pxb);
			if (got_pxb != (GLint)pxb || in_reach_tbl[0] != want_near) {
				fprintf(stderr, "[source-gl test] PIXEL_UNPACK_BUFFER fallback bad state\n");
				ok = 0;
			}
			gcall(fn_bind_buf, 2, GL_PIXEL_UNPACK_BUFFER, 0);

			// READ_ONLY must flush queue and clear both in_reach[0..1] and near_of_buf[nb].
			gcall(fn_bind_buf, 2, GL_ELEMENT_ARRAY_BUFFER, nb);
			gcall(fn_map, 2, GL_ARRAY_BUFFER, GL_READ_ONLY);
			if (rec->write != cmds_base || in_reach_tbl[0] != 0 || in_reach_tbl[1] != 0 || near_tbl[nb] != 0) {
				fprintf(stderr, "[source-gl test] READ_ONLY map did not flush/clear near tables\n");
				ok = 0;
			}
			gcall(fn_unmap, 1, GL_ARRAY_BUFFER);
			if (near_tbl[nb] != want_near || in_reach_tbl[0] != want_near) {
				fprintf(stderr, "[source-gl test] unmap did not restore near table\n");
				ok = 0;
			}

			// glBufferData must clear near_of_buf[nb] and in_reach[0..1].
			gcall(fn_buf_data, 4, GL_ARRAY_BUFFER, 1 << 16, 0, GL_DYNAMIC_DRAW);
			if (near_tbl[nb] != 0 || in_reach_tbl[0] != 0 || in_reach_tbl[1] != 0) {
				fprintf(stderr, "[source-gl test] glBufferData did not clear near tables\n");
				ok = 0;
			}
		} else {
			fprintf(stderr, "[source-gl test] buffers do not stay mapped on this renderer; near-path checks skipped\n");
		}

		// Delete a near buffer (make ib near first if supported).
		gcall(fn_bind_buf, 2, GL_ELEMENT_ARRAY_BUFFER, ib);
		gcall(fn_buf_param, 3, GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_SERIALIZED_MODIFY_APPLE, 0);
		gcall(fn_buf_param, 3, GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_FLUSHING_UNMAP_APPLE, 0);
		gcall(fn_buf_data, 4, GL_ELEMENT_ARRAY_BUFFER, 1 << 16, 0, GL_DYNAMIC_DRAW);
		for (int i = 0; i < 8; i++) {
			g32 p = (g32)gcall(fn_map, 2, GL_ELEMENT_ARRAY_BUFFER, GL_WRITE_ONLY);
			if (!p) break;
			gcall(fn_unmap, 1, GL_ELEMENT_ARRAY_BUFFER);
		}
		g32 g_del = gcalloc(3, 4);
		((GLuint *)G2H(g_del))[0] = nb;
		((GLuint *)G2H(g_del))[1] = ib;
		((GLuint *)G2H(g_del))[2] = pxb;
		gcall(fn_del_buf, 2, 3, g_del);
		gfree(g_del);
		if (ib < SRC_NEAR_BUFS && (near_tbl[ib] != 0 || in_reach_tbl[1] != 0)) {
			fprintf(stderr, "[source-gl test] glDeleteBuffers did not clear near tables\n");
			ok = 0;
		}
	}

	// Clean up ctx1 GL objects before context switch test.
	gcall(fn_finish, 0);
	glDeleteProgram(t->prog);
	glDeleteBuffers(1, &t->vbo);
	glDeleteBuffers(1, &t->ibo);
	glDeleteTextures(1, &t->tex_a);
	glDeleteTextures(1, &t->tex_b);
	glDeleteFramebuffersEXT(1, &t->fbo);
	glDeleteTextures(1, &t->fbo_tex);

	// 7. Context switching and foreign-thread GL call.
	gcall(fn_set_ctx, 1, hobj_wrap(t->ctx2));
	if (atomic_load(&rec->active) != 0) {
		fprintf(stderr, "[source-gl test] context change did not deactivate recorder\n");
		ok = 0;
	}
	gcall(fn_err, 0);
	if (!atomic_load(&rec->active) || owner_ctx != t->ctx2) {
		fprintf(stderr, "[source-gl test] failed to re-latch on ctx2\n");
		ok = 0;
	}
	// After switching to ctx2, gl_special must have marked many_contexts and cleared near tables.
	{
		g32 *in_reach_tbl = G2H(rec->in_reach);
		if (in_reach_tbl[0] != 0 || in_reach_tbl[1] != 0) {
			fprintf(stderr, "[source-gl test] context switch left stale in_reach\n");
			ok = 0;
		}
	}
	// Release ctx2 on worker, touch ctx2 from a second thread, then destroy ctx2.
	gcall(fn_set_ctx, 1, 0);
	if (atomic_load(&rec->active) != 0) {
		fprintf(stderr, "[source-gl test] CGLSetCurrentContext(NULL) did not deactivate\n");
		ok = 0;
	}
	gcall(fn_set_ctx, 1, hobj_wrap(t->ctx2));
	gcall(fn_err, 0);
	pthread_t ft;
	pthread_create(&ft, NULL, src_foreign_thread, t->ctx1);
	pthread_join(ft, NULL);
	if (!atomic_load(&foreign_dirty)) {
		fprintf(stderr, "[source-gl test] foreign-thread GL call did not set foreign_dirty\n");
		ok = 0;
	}
	gcall(fn_ff, 1, GL_CCW);
	gcall(fn_finish, 0);
	gcall(fn_destroy_ctx, 1, hobj_wrap(t->ctx2));
	if (atomic_load(&rec->active) != 0 || owner_ctx != NULL) {
		fprintf(stderr, "[source-gl test] CGLDestroyContext did not deactivate recorder\n");
		ok = 0;
	}
	// Re-latch on ctx1 so pthread_join verifies free_stack -> gl_source_batch_stack_freed.
	gcall(fn_set_ctx, 1, g_ctx1);
	gcall(fn_err, 0);
	if (!atomic_load(&rec->active) || !rec->stack_lo) ok = 0;
	CGLSetCurrentContext(NULL);
	t->ok = ok;
	return NULL;
}

int gl_source_batch_test(void)
{
	if (playing_goldsrc) {
		fprintf(stderr, "[source-gl test] must run with playing_goldsrc == 0\n");
		return 0;
	}
	struct src_test_ctx t = { 0 };
	if (!make_offscreen_ctx(&t.ctx1) || !make_offscreen_ctx(&t.ctx2)) {
		fprintf(stderr, "[source-gl test] failed to create offscreen CGL contexts\n");
		if (t.ctx1) CGLDestroyContext(t.ctx1);
		if (t.ctx2) CGLDestroyContext(t.ctx2);
		return 0;
	}
	pthread_t worker;
	if (pthread_create(&worker, NULL, src_test_worker, &t)) {
		CGLDestroyContext(t.ctx1);
		CGLDestroyContext(t.ctx2);
		return 0;
	}
	pthread_join(worker, NULL);
	if (rec && (atomic_load(&rec->active) || rec->stack_lo || rec->stack_hi)) {
		fprintf(stderr, "[source-gl test] stack_freed did not deactivate recorder after thread exit\n");
		t.ok = 0;
	}
	gl_source_batch_context_destroyed(t.ctx1);
	CGLDestroyContext(t.ctx1);
	fprintf(stderr, "Source GL command batcher: %s\n", t.ok ? "ok" : "WRONG");
	return t.ok;
}
