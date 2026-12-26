// Lobbies and levels with more than five players (players.h). Follows MultiplayerCore's PlayerCountPatcher,
// IntroAnimationPatches, OutroAnimationPatches and CenterRingLightsPatcher (MIT License, Copyright (c) 2021 Goobwabber).
//
// The game's animations have tracks for a fixed number of players, and IL2CPP on PS4 doesn't check array bounds: with
// more players the game would read past the ends of those arrays. That can happen in any lobby on the server, not only in
// ones made here.

#include "players.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "log.h"
#include "server.h"

#define AT(obj, off, type) (*(type *)((uint8_t *)(obj) + (off)))

// Fields (2.04 dump).
#define ARRAY_LENGTH 0x18
#define LIST_ITEMS 0x10 // List<T>
#define LIST_SIZE  0x18

#define CREATE_VIEW_FORM     0x88 // CreateServerViewController
#define CREATE_VIEW_SETTINGS 0x98
#define SETTINGS_PLAYERS     0x10 // MultiplayerModeSettings.createServerPlayersCount
#define FORM_PLAYERS_LIST    0x20 // CreateServerFormController._maxPlayersList
#define FLOAT_LIST_VALUES    0x30 // FormattedFloatListSettingsController
#define FLOAT_LIST_VALUE     0x50
#define FLOW_CREATE_VIEW     0xD8 // MultiplayerModeSelectionFlowCoordinator

#define LOBBY_INNER_RADIUS 0x20 // MultiplayerLobbyController
#define LOBBY_OUTER_RADIUS 0x24
#define LOBBY_CENTER_STAGE 0x30
#define STAGE_LOBBY_MODEL  0x30 // MultiplayerLobbyCenterStageManager

#define MANAGER_PLAYERS 0xE0 // MultiplayerPlayersManager._allActiveAtGameStartPlayers

#define INTRO_DIRECTOR     0x20 // MultiplayerIntroAnimationController
#define INTRO_TRACKS       0x28
#define INTRO_RING_TRACKS  0x30
#define INTRO_PROPERTIES   0x38
#define INTRO_MANAGER      0x70
#define INTRO_BOUND        0x98
#define TIMELINE_TRACKS    0x30 // TimelineAsset.m_CacheOutputTracks
#define TRACK_MUTED        0x29 // TrackAsset.m_Muted

#define OUTRO_RING_TRACKS  0x38 // MultiplayerOutroAnimationController
#define OUTRO_PROPERTIES   0x48
#define OUTRO_RESULTS      0x58
#define OUTRO_MANAGER      0xA0
#define PYRAMID_SPAWN_POINTS 0x28 // MultiplayerResultsPyramidView

#define LIGHTS_HEIGHTS      0x20 // MultiplayerLocalActiveCenterRingLightsController
#define LIGHTS_LINES        0x28
#define LIGHTS_RESIZE       0x30
#define LIGHTS_LAYOUT       0x38
#define LIGHTS_SPAWN_CENTER 0x40
#define LAYOUT_SPOTS        0x14
#define RESIZE_EDGE_DISTANCE 0x3C
#define SPAWN_CENTER_DISTANCE 0x3C

#define MIN_PLAYERS 2
#define MAX_REMOTES 126 // connection ids
#define MAX_BATCHES 32

typedef struct { float x, y, z; } Vector3;
typedef struct { float x, y, z, w; } Quaternion;

// CreateServerFormData, 0x50 bytes, passed on the stack.
typedef struct {
    uint64_t password[2];
    int32_t max_players;
    uint8_t rest[0x3C];
} FormData;
_Static_assert(sizeof(FormData) == 0x50, "CreateServerFormData");

static const BtConfig *g_config;

static void (*orig_create_setup)(void *, void *, const MethodInfo *);
static void (*orig_create_finished)(void *, bool, FormData, const MethodInfo *);
static void (*orig_activate_lobby)(void *, const MethodInfo *);
static void (*orig_play_intro)(void *, float, void *, const MethodInfo *);
static void (*orig_skip_intro)(void *, const MethodInfo *);
static void (*orig_bind_intro)(void *, const MethodInfo *);
static void (*orig_intro_completed)(void *, const MethodInfo *);
static void (*orig_bind_outro)(void *, const MethodInfo *);
static void (*orig_bind_rings)(void *, Il2CppArray *, bool, bool, void *, const MethodInfo *);
static void (*orig_setup_results)(void *, void *, void *, void *, const MethodInfo *);
static void (*orig_resize_lights)(void *, const MethodInfo *);

static int length(void *array) { return array ? AT(array, ARRAY_LENGTH, int32_t) : 0; }
static int min(int a, int b) { return a < b ? a : b; }

static void set_ref(void *obj, size_t offset, void *value)
{
    void **field = &AT(obj, offset, void *);
    if (il2cpp.gc_wbarrier_set_field)
        il2cpp.gc_wbarrier_set_field(obj, field, value);
    else
        *field = value;
}

// Calls a method found by name on the object's class (inherited ones too). NULL and *ok = false on failure.
static Il2CppObject *call(void *obj, const char *name, int argc, void **args, bool *ok)
{
    char err[256] = "";
    const MethodInfo *method = NULL;
    // il2cpp_class_get_method_from_name also searches the base classes.
    if (*ok && obj)
        method = il2cpp.class_get_method_from_name(bridge_object_class(obj), name, argc);
    Il2CppObject *result = method ? bridge_invoke(method, obj, args, err, sizeof(err)) : NULL;
    if (*ok && (!method || err[0])) {
        LOG("players: %s: %s", name, method ? err : "not found");
        *ok = false;
    }
    return result;
}

// ---- More than five in "Create Server" ----

static void hook_create_setup(void *self, void *settings, const MethodInfo *mi)
{
    void *list = AT(AT(self, CREATE_VIEW_FORM, void *), FORM_PLAYERS_LIST, void *);
    Il2CppClass *single = bridge_find_class(NULL, "System", "Single");
    const int max = g_config->max_players;
    if (server_applied() && single && max >= MIN_PLAYERS) {
        Il2CppArray *values = il2cpp.array_new(single, max - MIN_PLAYERS + 1);
        for (int i = 0; i <= max - MIN_PLAYERS; i++)
            ((float *)bridge_array_data(values))[i] = (float)(MIN_PLAYERS + i);
        set_ref(list, FLOAT_LIST_VALUES, values);
        int32_t *count = &AT(settings, SETTINGS_PLAYERS, int32_t);
        *count = *count < MIN_PLAYERS ? MIN_PLAYERS : min(*count, max);
    }
    orig_create_setup(self, settings, mi);
}

// The form's own code limits the number to five; the list still has the chosen one.
static void hook_create_finished(void *self, bool success, FormData data, const MethodInfo *mi)
{
    void *view = AT(self, FLOW_CREATE_VIEW, void *);
    if (success && server_applied()) {
        const int chosen = (int)AT(AT(AT(view, CREATE_VIEW_FORM, void *), FORM_PLAYERS_LIST, void *), FLOAT_LIST_VALUE, float);
        if (chosen > data.max_players && chosen <= g_config->max_players) {
            data.max_players = chosen;
            void *settings = AT(view, CREATE_VIEW_SETTINGS, void *);
            if (settings)
                AT(settings, SETTINGS_PLAYERS, int32_t) = chosen;
        }
        LOG("players: creating a server for %d", data.max_players);
    }
    orig_create_finished(self, success, data, mi);
}

// ---- The lobby ----

// The players stand in a circle that grows with the lobby. The screens in the middle grow with it, to stay readable.
static void hook_activate_lobby(void *self, const MethodInfo *mi)
{
    const float inner = 1.0f, outer = 4.4f;
    AT(self, LOBBY_INNER_RADIUS, float) = inner;
    AT(self, LOBBY_OUTER_RADIUS, float) = outer;
    orig_activate_lobby(self, mi);

    bool ok = true;
    void *stage = AT(self, LOBBY_CENTER_STAGE, void *);
    Il2CppObject *config = call(AT(stage, STAGE_LOBBY_MODEL, void *), "get_configuration", 0, NULL, &ok);
    int players = config ? *(int32_t *)il2cpp.object_unbox(config) : 0;
    if (players < 1)
        return;
    players |= 1; // the game leaves a spot free with an even number
    const float radius = inner / cosf((180.0f - 180.0f / (float)players) / 2.0f * (float)M_PI / 180.0f);
    const float scale = radius > outer ? radius / outer : 1.0f;
    Vector3 v = {scale, scale, scale};
    call(call(stage, "get_transform", 0, NULL, &ok), "set_localScale", 1, (void *[]){&v}, &ok);
}

// ---- Lists of players ----

static bool is_list(void *obj)
{
    if (obj && strcmp(il2cpp.class_get_name(bridge_object_class(obj)), "List`1") == 0)
        return true;
    LOG("players: not a list: %s", obj ? il2cpp.class_get_name(bridge_object_class(obj)) : "null");
    return false;
}

static int list_size(void *list) { return AT(list, LIST_SIZE, int32_t); }
static void *list_item(void *list, int i) { return bridge_array_data(AT(list, LIST_ITEMS, Il2CppArray *))[i]; }

// A new list of the same type with only these items, at most as many as the old one has room for.
static void *sublist(void *list, void *const *items, int count)
{
    Il2CppObject *copy = il2cpp.object_new(bridge_object_class(list));
    // A clone has the right array class, whatever T is.
    bool ok = copy != NULL;
    Il2CppArray *array = (Il2CppArray *)call(AT(list, LIST_ITEMS, void *), "Clone", 0, NULL, &ok);
    if (!ok || length(array) < count)
        return NULL;
    set_ref(copy, LIST_ITEMS, array);
    for (int i = 0; i < length(array); i++)
        bridge_array_set_ref(array, i, i < count ? items[i] : NULL);
    AT(copy, LIST_SIZE, int32_t) = count;
    return copy;
}

// The players of a level apart from this one. Returns how many; *me: this player, NULL if not in the list.
static int remote_players(void *list, void *remotes[MAX_REMOTES], void **me)
{
    int count = 0;
    bool ok = true;
    *me = NULL;
    for (int i = 0; i < list_size(list) && count < MAX_REMOTES; i++) {
        void *player = list_item(list, i);
        Il2CppObject *is_me = call(player, "get_isMe", 0, NULL, &ok);
        if (is_me && *(uint8_t *)il2cpp.object_unbox(is_me))
            *me = player;
        else
            remotes[count++] = player;
    }
    return count;
}

// ---- The intro ----
//
// Its timeline brings in a fixed number of players. With more, they come in batches: a copy of the timeline's player
// for each further batch runs at the same time, without sound.

static int g_batch, g_batches = 1;
static uint32_t g_extra[MAX_BATCHES]; // GC handles of the copies
static int g_extra_count;

static int intro_capacity(void *self)
{
    return min(length(AT(self, INTRO_PROPERTIES, void *)),
               min(length(AT(self, INTRO_TRACKS, void *)), length(AT(self, INTRO_RING_TRACKS, void *))));
}

static int count_batches(void *self)
{
    void *remotes[MAX_REMOTES], *me;
    void *list = AT(AT(self, INTRO_MANAGER, void *), MANAGER_PLAYERS, void *);
    const int capacity = intro_capacity(self);
    if (capacity < 1 || !is_list(list))
        return 1;
    const int count = remote_players(list, remotes, &me);
    const int batches = (count + capacity - 1) / capacity;
    LOG("players: intro for %d others, %d at a time", count, capacity);
    return batches < 1 ? 1 : min(batches, MAX_BATCHES);
}

static void hook_bind_intro(void *self, const MethodInfo *mi)
{
    void *remotes[MAX_REMOTES + 1], *me;
    void *manager = AT(self, INTRO_MANAGER, void *);
    void *all = AT(manager, MANAGER_PLAYERS, void *);
    if (g_batches <= 1 || AT(self, INTRO_BOUND, bool)) {
        orig_bind_intro(self, mi);
        return;
    }
    // Even batches: the game doesn't animate the score ring of a player who is alone.
    const int count = remote_players(all, remotes, &me);
    const int first = count * g_batch / g_batches, end = count * (g_batch + 1) / g_batches;
    int n = min(end - first, intro_capacity(self));
    memmove(remotes, remotes + first, n * sizeof(remotes[0]));
    if (g_batch == 0 && me)
        remotes[n++] = me;
    void *part = sublist(all, remotes, n);
    if (!part) {
        LOG("players: no intro for batch %d", g_batch);
        return;
    }
    set_ref(manager, MANAGER_PLAYERS, part);
    orig_bind_intro(self, mi);
    set_ref(manager, MANAGER_PLAYERS, all);
}

static void *copy_director(void *director)
{
    bool ok = true;
    Il2CppClass *go_class = bridge_find_class(NULL, "UnityEngine", "GameObject");
    Il2CppObject *go = go_class ? il2cpp.object_new(go_class) : NULL;
    call(go, ".ctor", 0, NULL, &ok);
    Il2CppObject *type = bridge_type_object(bridge_object_class(director));
    Il2CppObject *copy = call(go, "AddComponent", 1, (void *[]){type}, &ok);
    Il2CppObject *asset = call(director, "get_playableAsset", 0, NULL, &ok);
    // Below the game's own, so it goes away with the level.
    Il2CppObject *parent = call(director, "get_transform", 0, NULL, &ok);
    call(call(copy, "get_transform", 0, NULL, &ok), "SetParent", 1, (void *[]){parent}, &ok);
    if (ok && asset)
        call(copy, "set_playableAsset", 1, (void *[]){asset}, &ok);
    return ok && asset ? copy : NULL;
}

// Mutes the timeline's sound tracks or gives them back their state. The timeline outlives the level.
static void mute(void *director, bool on)
{
    static bool saved[64];
    bool ok = true;
    void *asset = call(director, "get_playableAsset", 0, NULL, &ok);
    if (!asset)
        return;
    if (on)
        call(asset, "UpdateOutputTrackCache", 0, NULL, &ok);
    Il2CppArray *tracks = AT(asset, TIMELINE_TRACKS, Il2CppArray *);
    for (int i = 0; ok && i < min(length(tracks), 64); i++) {
        void *track = bridge_array_data(tracks)[i];
        if (!track || strcmp(il2cpp.class_get_name(bridge_object_class(track)), "AudioTrack") != 0)
            continue;
        if (on)
            saved[i] = AT(track, TRACK_MUTED, bool);
        AT(track, TRACK_MUTED, bool) = on || saved[i];
    }
}

static void free_extra(bool pause)
{
    for (int i = 0; i < g_extra_count; i++) {
        bool ok = true;
        if (pause)
            call(il2cpp.gchandle_get_target(g_extra[i]), "Pause", 0, NULL, &ok);
        il2cpp.gchandle_free(g_extra[i]);
    }
    g_extra_count = 0;
}

// Runs the game's intro method once per batch: the later ones on copies, the first last and on the game's own.
static void run_intro(void *self, bool play, float duration, void *completed, const MethodInfo *mi)
{
    free_extra(false);
    g_batches = AT(self, INTRO_BOUND, bool) ? 1 : count_batches(self);
    void *director = AT(self, INTRO_DIRECTOR, void *);
    if (g_batches > 1)
        mute(director, true);
    for (g_batch = g_batches - 1; g_batch > 0; g_batch--) {
        void *copy = copy_director(director);
        if (!copy)
            continue;
        g_extra[g_extra_count++] = il2cpp.gchandle_new(copy, false);
        set_ref(self, INTRO_DIRECTOR, copy);
        AT(self, INTRO_BOUND, bool) = false;
        if (play)
            orig_play_intro(self, duration, completed, mi);
        else
            orig_skip_intro(self, mi);
        AT(self, INTRO_BOUND, bool) = false;
        set_ref(self, INTRO_DIRECTOR, director);
    }
    if (g_batches > 1)
        mute(director, false);
    if (play)
        orig_play_intro(self, duration, completed, mi);
    else
        orig_skip_intro(self, mi);
    g_batches = 1;
}

static void hook_play_intro(void *self, float duration, void *completed, const MethodInfo *mi)
{
    run_intro(self, true, duration, completed, mi);
}

static void hook_skip_intro(void *self, const MethodInfo *mi)
{
    run_intro(self, false, 0, NULL, mi);
}

// The game pauses its timeline at the end of the intro, which keeps everyone where they are.
static void hook_intro_completed(void *self, const MethodInfo *mi)
{
    free_extra(true);
    orig_intro_completed(self, mi);
}

// ---- The outro and the results ----

static int g_result_slots;
static bool (*g_get_facade)(void *manager, void *user_id, void **facade, const MethodInfo *);
static void (*g_hide_big_avatar)(void *facade, const MethodInfo *);

static void hook_bind_outro(void *self, const MethodInfo *mi)
{
    void *remotes[MAX_REMOTES], *me;
    void *manager = AT(self, OUTRO_MANAGER, void *);
    void *all = AT(manager, MANAGER_PLAYERS, void *);
    const int capacity = length(AT(self, OUTRO_PROPERTIES, void *));
    g_result_slots = length(AT(self, OUTRO_RESULTS, void *));
    const int count = is_list(all) ? remote_players(all, remotes, &me) : 0;
    if (count <= capacity) {
        orig_bind_outro(self, mi);
        return;
    }
    LOG("players: outro for %d of %d others", capacity, count);
    void *part = sublist(all, remotes, capacity);
    if (part) {
        set_ref(manager, MANAGER_PLAYERS, part);
        orig_bind_outro(self, mi);
        set_ref(manager, MANAGER_PLAYERS, all);
    }
    // The game does this only for those it animates: the leader's big picture would stay.
    for (int i = capacity; i < count; i++) {
        bool ok = true;
        void *facade = NULL, *id = call(remotes[i], "get_userId", 0, NULL, &ok);
        if (id && g_get_facade(manager, id, &facade, NULL) && facade)
            g_hide_big_avatar(facade, NULL);
    }
}

static void hook_bind_rings(void *self, Il2CppArray *rings, bool mock, bool duel, void *mocks, const MethodInfo *mi)
{
    const int capacity = length(AT(self, OUTRO_RING_TRACKS, void *));
    if (length(rings) > capacity) {
        Il2CppArray *part = il2cpp.array_new(bridge_find_class(NULL, "UnityEngine", "GameObject"), capacity);
        for (int i = 0; i < capacity; i++)
            bridge_array_set_ref(part, i, bridge_array_data(rings)[i]);
        rings = part;
    }
    orig_bind_rings(self, rings, mock, duel, mocks, mi);
}

// The best players stand on the pyramid; the results table lists everyone.
static void hook_setup_results(void *self, void *results, void *start, void *mid, const MethodInfo *mi)
{
    void *best[MAX_REMOTES];
    const int capacity = min(min(length(AT(self, PYRAMID_SPAWN_POINTS, void *)), g_result_slots), MAX_REMOTES);
    if (is_list(results) && list_size(results) > capacity) {
        for (int i = 0; i < capacity; i++)
            best[i] = list_item(results, i);
        void *part = sublist(results, best, capacity);
        if (part)
            results = part;
    }
    orig_setup_results(self, results, start, mid, mi);
}

// ---- Lights around the center ----

static Quaternion yaw(float degrees)
{
    const float half = degrees * (float)M_PI / 360.0f;
    return (Quaternion){0, sinf(half), 0, cosf(half)};
}

// A set of lines at every other player's side of the center. With more sides than sets, the sets are spread evenly.
static void hook_resize_lights(void *self, const MethodInfo *mi)
{
    Il2CppArray *heights = AT(self, LIGHTS_HEIGHTS, Il2CppArray *), *lines = AT(self, LIGHTS_LINES, Il2CppArray *);
    const int spots = AT(AT(self, LIGHTS_LAYOUT, void *), LAYOUT_SPOTS, int32_t);
    const int rows = length(heights), sets = rows ? length(lines) / rows : 0;
    if (!rows || spots <= 1 || spots <= sets) {
        orig_resize_lights(self, mi);
        return;
    }
    const float center = AT(AT(self, LIGHTS_SPAWN_CENTER, void *), SPAWN_CENTER_DISTANCE, float);
    const float edge = AT(AT(self, LIGHTS_RESIZE, void *), RESIZE_EDGE_DISTANCE, float);
    bool ok = true;
    for (int i = 0; ok && i < sets; i++) {
        const int spot = 1 + (2 * i + 1) * (spots - 1) / (2 * sets);
        const float angle = 360.0f / (float)spots * (float)spot, radians = angle * (float)M_PI / 180.0f;
        const Quaternion turn = yaw(angle);
        const float r = sqrtf(0.5f); // times a quarter turn around z
        Quaternion rotation = {turn.y * r, turn.y * r, turn.w * r, turn.w * r};
        for (int j = 0; ok && j < rows; j++) {
            void *line = bridge_array_data(lines)[(i + 1) % sets * rows + j];
            Vector3 position = {-edge * sinf(radians), ((float *)bridge_array_data(heights))[j],
                                center - edge * cosf(radians)};
            uint8_t yes = 1;
            call(call(line, "get_gameObject", 0, NULL, &ok), "SetActive", 1, (void *[]){&yes}, &ok);
            call(line, "set_position", 1, (void *[]){&position}, &ok);
            call(line, "set_rotation", 1, (void *[]){&rotation}, &ok);
        }
    }
}

bool players_install(const BtConfig *config)
{
    static const char kIntro[] = "MultiplayerIntroAnimationController", kOutro[] = "MultiplayerOutroAnimationController";
    g_config = config;
    *(uintptr_t *)&g_get_facade =
        bridge_method_addr(NULL, "", "MultiplayerPlayersManager", "TryGetConnectedPlayerController", 2);
    *(uintptr_t *)&g_hide_big_avatar =
        bridge_method_addr(NULL, "", "MultiplayerConnectedPlayerFacade", "HideBigAvatar", 0);
    if (!g_get_facade || !g_hide_big_avatar)
        return false;
    // First what keeps bigger levels from crashing, last what makes bigger lobbies.
    return hook_named(kIntro, "", "BindTimeline", 0, (void *)hook_bind_intro, (void **)&orig_bind_intro) &&
           hook_named(kIntro, "", "Completed", 0, (void *)hook_intro_completed, (void **)&orig_intro_completed) &&
           hook_named(kIntro, "", "PlayIntroAnimation", 2, (void *)hook_play_intro, (void **)&orig_play_intro) &&
           hook_named(kIntro, "", "TransitionToAfterIntroAnimationState", 0, (void *)hook_skip_intro,
                      (void **)&orig_skip_intro) &&
           hook_named("MultiplayerResultsPyramidView", "", "SetupResults", 3, (void *)hook_setup_results,
                      (void **)&orig_setup_results) &&
           hook_named(kOutro, "", "BindRingsAndAudio", 4, (void *)hook_bind_rings, (void **)&orig_bind_rings) &&
           hook_named(kOutro, "", "BindOutroTimeline", 0, (void *)hook_bind_outro, (void **)&orig_bind_outro) &&
           hook_named("MultiplayerLocalActiveCenterRingLightsController", "", "Resize", 0, (void *)hook_resize_lights,
                      (void **)&orig_resize_lights) &&
           hook_named("MultiplayerLobbyController", "", "ActivateMultiplayerLobby", 0, (void *)hook_activate_lobby,
                      (void **)&orig_activate_lobby) &&
           hook_named("MultiplayerModeSelectionFlowCoordinator", "", "HandleCreateServerViewControllerDidFinish", 2,
                      (void *)hook_create_finished, (void **)&orig_create_finished) &&
           hook_named("CreateServerViewController", "", "Setup", 1, (void *)hook_create_setup,
                      (void **)&orig_create_setup);
}
