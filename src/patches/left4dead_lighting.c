// Left 4 Dead: the stored light of fixed models reaches their buffers.
//
// For every fixed model (a door, a pipe, a table) the engine makes a buffer of one color
// per vertex, locks it once to clear it, and keeps the address it got. The light itself
// is read from the map in the background, and written to that address when it arrives,
// long after the buffer was unlocked. On the Macs of the time that was still the buffer's
// memory; here a small buffer is locked by way of a copy, so the light stayed in the copy
// and the models were black. This tells gl_special.c what was written, and it brings that
// into the buffer before the next draw.
#include "../engine/patches.h"

#define U32(a) (*(uint32_t *)G2H(a))

static g32 arrived;

// CModelRender::StaticPropColorMeshCallback(this, context, file, bytes, status)
// context: handle, CColorMeshData *, id, root level of detail
// CColorMeshData: count, meshes (16 bytes each, the count of vertices last), addresses
// file: a header of 40 bytes with the count of meshes at 20, then 28 bytes for each
static void t_arrived(uint32_t *args, struct hres *r)
{
	enum { AT_ONCE = 64 };
	struct { g32 at; uint32_t size; } wrote[AT_ONCE];
	int n = 0;
	if (!A(4) && A(1) && A(2)) {			// the context is freed by the call
		const g32 data = U32(A(1) + 4), file = A(2);
		const uint32_t root = U32(A(1) + 12), all = U32(file + 20);
		uint32_t first = 0;
		while (first < all && U32(file + 40 + 28 * first) != root) first++;
		for (uint32_t i = first; i < all && n < AT_ONCE; i++) {
			const uint32_t vertices = U32(U32(data + 4) + 16 * (i - first) + 12);
			if (U32(file + 40 + 28 * i + 4) != vertices) break;	// the engine stops here too
			wrote[n].at = U32(U32(data + 8) + 4 * (i - first));
			wrote[n++].size = 4 * vertices;
		}
	}
	RET(gcall(arrived, 5, A(0), A(1), A(2), A(3), A(4)));
	for (int i = 0; i < n; i++) gl_buffer_written(wrote[i].at, wrote[i].size);
}
static struct hfn h_arrived = R("CModelRender::StaticPropColorMeshCallback (valve32 patch)", t_arrived);

static int apply(struct image *img)
{
	arrived = patch_take_over(img, "__ZN12CModelRender27StaticPropColorMeshCallbackEPvPKvi15FSAsyncStatus_t", &h_arrived);
	return arrived != 0;
}

const struct guest_patch patch_l4d_lighting = { .library = "engine.dylib", .sha256 = "48dd22e04cbbedcbb7a08753161fbd1163b8aafca9ab58db832b45ba7d3081ea",
	.game = "Left 4 Dead", .what = "fixed models have their light", .apply = apply };
