#include "song_info.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <orbis/libkernel.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "custommaps.h"
#include "log.h"
#include "mp_beatmap.h"
#include "server.h"
#include "songs.h"

// NetworkPacketSerializer<ByteEnum, object>.INetworkPacketSubSerializer.Deserialize (code shared by all of them)
#define RVA_SUB_DESERIALIZE 0x18CA860
#define TYPE_MULTIPLAYER_CORE 100
#define CUSTOM_PREFIX "custom_level_"
#define KNOWN_MAX 32

#define AT(obj, offset, type) (*(type *)((uint8_t *)(obj) + (offset)))

typedef struct {
    void *characteristic;
    int32_t difficulty;
    Il2CppString *level_id;
} BeatmapKey;

static MpBeatmap g_known[KNOWN_MAX]; // songs other players named (main thread), the oldest is replaced
static int g_next;
static bool g_ready; // everything below was found
static void *g_levels_model; // BeatmapLevelsModel, lives as long as the game
static void *g_session; // MultiplayerSessionManager, lives as long as the game

static uintptr_t g_get_level, g_put_bytes, g_is_connected, g_get_player, g_local_user, g_cancel, g_set_text,
    g_set_sprite, g_set_active;

static void (*orig_deserialize)(void *, void *, int32_t, void *, const MethodInfo *);
static void (*orig_set_beatmap)(void *, const BeatmapKey *, const MethodInfo *);
static void (*orig_set_data)(void *, void *, void *, bool, bool, void *, const MethodInfo *);
static void (*orig_results)(void *, void *, BeatmapKey, bool, bool, const MethodInfo *);
static void (*orig_asked)(void *, Il2CppString *, const MethodInfo *);

// Song displays that show a missing song, to update them. The handles keep the objects' memory valid; a display the
// game destroyed has no native object any more (m_CachedPtr).
static struct {
    uint32_t view; // GC handle of a BeatmapSelectionView, 0: free
    void *characteristic; // an asset, never unloaded
    int32_t difficulty;
    char level_id[128];
} g_shown[4];
static char g_note[64], g_note_level[128];
static struct {
    void *characteristic; // an asset, never unloaded
    int32_t difficulty;
    char level_id[128]; // "" = the level that started is the real one
} g_stood_in;

static MpBeatmap *known(const char *hash)
{
    for (int i = 0; i < KNOWN_MAX; i++)
        if (g_known[i].hash[0] && strcasecmp(g_known[i].hash, hash) == 0)
            return &g_known[i];
    return NULL;
}

// MultiplayerSessionManager's messages. The game skips MultiplayerCore's type by itself; this reads it before that.
static void hook_deserialize(void *self, void *reader, int32_t length, void *player, const MethodInfo *mi)
{
    static MpBeatmap map;
    Il2CppArray *data = AT(reader, 0x10, Il2CppArray *);
    const int32_t pos = AT(reader, 0x18, int32_t), size = AT(reader, 0x1C, int32_t);
    if (g_session && self == AT(g_session, 0x40, void *) && data && pos >= 0 && length > 1 && length <= size - pos) {
        const uint8_t *message = (const uint8_t *)bridge_array_data(data) + pos;
        if (message[0] == TYPE_MULTIPLAYER_CORE && server_applied() &&
            mp_beatmap_read(message + 1, (size_t)length - 1, &map)) {
            MpBeatmap *slot = known(map.hash);
            if (!slot) {
                slot = &g_known[g_next];
                g_next = (g_next + 1) % KNOWN_MAX;
                LOG("song info: %s is \"%s\"", map.hash, map.name);
            }
            *slot = map;
        }
    }
    orig_deserialize(self, reader, length, player, mi);
}

static void *level_of(void *levels_model, Il2CppString *level_id)
{
    return levels_model && level_id
               ? ((void *(*)(void *, Il2CppString *, const MethodInfo *))g_get_level)(levels_model, level_id, NULL)
               : NULL;
}

// The name of a custom level this console doesn't have, or NULL if it has it (or it isn't one).
static const char *missing_name(void *levels_model, Il2CppString *level_id, const char **author)
{
    char id[128] = "";
    if (level_id)
        bridge_string_utf8(level_id, id, sizeof(id));
    if (!server_applied() || strncmp(id, CUSTOM_PREFIX, strlen(CUSTOM_PREFIX)) != 0 || level_of(levels_model, level_id))
        return NULL;
    const char *hash = songs_hash(id);
    const MpBeatmap *map = hash ? known(hash) : NULL;
    *author = map ? map->author : "";
    return map && map->name[0] ? map->name : "Unknown custom song";
}

static void remember(void *view, const BeatmapKey *key, bool missing)
{
    int slot = -1;
    for (int i = 0; i < 4; i++) {
        void *old = g_shown[i].view ? il2cpp.gchandle_get_target(g_shown[i].view) : NULL;
        if (g_shown[i].view && (old == view || !old || !AT(old, 0x10, void *))) {
            il2cpp.gchandle_free(g_shown[i].view);
            memset(&g_shown[i], 0, sizeof(g_shown[i]));
        }
        if (!g_shown[i].view)
            slot = i;
    }
    if (!missing || slot < 0)
        return;
    g_shown[slot].view = il2cpp.gchandle_new(view, false);
    g_shown[slot].characteristic = key->characteristic;
    g_shown[slot].difficulty = key->difficulty;
    bridge_string_utf8(key->level_id, g_shown[slot].level_id, sizeof(g_shown[slot].level_id));
}

static void set_text(void *text, const char *value)
{
    if (text)
        ((void (*)(void *, Il2CppString *, const MethodInfo *))g_set_text)(text, il2cpp.string_new(value), NULL);
}

static void set_sprite(void *image, void *sprite)
{
    if (image)
        ((void (*)(void *, void *, const MethodInfo *))g_set_sprite)(image, sprite, NULL);
}

static void set_active(void *object, bool active)
{
    if (object)
        ((void (*)(void *, bool, const MethodInfo *))g_set_active)(object, active, NULL);
}

// For a level it doesn't know, LevelBar.Setup(BeatmapKey) leaves the previous song on display. This shows what the
// other players said about it. False if the console has the level. (Setup is inlined, so it can't be hooked itself.)
static bool show_missing(void *self, const BeatmapKey *key)
{
    g_levels_model = AT(self, 0x90, void *);
    static const char *const difficulties[] = {"Easy", "Normal", "Hard", "Expert", "Expert+"};
    const char *author = "", *name = missing_name(AT(self, 0x90, void *), key->level_id, &author);
    if (!name)
        return false;
    // Stop the previous song's cover from arriving late.
    if (AT(self, 0x98, void *))
        ((void (*)(void *, const MethodInfo *))g_cancel)(AT(self, 0x98, void *), NULL);
    set_active(AT(self, 0x40, void *), true);
    set_active(AT(self, 0x48, void *), false);
    set_text(AT(self, 0x28, void *), name);
    char id[128], line[384];
    bridge_string_utf8(key->level_id, id, sizeof(id));
    const bool noted = g_note[0] && strcmp(id, g_note_level) == 0;
    snprintf(line, sizeof(line), "%s%s%s", author, noted && author[0] ? " - " : "", noted ? g_note : "");
    set_text(AT(self, 0x30, void *), line);
    set_sprite(AT(self, 0x20, void *), AT(self, 0x88, void *));
    if (AT(self, 0x60, bool)) {
        set_text(AT(self, 0x68, void *), key->difficulty >= 0 && key->difficulty < 5 ? difficulties[key->difficulty] : "");
        set_sprite(AT(self, 0x70, void *), key->characteristic ? AT(key->characteristic, 0x18, void *) : NULL);
    }
    if (AT(self, 0x78, bool))
        set_sprite(AT(self, 0x80, void *), AT(self, 0x88, void *));
    return true;
}

// BeatmapSelectionView.SetBeatmap: the next level, this player's suggestion.
static void hook_set_beatmap(void *view, const BeatmapKey *key, const MethodInfo *mi)
{
    orig_set_beatmap(view, key, mi);
    void *bar = AT(view, 0x20, void *); // _levelBar
    if (bar)
        remember(view, key, show_missing(bar, key));
}

void song_info_stand_in(const char *level_id, void *characteristic, int difficulty)
{
    snprintf(g_stood_in.level_id, sizeof(g_stood_in.level_id), "%s", level_id ? level_id : "");
    g_stood_in.characteristic = characteristic;
    g_stood_in.difficulty = difficulty;
}

// MultiplayerResultsViewController.Init: gets the level that was started, which may be the stand-in.
static void hook_results(void *self, void *data, BeatmapKey key, bool to_lobby, bool to_menu, const MethodInfo *mi)
{
    const bool stood_in = g_stood_in.level_id[0];
    if (stood_in) {
        key.characteristic = g_stood_in.characteristic;
        key.difficulty = g_stood_in.difficulty;
        key.level_id = il2cpp.string_new(g_stood_in.level_id);
    }
    orig_results(self, data, key, to_lobby, to_menu, mi);
    void *bar = AT(self, 0x90, void *); // _levelBar
    if (stood_in && bar)
        show_missing(bar, &key);
}

// Shows a level again on the displays that have it as a missing song.
static void show_again(const char *level_id)
{
    for (int i = 0; i < 4; i++) {
        void *view = g_shown[i].view ? il2cpp.gchandle_get_target(g_shown[i].view) : NULL;
        if (!view || !AT(view, 0x10, void *) || strcmp(g_shown[i].level_id, level_id) != 0)
            continue;
        const BeatmapKey key = {g_shown[i].characteristic, g_shown[i].difficulty, il2cpp.string_new(level_id)};
        hook_set_beatmap(view, &key, NULL);
    }
}

void song_info_note(const char *level_id, const char *note)
{
    snprintf(g_note_level, sizeof(g_note_level), "%s", level_id);
    snprintf(g_note, sizeof(g_note), "%s", note);
    show_again(level_id);
}

bool song_info_refresh(const char *level_id)
{
    if (!g_levels_model || !level_of(g_levels_model, il2cpp.string_new(level_id)))
        return false;
    show_again(level_id);
    return true;
}

bool song_info_needs_unsupported(const char *level_id, const char *characteristic, int difficulty)
{
    const char *hash = songs_hash(level_id);
    const MpBeatmap *map = hash ? known(hash) : NULL;
    return map && strcmp(map->characteristic, characteristic) == 0 &&
           (mp_beatmap_requires(map, (uint32_t)difficulty, "Noodle Extensions") ||
            mp_beatmap_requires(map, (uint32_t)difficulty, "Mapping Extensions"));
}

bool song_info_connected(void)
{
    return g_ready && g_session && ((bool (*)(void *, const MethodInfo *))g_is_connected)(g_session, NULL);
}

// GameServerPlayerTableCell.SetData: the player list, where such a level has no name.
static void hook_set_data(void *self, void *player, void *data, bool kick, bool select, void *task,
                          const MethodInfo *mi)
{
    orig_set_data(self, player, data, kick, select, task, mi);
    const char *author, *name = missing_name(AT(self, 0x118, void *), AT(data, 0x10, BeatmapKey).level_id, &author);
    if (name)
        set_text(AT(self, 0x90, void *), name);
}

static void utf8(Il2CppString *text, char *out, size_t cap)
{
    out[0] = 0;
    if (text)
        bridge_string_utf8(text, out, cap);
}

// The difficulties and required mods of a song on this console, from its Info.dat.
static bool own_details(MpBeatmap *map, const char *level_id)
{
    static char path[640], text[256 * 1024];
    custommaps_level_folder_fn folder = (custommaps_level_folder_fn)custommaps_find("custommaps_level_folder");
    if (!folder || folder(level_id, path, sizeof(path) - 16) != 0)
        return false;
    const size_t end = strlen(path);
    strcpy(path + end, "/Info.dat");
    int fd = sceKernelOpen(path, 0, 0);
    if (fd < 0) {
        strcpy(path + end, "/info.dat");
        fd = sceKernelOpen(path, 0, 0);
    }
    if (fd < 0)
        return false;
    const ssize_t n = sceKernelRead(fd, text, sizeof(text));
    sceKernelClose(fd);
    return n > 0 && n < (ssize_t)sizeof(text) && mp_beatmap_details(map, text, (size_t)n);
}

void song_info_send(void *players_model, const char *level_id, const char *characteristic, int difficulty)
{
    static MpBeatmap map;
    static uint8_t bytes[MP_TAIL_MAX + 2048];
    const char *hash = songs_hash(level_id);
    if (!hash || !characteristic[0] || !server_applied() || !song_info_connected())
        return;
    void *manager = AT(g_session, 0xB8, void *);                 // _connectedPlayerManager
    void *queue = manager ? AT(manager, 0xA0, void *) : NULL;    // _reliableDataWriter
    if (!queue)
        return;
    void *level = level_of(AT(players_model, 0x20, void *), il2cpp.string_new(level_id));
    if (level) {
        memset(&map, 0, sizeof(map));
        utf8(AT(level, 0x20, Il2CppString *), map.name, sizeof(map.name));
        utf8(AT(level, 0x28, Il2CppString *), map.sub_name, sizeof(map.sub_name));
        utf8(AT(level, 0x30, Il2CppString *), map.author, sizeof(map.author));
        Il2CppArray *mappers = AT(level, 0x38, Il2CppArray *);
        if (mappers && il2cpp.array_length(mappers) > 0)
            utf8((Il2CppString *)bridge_array_data(mappers)[0], map.mapper, sizeof(map.mapper));
        map.bpm = AT(level, 0x48, float);
        map.duration = AT(level, 0x5C, float);
    } else {
        // Another player's song: pass on what they said about it.
        const MpBeatmap *other = known(hash);
        if (!other)
            return;
        map = *other;
        if (strcmp(map.characteristic, characteristic) != 0)
            map.tail_len = 0;
    }
    snprintf(map.hash, sizeof(map.hash), "%s", hash);
    snprintf(map.characteristic, sizeof(map.characteristic), "%s", characteristic);
    map.difficulty = (uint32_t)difficulty;
    // The server ignores a suggestion whose packet doesn't list its difficulty, but accepts one without a packet.
    if ((level && !own_details(&map, level_id)) || !mp_beatmap_lists(&map, map.difficulty)) {
        LOG("song info: %s: difficulties unknown, nothing sent", level_id);
        return;
    }

    // An empty queue starts with the sender (us), the receiver (everyone) and no options, as the game's Send does.
    size_t start = 0;
    if (AT(queue, 0x18, int32_t) == 0) {
        const uint8_t head[3] = {0, 0x7F, 0};
        memcpy(bytes, head, sizeof(head));
        start = sizeof(head);
    }
    const size_t len = mp_beatmap_write(&map, bytes + start, sizeof(bytes) - start);
    Il2CppClass *byte_class = len ? bridge_find_class(NULL, "System", "Byte") : NULL;
    Il2CppArray *array = byte_class ? il2cpp.array_new(byte_class, start + len) : NULL;
    if (!array) {
        LOG("song info: %s not sent", level_id);
        return;
    }
    memcpy(bridge_array_data(array), bytes, start + len);
    ((void (*)(void *, Il2CppArray *, int32_t, int32_t, const MethodInfo *))g_put_bytes)(queue, array, 0,
                                                                                       (int32_t)(start + len), NULL);
    LOG("song info: told the others about \"%s\"", map.name);
}

// LobbyPlayersDataModel.HandleMenuRpcManagerGetRecommendedBeatmap: someone (e.g. a new player) asks for our suggestion.
static void hook_asked(void *self, Il2CppString *user_id, const MethodInfo *mi)
{
    Il2CppString *me = ((Il2CppString * (*)(void *, const MethodInfo *)) g_local_user)(self, NULL);
    void *data = me ? ((void *(*)(void *, Il2CppString *, const MethodInfo *))g_get_player)(self, me, NULL) : NULL;
    if (data) {
        const BeatmapKey *key = &AT(data, 0x10, BeatmapKey);
        char level_id[128], characteristic[64];
        utf8(key->level_id, level_id, sizeof(level_id));
        utf8(key->characteristic ? AT(key->characteristic, 0x30, Il2CppString *) : NULL, characteristic,
             sizeof(characteristic));
        song_info_send(self, level_id, characteristic, key->difficulty);
    }
    orig_asked(self, user_id, mi);
}

void song_info_session(void *session_manager) { g_session = session_manager; }

bool song_info_install(void)
{
    const struct {
        uintptr_t *out;
        const char *ns, *klass, *method;
        int argc;
    } calls[] = {
        {&g_get_level, "", "BeatmapLevelsModel", "GetBeatmapLevel", 1},
        {&g_put_bytes, "LiteNetLib.Utils", "NetDataWriter", "Put", 3},
        {&g_is_connected, "", "MultiplayerSessionManager", "get_isConnected", 0},
        {&g_get_player, "", "LobbyPlayersDataModel", "get_Item", 1},
        {&g_local_user, "", "LobbyPlayersDataModel", "get_localUserId", 0},
        {&g_cancel, "System.Threading", "CancellationTokenSource", "Cancel", 0},
        {&g_set_text, "TMPro", "TMP_Text", "set_text", 1},
        {&g_set_sprite, "UnityEngine.UI", "Image", "set_sprite", 1},
        {&g_set_active, "UnityEngine", "GameObject", "SetActive", 1},
    };
    for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); i++) {
        *calls[i].out = bridge_method_addr(NULL, calls[i].ns, calls[i].klass, calls[i].method, calls[i].argc);
        if (!*calls[i].out) {
            LOG("song info: %s.%s not found: staying off", calls[i].klass, calls[i].method);
            return false;
        }
    }
    g_ready = true;
    return hook_install("NetworkPacketSerializer.Deserialize", il2cpp_module.base + RVA_SUB_DESERIALIZE,
                        (void *)hook_deserialize, (void **)&orig_deserialize) &&
           hook_named("LobbyPlayersDataModel", "", "HandleMenuRpcManagerGetRecommendedBeatmap", 1, (void *)hook_asked,
                      (void **)&orig_asked) &&
           hook_named("GameServerPlayerTableCell", "", "SetData", 5, (void *)hook_set_data, (void **)&orig_set_data) &&
           hook_named("MultiplayerResultsViewController", "", "Init", 4, (void *)hook_results,
                      (void **)&orig_results) &&
           hook_named("BeatmapSelectionView", "", "SetBeatmap", 1, (void *)hook_set_beatmap,
                      (void **)&orig_set_beatmap);
}
