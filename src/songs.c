// What MultiplayerCore changes for custom songs on PC, as far as it's needed when everyone has the song:
//   - the level selection in a lobby shows the Custom Songs tab,
//   - the server's question "can you play this level?" is answered from CustomMaps' library (the game would ask PSN),
//   - the player state "modded" tells MultiplayerCore on PC that custom songs work here.
// Plus two guards, because a null reference crashes the PS4 game: a song that can't be played here gives no level
// data, so the player only watches, and a song this console doesn't have starts with a built-in one as stand-in.

#include "songs.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/il2cpp_bridge.h"
#include "custommaps.h"
#include "download.h"
#include "log.h"
#include "server.h"
#include "song_info.h"

#define CUSTOM_PREFIX "custom_level_"
#define CUSTOM_PACK "custom_levelpack_CustomLevels"
#define STAND_IN_LEVEL "BeatSaber"

#define CHARACTERISTIC_SERIALIZED_NAME 0x30 // BeatmapCharacteristicSO._serializedName

#define AT(obj, offset, type) (*(type *)((uint8_t *)(obj) + (offset)))

typedef struct {
    void *characteristic;
    int32_t difficulty;
    Il2CppString *level_id;
} BeatmapKey;

typedef struct {
    uint64_t d[4];
} SongPackMask;

typedef struct {
    char level_id[128], characteristic[48];
    int32_t difficulty;
} Chart;

// The difficulty last suggested or picked in the lobby (main thread). The server asks whether we can play a new pick
// before it says which difficulty it is, but the players' suggestions come before that.
static Chart g_selected;
static void *g_levels_model; // BeatmapLevelsModel, lives as long as the game
static uintptr_t g_set_player_state;

static Il2CppObject *(*orig_get_entitlement)(void *, Il2CppString *, const MethodInfo *);
static void (*orig_set_selected)(void *, void *, void *, const MethodInfo *);
static void (*orig_recommend)(void *, void *, void *, const MethodInfo *);
static void (*orig_set_local)(void *, const BeatmapKey *, const MethodInfo *);
static Il2CppObject *(*orig_load_level)(void *, void *, const MethodInfo *);
static void (*orig_start_session)(void *, int32_t, void *, const MethodInfo *);
static void (*orig_start_level)(void *, void *, const BeatmapKey *, void *, void *, void *, void *, void *, void *,
                                void *, bool, void *, void *, void *, void *, const MethodInfo *);

static bool is_custom(const char *level_id) { return strncmp(level_id, CUSTOM_PREFIX, strlen(CUSTOM_PREFIX)) == 0; }

const char *songs_hash(const char *level_id)
{
    const char *hash = is_custom(level_id) ? level_id + strlen(CUSTOM_PREFIX) : NULL;
    // Anything after the hash marks a local duplicate, which other players can't have.
    return hash && strlen(hash) == 40 && strspn(hash, "0123456789abcdefABCDEF") == 40 ? hash : NULL;
}

bool songs_in_library(const char *level_id)
{
    const char *hash = songs_hash(level_id);
    custommaps_has_hash_fn has_hash = (custommaps_has_hash_fn)custommaps_find("custommaps_has_hash");
    return hash && has_hash && has_hash(hash);
}

bool songs_can_play(const char *level_id, const char *characteristic, int difficulty)
{
    if (!songs_in_library(level_id)) {
        LOG("songs: %s: not in the library", level_id);
        return false;
    }
    if (!characteristic[0])
        return true; // checked again when the level loads
    custommaps_can_play_fn check = (custommaps_can_play_fn)custommaps_find("custommaps_can_play");
    char reason[128] = "this CustomMaps can't check whether it's safe to play";
    if (check && check(level_id, characteristic, difficulty, reason, sizeof(reason)) == 1)
        return true;
    LOG("songs: %s %s %d: not playable: %s", level_id, characteristic, difficulty, reason);
    return false;
}

// MultiplayerLevelSelectionFlowCoordinator.enableCustomLevels: always false in the game.
static bool hook_enable_custom(void *self, const MethodInfo *mi)
{
    if (!server_applied() || !custommaps_find("custommaps_has_hash"))
        return false;
    const MethodInfo *to_mask = bridge_find_method(NULL, "", "SongPackMask", "op_Implicit", 1);
    void *args[1] = {il2cpp.string_new(CUSTOM_PACK)};
    char err[256] = "";
    Il2CppObject *boxed = to_mask ? bridge_invoke(to_mask, NULL, args, err, sizeof(err)) : NULL;
    if (!boxed) {
        LOG("songs: no song pack mask %s", err);
        return false;
    }
    const SongPackMask *custom = (const SongPackMask *)il2cpp.object_unbox(boxed);
    const SongPackMask *lobby = &AT(self, 0x108, SongPackMask); // _songPackMask: the packs this lobby allows
    for (int i = 0; i < 4; i++)
        if ((lobby->d[i] & custom->d[i]) != custom->d[i])
            return false;
    return true;
}

// NetworkPlayerEntitlementChecker.GetEntitlementStatus: the answer to the server's question.
static Il2CppObject *hook_get_entitlement(void *self, Il2CppString *level_id, const MethodInfo *mi)
{
    char id[sizeof(g_selected.level_id)] = "";
    if (level_id)
        bridge_string_utf8(level_id, id, sizeof(id));
    if (!server_applied() || !is_custom(id))
        return orig_get_entitlement(self, level_id, mi);
    static const MethodInfo *method;
    if (!method)
        method = bridge_find_method(NULL, "", "NetworkPlayerEntitlementChecker", "GetEntitlementStatus", 1);
    const bool picked = strcmp(id, g_selected.level_id) == 0;
    const bool ok = songs_can_play(id, picked ? g_selected.characteristic : "", g_selected.difficulty);
    LOG("songs: %s: %s", id, ok ? "can play" : "can't play");
    return finished_task_int(method, ok ? ENTITLEMENT_OK : ENTITLEMENT_NOT_OWNED);
}

// LobbyGameStateController.HandleMenuRpcManagerSetSelectedBeatmap(userId, BeatmapKeyNetSerializable)
static void note_chart(void *key)
{
    memset(&g_selected, 0, sizeof(g_selected));
    if (key && AT(key, 0x10, Il2CppString *) && AT(key, 0x18, Il2CppString *)) {
        bridge_string_utf8(AT(key, 0x10, Il2CppString *), g_selected.level_id, sizeof(g_selected.level_id));
        bridge_string_utf8(AT(key, 0x18, Il2CppString *), g_selected.characteristic, sizeof(g_selected.characteristic));
        g_selected.difficulty = AT(key, 0x20, int32_t);
    }
}

static void hook_set_selected(void *self, void *user_id, void *key, const MethodInfo *mi)
{
    note_chart(key);
    orig_set_selected(self, user_id, key, mi);
    if (server_applied() && is_custom(g_selected.level_id) && custommaps_find("custommaps_has_hash") &&
        !songs_in_library(g_selected.level_id))
        download_start(AT(self, 0x20, void *), g_selected.level_id, g_selected.characteristic, g_selected.difficulty);
}

// LobbyPlayersDataModel.HandleMenuRpcManagerRecommendBeatmap: another player suggests a level.
static void hook_recommend(void *self, void *user_id, void *key, const MethodInfo *mi)
{
    note_chart(key);
    orig_recommend(self, user_id, key, mi);
}

static void chart_of(const BeatmapKey *key, Chart *out)
{
    memset(out, 0, sizeof(*out));
    if (key->level_id)
        bridge_string_utf8(key->level_id, out->level_id, sizeof(out->level_id));
    Il2CppString *name =
        key->characteristic ? AT(key->characteristic, CHARACTERISTIC_SERIALIZED_NAME, Il2CppString *) : NULL;
    if (name)
        bridge_string_utf8(name, out->characteristic, sizeof(out->characteristic));
    out->difficulty = key->difficulty;
}

// LobbyPlayersDataModel.SetLocalPlayerBeatmapLevel: this player suggests a level.
static void hook_set_local(void *self, const BeatmapKey *key, const MethodInfo *mi)
{
    chart_of(key, &g_selected);
    song_info_send(self, g_selected.level_id, g_selected.characteristic, g_selected.difficulty);
    orig_set_local(self, key, mi);
}

// MultiplayerLevelLoader.LoadBeatmapLevelDataAsync(ILevelGameplaySetupData): the exact difficulty that will start.
static Il2CppObject *hook_load_level(void *self, void *setup, const MethodInfo *mi)
{
    g_levels_model = AT(self, 0x18, void *);
    Chart chart;
    chart_of(&AT(setup, 0x10, BeatmapKey), &chart);
    if (!server_applied() || !is_custom(chart.level_id) ||
        (chart.characteristic[0] && songs_can_play(chart.level_id, chart.characteristic, chart.difficulty)))
        return orig_load_level(self, setup, mi);
    LOG("songs: only watching %s", chart.level_id);
    static const MethodInfo *method;
    if (!method)
        method = bridge_find_method(NULL, "", "MultiplayerLevelLoader", "LoadBeatmapLevelDataAsync", 1);
    return finished_task_int(method, 1); // LoadBeatmapLevelDataResult: isError, no data
}

// The built-in stand-in for a level this console doesn't have. False if there is none.
static bool stand_in(BeatmapKey *key, void **level)
{
    char err[256] = "";
    void *args[1] = {il2cpp.string_new(STAND_IN_LEVEL)};
    const MethodInfo *get = bridge_find_method(NULL, "", "BeatmapLevelsModel", "GetBeatmapLevel", 1);
    const MethodInfo *keys = bridge_find_method(NULL, "", "BeatmapLevel", "GetBeatmapKeys", 0);
    void *found = get && keys && g_levels_model ? bridge_invoke(get, g_levels_model, args, err, sizeof(err)) : NULL;
    if (!found)
        return false;
    bridge_invoke(keys, found, NULL, err, sizeof(err));
    Il2CppArray *list = AT(found, 0x80, Il2CppArray *); // _beatmapKeysCache, filled by the call
    if (!list || il2cpp.array_length(list) == 0)
        return false;
    memcpy(key, bridge_array_data(list), sizeof(*key));
    *level = found;
    return true;
}

// MenuTransitionsHelper.StartMultiplayerLevel (the overload that does the work)
static void hook_start_level(void *self, void *mode, const BeatmapKey *key, void *level, void *data, void *colors,
                             void *modifiers, void *player, void *practice, void *back_text, bool test_sounds,
                             void *before, void *after, void *finished, void *disconnected, const MethodInfo *mi)
{
    BeatmapKey other;
    song_info_stand_in(NULL, NULL, 0);
    if (!level) {
        if (stand_in(&other, &level)) {
            Chart real;
            chart_of(key, &real);
            song_info_stand_in(real.level_id, key->characteristic, key->difficulty);
            LOG("songs: this console doesn't have the song: watching with a stand-in");
            key = &other;
            data = NULL;
        } else {
            LOG("songs: this console doesn't have the song, and there is no stand-in");
        }
    }
    orig_start_level(self, mode, key, level, data, colors, modifiers, player, practice, back_text, test_sounds, before,
                     after, finished, disconnected, mi);
}

// MultiplayerSessionManager.StartSession
static void hook_start_session(void *self, int32_t type, void *players, const MethodInfo *mi)
{
    orig_start_session(self, type, players, mi);
    song_info_session(self);
    memset(&g_selected, 0, sizeof(g_selected));
    if (server_applied() && custommaps_find("custommaps_has_hash"))
        ((void (*)(void *, Il2CppString *, bool, const MethodInfo *))g_set_player_state)(
            self, il2cpp.string_new("modded"), true, NULL);
}

bool songs_install(void)
{
    g_set_player_state = bridge_method_addr(NULL, "", "MultiplayerSessionManager", "SetLocalPlayerState", 2);
    // The guards first and the song selection last: if one is missing, the lobby offers no custom songs.
    return g_set_player_state &&
           hook_named("MenuTransitionsHelper", "", "StartMultiplayerLevel", 14, (void *)hook_start_level,
                      (void **)&orig_start_level) &&
           hook_named("MultiplayerLevelLoader", "", "LoadBeatmapLevelDataAsync", 1, (void *)hook_load_level,
                      (void **)&orig_load_level) &&
           hook_named("LobbyGameStateController", "", "HandleMenuRpcManagerSetSelectedBeatmap", 2,
                      (void *)hook_set_selected, (void **)&orig_set_selected) &&
           hook_named("LobbyPlayersDataModel", "", "HandleMenuRpcManagerRecommendBeatmap", 2, (void *)hook_recommend,
                      (void **)&orig_recommend) &&
           hook_named("LobbyPlayersDataModel", "", "SetLocalPlayerBeatmapLevel", 1, (void *)hook_set_local,
                      (void **)&orig_set_local) &&
           hook_named("NetworkPlayerEntitlementChecker", "", "GetEntitlementStatus", 1, (void *)hook_get_entitlement,
                      (void **)&orig_get_entitlement) &&
           hook_named("MultiplayerSessionManager", "", "StartSession", 2, (void *)hook_start_session,
                      (void **)&orig_start_session) &&
           hook_named("MultiplayerLevelSelectionFlowCoordinator", "", "get_enableCustomLevels", 0,
                      (void *)hook_enable_custom, NULL);
}
