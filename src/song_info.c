#include "song_info.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "log.h"
#include "mp_beatmap.h"
#include "server.h"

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
static void *g_session; // MultiplayerSessionManager, lives as long as the game

static uintptr_t g_get_level, g_put_bytes, g_is_connected, g_get_player, g_local_user, g_cancel, g_set_text,
    g_set_sprite, g_set_active;

static void (*orig_deserialize)(void *, void *, int32_t, void *, const MethodInfo *);
static void (*orig_set_beatmap)(void *, const BeatmapKey *, const MethodInfo *);
static void (*orig_set_data)(void *, void *, void *, bool, bool, void *, const MethodInfo *);
static void (*orig_asked)(void *, Il2CppString *, const MethodInfo *);

static const char *hash_of(const char *level_id)
{
    const size_t prefix = strlen(CUSTOM_PREFIX);
    return strncmp(level_id, CUSTOM_PREFIX, prefix) == 0 && strlen(level_id) == prefix + 40 ? level_id + prefix : NULL;
}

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
    const char *hash = hash_of(id);
    const MpBeatmap *map = hash ? known(hash) : NULL;
    *author = map ? map->author : "";
    return map && map->name[0] ? map->name : "Unknown custom song";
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

// BeatmapSelectionView.SetBeatmap (the next level, this player's suggestion): for a level it doesn't know, the game
// leaves the previous song on display. LevelBar.Setup(BeatmapKey) is inlined here, so it can't be hooked itself.
static void hook_set_beatmap(void *view, const BeatmapKey *key, const MethodInfo *mi)
{
    orig_set_beatmap(view, key, mi);
    void *self = AT(view, 0x20, void *); // _levelBar
    if (!self)
        return;
    static const char *const difficulties[] = {"Easy", "Normal", "Hard", "Expert", "Expert+"};
    const char *author = "", *name = missing_name(AT(self, 0x90, void *), key->level_id, &author);
    if (!name)
        return;
    // Stop the previous song's cover from arriving late.
    if (AT(self, 0x98, void *))
        ((void (*)(void *, const MethodInfo *))g_cancel)(AT(self, 0x98, void *), NULL);
    set_active(AT(self, 0x40, void *), true);
    set_active(AT(self, 0x48, void *), false);
    set_text(AT(self, 0x28, void *), name);
    set_text(AT(self, 0x30, void *), author);
    set_sprite(AT(self, 0x20, void *), AT(self, 0x88, void *));
    if (AT(self, 0x60, bool)) {
        set_text(AT(self, 0x68, void *), key->difficulty >= 0 && key->difficulty < 5 ? difficulties[key->difficulty] : "");
        set_sprite(AT(self, 0x70, void *), key->characteristic ? AT(key->characteristic, 0x18, void *) : NULL);
    }
    if (AT(self, 0x78, bool))
        set_sprite(AT(self, 0x80, void *), AT(self, 0x88, void *));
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

void song_info_send(void *players_model, const char *level_id, const char *characteristic, int difficulty)
{
    static MpBeatmap map;
    static uint8_t bytes[MP_TAIL_MAX + 2048];
    const char *hash = hash_of(level_id);
    if (!hash || !characteristic[0] || !g_ready || !server_applied() || !g_session ||
        !((bool (*)(void *, const MethodInfo *))g_is_connected)(g_session, NULL))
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
           hook_named("BeatmapSelectionView", "", "SetBeatmap", 1, (void *)hook_set_beatmap,
                      (void **)&orig_set_beatmap);
}
