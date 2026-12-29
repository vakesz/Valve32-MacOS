// Without -heapsize the engine takes 40 MB for models, sounds and the map. Counter-Strike
// alone has more, and a server with skins of its own can send 200 MB. The engine then
// dropped what it had loaded first, the players and the weapons in their hands, and read
// each again when it had to be drawn: 1 to 4 ms in the middle of a fight. This gives it
// 512 MB of address space. Memory is only used for what is loaded.
#include "../engine/patches.h"
#include <string.h>

static int apply(struct image *img)
{
	enum { CODE = 0x65, VALUE = CODE + 3, OLD = 0x2800000, NEW = 0x20000000 };
	static const uint8_t store[] = { 0xc7, 0x40, 0x14 };		// movl $40 MB, 0x14(%eax)
	const g32 fn = macho_local_sym(img, "__Z14Sys_InitMemoryv");
	uint32_t size;
	if (!fn || memcmp(G2H(fn + CODE), store, sizeof store)) return 0;
	memcpy(&size, G2H(fn + VALUE), 4);
	if (size != OLD) return 0;
	size = NEW;
	memcpy(G2H(fn + VALUE), &size, 4);
	return 1;
}

const struct guest_patch patch_goldsrc_memory = {
	.library = "hw.dylib",
	.sha256 = "df2a9e439cd6bbd0110741336e96b97824c777e092e6c4cb8e6fce75c41fbd6a", .tested_games = ALL_GOLDSRC,
	.game = "GoldSrc",
	.what = "keeps every model and sound of a level in memory",
	.apply = apply,
};
