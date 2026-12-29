#pragma once
#include <stdint.h>

// Clean CS 1.6 Internet server browser layered underneath ISteamMatchmakingServers.
// Harvests non-farm IPs from Steam's master list plus public community trackers,
// verifies each server directly via UDP A2S_INFO (x2) + A2S_PLAYER, and delivers
// only legitimate servers back to serverbrowser_osx.dylib on the main thread.

// Callback signatures matching steam.c's struct rproxy / lr_responded / lr_complete.
typedef void (*sb_responded_fn)(void *resp_proxy, void *req, int index);
typedef void (*sb_complete_fn)(void *resp_proxy, void *req, int response);

// Same layout as Steamworks MatchMakingKeyValuePair_t.
struct sb_kv { char key[256]; char value[256]; };

// Same layout as host 64-bit Steamworks gameserveritem_t (#pragma pack(4), m_steamID at +368).
#pragma pack(push, 4)
struct sb_gsi {
	uint16_t conn_port;
	uint16_t query_port;
	uint32_t ip;			// host byte order
	int32_t ping;
	uint8_t had_response;
	uint8_t do_not_refresh;
	char game_dir[32];
	char map[32];
	char game_desc[64];
	uint32_t app_id;
	int32_t players;
	int32_t max_players;
	int32_t bot_players;
	uint8_t password;
	uint8_t secure;
	uint32_t time_last_played;
	int32_t server_version;
	char server_name[64];
	char game_tags[128];
	uint32_t _align_steamid;	// 8-byte alignment for m_steamID on x86_64 (+368)
	uint64_t steam_id;
};
#pragma pack(pop)
_Static_assert(__builtin_offsetof(struct sb_gsi, steam_id) == 368, "sb_gsi steam_id must sit at +368");

// Start a clean Internet server list request for CS 1.6 (app 10).
// Returns an opaque request handle to wrap with hobj_wrap(), or NULL to fall back to Steam.
void *sb_request_internet(void *steam_mms, void *steam_req_fn, uint32_t app_id,
			  const struct sb_kv *filters, uint32_t nfilters,
			  void *resp_proxy, sb_responded_fn on_responded, sb_complete_fn on_complete);

int sb_is_ours(void *req);
int sb_get_count(void *req);
const void *sb_get_details(void *req, int index);
int sb_is_refreshing(void *req);
void sb_cancel(void *req);
void sb_refresh_query(void *req);
void sb_refresh_server(void *req, int index);
void sb_release(void *req);

// Called on the main thread from Steam_BGetCallback / RunFrame to harvest Steam's
// master list and deliver newly verified servers to the game UI.
void sb_poll(void);
int sb_needs_steam(void);
