// The server settings follow MultiplayerCore's NetworkConfigPatcher and its Quest port (MIT License, Copyright (c) 2021
// Goobwabber; Copyright (c) 2022 EnderdracheLP and Goobwabber). The login and the PSN checks are PS4 only.
//
// All hooks are only installed when a community server is configured. Then the game never asks PSN for a login code
// for multiplayer, and the PSN account id and name never leave the console: the server sees the config's id and name.

#include "server.h"

#include <string.h>

#include <orbis/libkernel.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "log.h"
#include "steam_login.h"

// CUSA12878 2.04. Methods whose name is ambiguous, nested or generic, by dump address.
#define RVA_INIT_TOKEN_PROVIDER 0x18CEBC0 // NetworkPlayerModel<object>.InitAuthenticationTokenProvider (shared code)
#define RVA_SONY_TRANSITION_MOVENEXT 0x1C16090 // MultiplayerModeSelectionFlowCoordinator.<SonyHandleTransitionDidFinish>

// Field offsets from the dump.
#define TASK_STATE_FLAGS 0x38
#define TASK_RESULT 0x50
#define TASK_RAN_TO_COMPLETION 0x1000000
#define PLAYER_MODEL_PLATFORM_USER_MODEL 0xA8

#define USERINFO_PLATFORM_STEAM 1
#define USERINFO_PLATFORM_PS4 3
#define ENVIRONMENT_PRODUCTION 2

// What MultiplayerCore sends when a platform gives no token. The server refuses an empty one.
#define DUMMY_TOKEN "77686f5f69735f72656d5f3f"

static BtConfig *g_config;
static const Il2CppType *(*method_get_return_type)(const MethodInfo *);

static bool g_applied; // the community server is in the game's network settings

static void (*orig_np_event)(void *, const MethodInfo *);
static void (*orig_level_finished)(void *, void *, void *, const MethodInfo *);
static void (*orig_add_score)(void *, void *, const MethodInfo *);
static void (*orig_install_bindings)(void *, void *, bool, const MethodInfo *);
static void (*orig_set_model_type)(void *, int32_t, const MethodInfo *);
static void (*orig_ignorance_start)(void *, const MethodInfo *);
static Il2CppObject *(*orig_init_provider)(void *, const MethodInfo *);

static void set_ref(void *obj, size_t offset, void *value)
{
    void **field = (void **)((uint8_t *)obj + offset);
    if (il2cpp.gc_wbarrier_set_field)
        il2cpp.gc_wbarrier_set_field(obj, field, value);
    else
        *field = value;
}

// A finished Task<T> with this result, T a reference type. `method`: a method returning that Task<T>. NULL on failure.
static Il2CppObject *finished_task(const MethodInfo *method, Il2CppObject *result)
{
    Il2CppClass *klass = method ? il2cpp.class_from_type(method_get_return_type(method)) : NULL;
    Il2CppObject *task = klass ? il2cpp.object_new(klass) : NULL;
    if (!task)
        return NULL;
    set_ref(task, TASK_RESULT, result);
    *(int32_t *)((uint8_t *)task + TASK_STATE_FLAGS) = TASK_RAN_TO_COMPLETION;
    return task;
}

Il2CppObject *finished_task_int(const MethodInfo *method, int32_t result)
{
    Il2CppObject *task = finished_task(method, NULL);
    if (task)
        *(int32_t *)((uint8_t *)task + TASK_RESULT) = result;
    return task;
}

bool server_applied(void) { return g_applied; }

static bool apply_settings(uint8_t *network)
{
    if (!network || strcmp(il2cpp.class_get_name(bridge_object_class(network)), "NetworkConfigSO") != 0) {
        LOG("server: no NetworkConfigSO");
        return false;
    }
    *(int32_t *)(network + 0x18) = g_config->max_players;                     // _maxPartySize
    set_ref(network, 0x38, il2cpp.string_new(g_config->status_url));    // _multiplayerStatusUrl
    set_ref(network, 0x40, il2cpp.string_new(g_config->quickplay_url)); // _quickPlaySetupUrl
    set_ref(network, 0x48, il2cpp.string_new(g_config->api_url));       // _graphUrl
    LOG("server: using %s (status %s, up to %d players)", g_config->api_url, g_config->status_url,
        g_config->max_players);
    g_applied = true;
    return true;
}

const char *server_name(void)
{
    return g_applied && g_config->selected >= 0 ? g_config->servers[g_config->selected].name : NULL;
}

const char *server_next_name(void)
{
    const int next = g_applied ? config_next(g_config) : -1;
    return next >= 0 ? g_config->servers[next].name : NULL;
}

bool server_use_next(void *network)
{
    static BtConfig previous;
    char err[160] = "";
    const int next = g_applied ? config_next(g_config) : -1;
    if (next < 0)
        return false;
    previous = *g_config;
    if (!config_select(g_config, next, err, sizeof(err))) {
        LOG("server: %s", err);
        return false;
    }
    if (!apply_settings(network)) {
        *g_config = previous;
        return false;
    }
    if (!config_save(g_config))
        LOG("server: can't save the config: \"%s\" is used until the game closes", g_config->servers[next].name);
    return true;
}

// MainSystemInit.InstallBindings hands the network settings to everything that uses them. (Init, which the Quest port
// hooks, is inlined on PS4.)
static void hook_install_bindings(void *self, void *container, bool running_from_tests, const MethodInfo *mi)
{
    apply_settings(*(uint8_t **)((uint8_t *)self + 0xF0)); // _networkConfig
    orig_install_bindings(self, container, running_from_tests, mi);
}

// Community servers speak the GameLift flow only (0 = GameLift, 1 = Platform).
static void hook_set_model_type(void *self, int32_t type, const MethodInfo *mi)
{
    orig_set_model_type(self, 0, mi);
}

static void hook_ignorance_start(void *self, const MethodInfo *mi)
{
    *((uint8_t *)self + 0x34) = 0; // UseSsl
    *((uint8_t *)self + 0x35) = 0; // ValidateCertificate
    LOG("server: connecting to a lobby");
    orig_ignorance_start(self, mi);
}

// GameLiftPlayerSessionProvider.PollUpdate only pings Amazon's official server regions: a community server has no use
// for them. It runs every frame, so it also keeps the cross-platform login off, which would ask for a real PSN token.
static void finish_steam_login(void);

static void hook_poll_update(void *self, const MethodInfo *mi)
{
    finish_steam_login();
    uint8_t *flag = *(uint8_t **)((uint8_t *)self + 0x20); // _xPlatformAuthFeatureFlag
    if (flag)
        flag[0x10] = 0; // UseXPlatformAuth
}

// CheckPsMultiplayerAvailabilityAsync: PSN sign-in and PS Plus, before the multiplayer menu opens. The original also
// provides the flow's first view and waits for it to show, so this does the same without the checks. (The view is
// required: the game crashes without one. The caller sets the title and doesn't pass `mi`.)
static Il2CppObject *hook_check_ps(void *self, void *cancellation, const MethodInfo *mi)
{
    uint8_t *flow = self;
    flow[0xA4] = 0;                                       // _showBackButton
    memset(flow + 0x80, 0, 4 * sizeof(void *));           // _provided{Left,Right,Bottom,Top}ScreenViewController
    set_ref(self, 0x78, *(Il2CppObject **)(flow + 0xF8)); // _providedMainViewController = _joiningLobbyViewController
    flow[0xA0] = 1;                                       // _viewControllersWereProvided

    if (!g_applied) {
        // The game would log in to the official servers with the config's player: stay out. The view stays, with its
        // Cancel button.
        LOG("server: settings not applied, multiplayer refused");
        Il2CppClass *klass = bridge_find_class(NULL, "", "MultiplayerModeSelectionFlowCoordinator");
        return finished_task(il2cpp.class_get_method_from_name(klass, "CheckPsMultiplayerAvailabilityAsync", 1), NULL);
    }
    LOG("server: PSN and PS Plus checks skipped");
    // DidActivate made _transitionFinishedTaskSource just before; its Task<bool> gives true once the view shows.
    uint8_t *source = *(uint8_t **)(flow + 0x198);
    return *(Il2CppObject **)(source + 0x10);
}

// Sony.NP.Main.CallOnAsyncEvent raises OnAsyncEvent without checking for listeners. While the game rebuilds its main
// system during startup it has none, and a PSN notification arriving then crashed 2 of 6 launches. Runs on the thread
// "Sony Np".
static void hook_np_event(void *event, const MethodInfo *mi)
{
    static Il2CppClass *klass;
    if (!klass)
        klass = bridge_find_class(NULL, "Sony.NP", "Main");
    Il2CppObject *listeners = NULL;
    if (klass && bridge_static_field(klass, "OnAsyncEvent", &listeners) && !listeners) {
        LOG("server: PSN notification with no listener dropped");
        return;
    }
    orig_np_event(event, mi);
}

// Scores from community servers stay off the PSN leaderboards (Siggi, 2026-12-25). Dropped only where they enter the
// game's PSN upload queue: everything before that (ProcessScore, PlatformLeaderboardsModel.UploadScore) runs as usual,
// so other plugins can hook it to submit scores to their own service. Solo scores aren't affected.
static bool g_online_result; // inside the handler of a finished online level (main thread)

static void hook_level_finished(void *self, void *setup_data, void *results, const MethodInfo *mi)
{
    LOG("server: online level finished%s", g_applied ? ", its score stays off PSN" : "");
    g_online_result = g_applied;
    orig_level_finished(self, setup_data, results, mi);
    g_online_result = false;
}

static void hook_add_score(void *self, void *score_data, const MethodInfo *mi)
{
    if (g_online_result) {
        LOG("server: score not queued for PSN");
        return;
    }
    orig_add_score(self, score_data, mi);
}

// SonyHandleTransitionDidFinish checks PSN again once the menu shows, and closes multiplayer without it. The async
// method simply never gets anywhere.
static void hook_sony_transition(void *state_machine, const MethodInfo *mi)
{
}

// The login identity: the config's player instead of the PSN user. Only multiplayer gets it; the rest of the game
// keeps its PSN user.
static Il2CppObject *hook_init_provider(void *self, const MethodInfo *mi)
{
    static const MethodInfo *info_ctor, *provider_ctor;
    static Il2CppClass *info_class, *provider_class;
    if (!provider_ctor) {
        info_class = bridge_find_class(NULL, "", "UserInfo");
        provider_class = bridge_find_class(NULL, "", "PlatformAuthenticationTokenProvider");
        info_ctor = info_class ? il2cpp.class_get_method_from_name(info_class, ".ctor", 3) : NULL;
        provider_ctor = provider_class ? il2cpp.class_get_method_from_name(provider_class, ".ctor", 2) : NULL;
    }
    char err[256] = "";
    Il2CppObject *info = info_ctor ? il2cpp.object_new(info_class) : NULL;
    Il2CppObject *provider = info && provider_ctor ? il2cpp.object_new(provider_class) : NULL;
    Il2CppObject *task = NULL;
    if (provider) {
        const bool steam = g_config->steam_login;
        int32_t platform = steam ? USERINFO_PLATFORM_STEAM : USERINFO_PLATFORM_PS4;
        void *info_args[3] = {&platform, il2cpp.string_new(steam ? g_config->steam_id : g_config->player_id),
                              il2cpp.string_new(g_config->player_name)};
        bridge_invoke(info_ctor, info, info_args, err, sizeof(err));
        if (!err[0]) {
            void *provider_args[2] = {*(void **)((uint8_t *)self + PLAYER_MODEL_PLATFORM_USER_MODEL), info};
            bridge_invoke(provider_ctor, provider, provider_args, err, sizeof(err));
        }
        if (!err[0])
            task = finished_task(mi, provider);
    }
    if (!task) {
        // No fallback to the original: it would log in with the PSN account id. The game shows a connection error.
        LOG("server: can't make the login (%s)", err[0] ? err : "class or method missing");
        return finished_task(mi, NULL);
    }
    LOG("server: logging in as \"%s\"%s", g_config->player_name, g_config->steam_login ? " (Steam)" : "");
    return task;
}

// The Task<PlatformUserAuthTokenData> the game waits on while the PC tool is asked for a Steam ticket.
static uint32_t g_login_task; // GC handle, 0 = none
static Il2CppObject *token_data(Il2CppClass *klass, const char *token)
{
    Il2CppObject *data = klass && token ? il2cpp.object_new(klass) : NULL;
    if (data) {
        set_ref(data, 0x10, il2cpp.string_new(token));      // token
        *((uint8_t *)data + 0x18) = ENVIRONMENT_PRODUCTION; // validPlatformEnvironment
    }
    return data;
}

// Every frame, on the main thread: hands a ticket that has arrived to the waiting login. Without a ticket the login
// gets none, and the game shows its connection error.
static void finish_steam_login(void)
{
    if (!g_login_task || steam_login_state() != STEAM_DONE)
        return;
    Il2CppObject *task = il2cpp.gchandle_get_target(g_login_task);
    Il2CppObject *data = token_data(bridge_find_class(NULL, "", "PlatformUserAuthTokenData"), steam_login_ticket());
    steam_login_clear();
    il2cpp.gchandle_free(g_login_task);
    g_login_task = 0; // before the call: the game goes on inside it and may ask for the next ticket
    char err[256] = "";
    void *args[1] = {data};
    bridge_invoke(il2cpp.class_get_method_from_name(*(Il2CppClass **)task, "TrySetResult", 1), task, args, err,
                  sizeof(err));
    if (err[0])
        LOG("server: Steam login: %s", err);
}

static Il2CppObject *start_steam_login(const MethodInfo *method)
{
    if (g_login_task) // cancelled and tried again: the same ticket will do, nothing has used it yet
        return il2cpp.gchandle_get_target(g_login_task);
    Il2CppClass *klass = il2cpp.class_from_type(method_get_return_type(method));
    const MethodInfo *ctor = klass ? il2cpp.class_get_method_from_name(klass, ".ctor", 0) : NULL;
    Il2CppObject *task = ctor && il2cpp.class_get_method_from_name(klass, "TrySetResult", 1) ? il2cpp.object_new(klass) : NULL;
    char err[256] = "";
    if (task)
        bridge_invoke(ctor, task, NULL, err, sizeof(err)); // the constructor of a task that is completed by hand
    if (!task || err[0] || !steam_login_start(g_config)) {
        LOG("server: can't start the Steam login %s", err);
        return finished_task(method, NULL);
    }
    g_login_task = il2cpp.gchandle_new(task, false);
    return task;
}

// PS4PlatformUserModel.GetUserAuthToken: never ask PSN for a real login code.
static Il2CppObject *hook_auth_token(void *self, const MethodInfo *mi)
{
    static const MethodInfo *method;
    static Il2CppClass *klass;
    if (!method) {
        klass = bridge_find_class(NULL, "", "PlatformUserAuthTokenData");
        method = bridge_find_method(NULL, "", "PS4PlatformUserModel", "GetUserAuthToken", 0);
    }
    if (g_config->steam_login && g_applied) // a ticket only ever goes to the community server
        return start_steam_login(method);
    return finished_task(method, token_data(klass, DUMMY_TOKEN));
}

bool hook_named(const char *klass, const char *ns, const char *method, int argc, void *replacement, void **orig)
{
    uintptr_t addr = bridge_method_addr(NULL, ns, klass, method, argc);
    if (!addr)
        LOG("server: %s.%s not found", klass, method);
    return addr && hook_install(method, addr, replacement, orig);
}

bool server_install(BtConfig *config)
{
    g_config = config;
    void *symbol = NULL;
    if (sceKernelDlsym(il2cpp_module.handle, "il2cpp_method_get_return_type", &symbol) != 0 || !symbol) {
        LOG("server: il2cpp_method_get_return_type missing: staying off");
        return false;
    }
    method_get_return_type = (const Il2CppType *(*)(const MethodInfo *))symbol;

    // Optional: only guards against a crash.
    hook_named("Main", "Sony.NP", "CallOnAsyncEvent", 1, (void *)hook_np_event, (void **)&orig_np_event);

    // The login hooks go first and the server settings last: if one is missing, the game never talks to the
    // community server with a PSN identity.
    return hook_install("InitAuthenticationTokenProvider", il2cpp_module.base + RVA_INIT_TOKEN_PROVIDER,
                        (void *)hook_init_provider, (void **)&orig_init_provider) &&
           hook_named("PS4PlatformUserModel", "", "GetUserAuthToken", 0, (void *)hook_auth_token, NULL) &&
           hook_named("GameLiftPlayerSessionProvider", "BGNet.Core.GameLift", "PollUpdate", 0,
                      (void *)hook_poll_update, NULL) &&
           hook_named("MultiplayerModeSelectionFlowCoordinator", "", "CheckPsMultiplayerAvailabilityAsync", 1,
                      (void *)hook_check_ps, NULL) &&
           hook_install("SonyHandleTransitionDidFinish", il2cpp_module.base + RVA_SONY_TRANSITION_MOVENEXT,
                        (void *)hook_sony_transition, NULL) &&
           hook_named("IgnoranceClient", "IgnoranceCore", "Start", 0, (void *)hook_ignorance_start,
                      (void **)&orig_ignorance_start) &&
           hook_named("UnifiedNetworkPlayerModel", "", "SetActiveNetworkPlayerModelType", 1,
                      (void *)hook_set_model_type, (void **)&orig_set_model_type) &&
           hook_named("GameServerLobbyFlowCoordinator", "", "HandleLobbyGameStateControllerLevelFinished", 2,
                      (void *)hook_level_finished, (void **)&orig_level_finished) &&
           hook_named("LeaderboardScoreUploader", "", "AddScore", 1, (void *)hook_add_score,
                      (void **)&orig_add_score) &&
           hook_named("MainSystemInit", "", "InstallBindings", 2, (void *)hook_install_bindings,
                      (void **)&orig_install_bindings);
}
