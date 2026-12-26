// The server button (server_menu.h). The Online menu has a "Game Browser" button that the game doesn't show; with more
// than one usable server in the config it becomes "Server: <name>". The PC mod has a list on a screen of its own.
//
// After a change the menu opens anew, as in the PC mod, so the game asks the new server for its status. If that fails,
// the game's error dialog offers the next server: the menu itself doesn't open then.

#include "server_menu.h"

#include <stdint.h>
#include <stdio.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "log.h"
#include "server.h"

#define AT(obj, off, type) (*(type *)((uint8_t *)(obj) + (off)))

// Dump addresses (2.04), where a name isn't enough.
#define RVA_UNAVAILABLE_CLOSED 0x1C13980 // MultiplayerModeSelectionFlowCoordinator.<PresentMasterServerUnavailableErrorDialog>b__60_0
#define RVA_GO_SET_ACTIVE      0x2E63C60
#define RVA_GO_GET_COMPONENT_CHILD 0x2E62F20 // GetComponentInChildren(Type)
#define RVA_COMP_GET_GAMEOBJECT    0x2E5D4E0
#define RVA_OBJECT_DESTROY_IMMEDIATE 0x2E6AF30

// Fields.
#define VIEW_GAME_BROWSER_BUTTON 0x80  // MultiplayerModeSelectionViewController
#define FLOW_JOINING_VIEW        0xF8  // MultiplayerModeSelectionFlowCoordinator
#define FLOW_PLAYER_MODEL        0x100
#define FLOW_STATUS_MODEL        0x130
#define FLOW_QUICKPLAY_MODEL     0x138
#define PLAYER_MODEL_GAMELIFT    0x10 // UnifiedNetworkPlayerModel._gameLiftNetworkPlayerModel
#define GAMELIFT_LOGIN_TASK      0xB0 // NetworkPlayerModel<T>._authenticationTokenProviderTask
#define STATUS_NETWORK_CONFIG    0x10
#define MODEL_REQUEST            0x20 // MultiplayerStatusModel and QuickPlaySetupModel: the last request, NULL = none
#define DELEGATE_METHOD_PTR      0x10

#define MENU_BUTTON_GAME_BROWSER 3
#define DIALOG_SECOND_BUTTON     1
#define ANIMATION_IN             1
#define DIRECTION_VERTICAL       1

static void (*orig_view_activate)(void *, bool, bool, bool, const MethodInfo *);
static void (*orig_menu_button)(void *, void *, int32_t, const MethodInfo *);
static void (*orig_dialog_init)(void *, void *, void *, void *, void *, void *, void *, const MethodInfo *);
static void (*orig_unavailable_closed)(void *, int32_t, const MethodInfo *);

static const char kFlow[] = "MultiplayerModeSelectionFlowCoordinator";

static Il2CppObject *call(const char *what, const MethodInfo *method, void *obj, void **args, bool *ok)
{
    char err[256] = "";
    Il2CppObject *result = method ? bridge_invoke(method, obj, args, err, sizeof(err)) : NULL;
    if (!method || err[0]) {
        LOG("server menu: %s: %s", what, method ? err : "method not found");
        *ok = false;
    }
    return result;
}

static Il2CppObject *type_of(const char *ns, const char *klass)
{
    Il2CppClass *k = bridge_find_class(NULL, ns, klass);
    return k ? bridge_type_object(k) : NULL;
}

static void show_button(void *button)
{
    const char *name = server_name();
    if (!button || !name || !server_next_name())
        return;
    const MethodInfo *get_go = bridge_find_method_rva(NULL, "UnityEngine", "Component", RVA_COMP_GET_GAMEOBJECT);
    const MethodInfo *set_active = bridge_find_method_rva(NULL, "UnityEngine", "GameObject", RVA_GO_SET_ACTIVE);
    const MethodInfo *in_child = bridge_find_method_rva(NULL, "UnityEngine", "GameObject", RVA_GO_GET_COMPONENT_CHILD);
    const MethodInfo *destroy = bridge_find_method_rva(NULL, "UnityEngine", "Object", RVA_OBJECT_DESTROY_IMMEDIATE);
    const MethodInfo *set_text = bridge_find_method(NULL, "TMPro", "TMP_Text", "set_text", 1);
    Il2CppObject *text_type = type_of("TMPro", "TMP_Text");
    Il2CppObject *localized_type = type_of("BGLib.Polyglot", "LocalizedTextMeshProUGUI");
    if (!get_go || !set_active || !in_child || !destroy || !set_text || !text_type || !localized_type) {
        LOG("server menu: game methods missing, no server button");
        return;
    }
    bool ok = true;
    void *go = call("get_gameObject", get_go, button, NULL, &ok);
    if (!go)
        return;
    // Shown first: GetComponentInChildren skips hidden objects.
    uint8_t yes = 1;
    call("SetActive", set_active, go, (void *[]){&yes}, &ok);
    void *localized = ok ? call("GetComponentInChildren", in_child, go, (void *[]){localized_type}, &ok) : NULL;
    if (localized) // it would put the game's own label back
        call("DestroyImmediate", destroy, NULL, (void *[]){localized}, &ok);
    void *text = ok ? call("GetComponentInChildren", in_child, go, (void *[]){text_type}, &ok) : NULL;
    if (text) {
        char label[80];
        snprintf(label, sizeof(label), "Server: %s", name);
        call("set_text", set_text, text, (void *[]){il2cpp.string_new(label)}, &ok);
    }
    LOG("server menu: button %s", ok && text ? "shown" : "incomplete");
}

static void hook_view_activate(void *self, bool first, bool added, bool enabling, const MethodInfo *mi)
{
    orig_view_activate(self, first, added, enabling, mi);
    show_button(AT(self, VIEW_GAME_BROWSER_BUTTON, void *));
}

// Goes to the next server and opens the menu anew. `flow`: the Online menu's flow coordinator, showing the menu or the
// error dialog.
static void use_next_server(void *flow)
{
    const MethodInfo *in_transition = bridge_find_method(NULL, "HMUI", "FlowCoordinator", "get_isInTransition", 0);
    const MethodInfo *deactivate = bridge_find_method(NULL, "", kFlow, "DidDeactivate", 2);
    const MethodInfo *activate = bridge_find_method(NULL, "", kFlow, "DidActivate", 3);
    const MethodInfo *replace = bridge_find_method(NULL, "HMUI", "FlowCoordinator", "ReplaceTopViewController", 4);
    if (!deactivate || !activate || !replace) {
        LOG("server menu: flow methods missing");
        return;
    }
    bool ok = true;
    Il2CppObject *busy = call("get_isInTransition", in_transition, flow, NULL, &ok);
    if (!busy || *(uint8_t *)il2cpp.object_unbox(busy))
        return;

    uint8_t *status = AT(flow, FLOW_STATUS_MODEL, uint8_t *);
    uint8_t *quickplay = AT(flow, FLOW_QUICKPLAY_MODEL, uint8_t *);
    uint8_t *players = AT(flow, FLOW_PLAYER_MODEL, uint8_t *);
    uint8_t *gamelift = players ? AT(players, PLAYER_MODEL_GAMELIFT, uint8_t *) : NULL;
    if (!status || !quickplay || !gamelift || !server_use_next(AT(status, STATUS_NETWORK_CONFIG, void *)))
        return;
    // The answers of the old server, and the login: a Steam account on one server, the PS4 player on another.
    AT(status, MODEL_REQUEST, void *) = NULL;
    AT(quickplay, MODEL_REQUEST, void *) = NULL;
    AT(gamelift, GAMELIFT_LOGIN_TASK, void *) = NULL;

    uint8_t yes = 1, no = 0;
    int32_t animation = ANIMATION_IN, direction = DIRECTION_VERTICAL;
    call("DidDeactivate", deactivate, flow, (void *[]){&yes, &no}, &ok);
    if (ok)
        call("DidActivate", activate, flow, (void *[]){&no, &yes, &no}, &ok);
    if (ok)
        call("ReplaceTopViewController", replace, flow,
             (void *[]){AT(flow, FLOW_JOINING_VIEW, void *), NULL, &animation, &direction}, &ok);
}

static void hook_menu_button(void *self, void *view, int32_t button, const MethodInfo *mi)
{
    if (button == MENU_BUTTON_GAME_BROWSER && server_next_name())
        use_next_server(self);
    else
        orig_menu_button(self, view, button, mi);
}

// The dialog about an unavailable server is told apart by what it calls when it closes.
static void hook_dialog_init(void *self, void *title, void *message, void *first, void *second, void *third, void *action,
                             const MethodInfo *mi)
{
    if (action && !second && AT(action, DELEGATE_METHOD_PTR, uintptr_t) == il2cpp_module.base + RVA_UNAVAILABLE_CLOSED) {
        const char *next = server_next_name();
        if (next) {
            char label[80];
            snprintf(label, sizeof(label), "Use %s", next);
            second = il2cpp.string_new(label);
        }
    }
    orig_dialog_init(self, title, message, first, second, third, action, mi);
}

static void hook_unavailable_closed(void *self, int32_t button, const MethodInfo *mi)
{
    if (button == DIALOG_SECOND_BUTTON)
        use_next_server(self);
    else
        orig_unavailable_closed(self, button, mi);
}

bool server_menu_install(void)
{
    // The handlers go before what shows their buttons.
    return hook_named(kFlow, "", "HandleMultiplayerLobbyControllerDidFinish", 2, (void *)hook_menu_button,
                      (void **)&orig_menu_button) &&
           hook_named("MultiplayerModeSelectionViewController", "", "DidActivate", 3, (void *)hook_view_activate,
                      (void **)&orig_view_activate) &&
           hook_install("PresentMasterServerUnavailableErrorDialog closed", il2cpp_module.base + RVA_UNAVAILABLE_CLOSED,
                        (void *)hook_unavailable_closed, (void **)&orig_unavailable_closed) &&
           hook_named("SimpleDialogPromptViewController", "", "Init", 6, (void *)hook_dialog_init,
                      (void **)&orig_dialog_init);
}
