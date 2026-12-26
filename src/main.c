// BeatTogether: online multiplayer through community servers (GoldHEN plugin). Loads the config (config.h) and,
// if it names a server, points the game's multiplayer at it (server.h). Never depends on FPFCMode.

#include <stdint.h>
#include <string.h>

#include <GoldHEN.h>
#include <orbis/libkernel.h>

#include "bridge/il2cpp_bridge.h"
#include "config.h"
#include "custommaps.h"
#include "download.h"
#include "https.h"
#include "log.h"
#include "players.h"
#include "server.h"
#include "server_menu.h"
#include "song_info.h"
#include "songs.h"

#define attr_public __attribute__((visibility("default")))
// GoldHEN calls the plugin entry points with a misaligned stack; realign so -O2 SSE stores do not fault.
#define attr_entry __attribute__((force_align_arg_pointer))
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))

attr_public const char *g_pluginName = "beattogether";
attr_public const char *g_pluginDesc = "Community multiplayer servers for Beat Saber (CUSA12878)";
attr_public const char *g_pluginAuth = "Siggi";
attr_public uint32_t g_pluginVersion = BT_VERSION;

#define GAME_TITLE_ID "CUSA12878"

static BtConfig g_config;
static bool g_enabled;

// Runs on the game's main thread right after il2cpp_init returns, before any managed code.
static void on_runtime_ready(void)
{
    if (!g_enabled)
        return;
    if (!server_install(&g_config)) {
        LOG("server: not all hooks installed, see above");
        return;
    }
    if (!https_install(&g_config))
        LOG("https: not hooked: https:// servers may be refused on old firmware");
    if (!server_menu_install())
        LOG("server menu: not all hooks installed: the server can only be changed in the config file");
    if (!players_install(&g_config))
        LOG("players: not all hooks installed: levels with more than five players may crash");
    if (!songs_install())
        LOG("songs: not all hooks installed: no custom songs in lobbies");
    else if (!song_info_install())
        LOG("song info: not all hooks installed: missing songs may have no name in lobbies");
    else if (!download_install())
        LOG("download: not all hooks installed: missing songs aren't downloaded");
}

static void *attr_entry main_thread(void *arg)
{
    g_enabled = config_load(&g_config) && g_config.api_url[0];
    if (!g_enabled)
        LOG("no community server set: the game's multiplayer is left alone");
    if (!bridge_start(120 * 1000, on_runtime_ready))
        LOG("IL2CPP bridge unavailable: staying idle");
    else if (!bridge_wait_ready(120 * 1000))
        LOG("IL2CPP not ready: staying idle");
    else
        LOG("ready");

    custommaps_api_version_fn cm = (custommaps_api_version_fn)custommaps_find("custommaps_api_version");
    if (cm)
        LOG("CustomMaps: API version %d", cm());
    else
        LOG("CustomMaps: not loaded");
    LOG("main thread done");
    scePthreadExit(NULL);
    return NULL;
}

int32_t attr_public attr_entry plugin_load(int32_t argc, const char *argv[])
{
    struct proc_info info;
    memset(&info, 0, sizeof(info));
    int have_info = sys_sdk_proc_info(&info) == 0;
    // Only touch the log file inside the game, so other titles never truncate it.
    if (!have_info || strcmp(info.titleid, GAME_TITLE_ID) == 0)
        log_open();
    if (have_info) {
        LOG("loaded v%x (%s) into %s %s pid=%d", BT_VERSION, BT_GIT_REV, info.titleid, info.version, info.pid);
        if (strcmp(info.titleid, GAME_TITLE_ID) != 0) {
            LOG("not %s, staying idle", GAME_TITLE_ID);
            return 0;
        }
    } else {
        LOG("loaded v%x (%s), sys_sdk_proc_info failed", BT_VERSION, BT_GIT_REV);
    }

    OrbisPthread thread;
    int rc = scePthreadCreate(&thread, NULL, main_thread, NULL, "bt_main");
    if (rc != 0)
        LOG("scePthreadCreate failed: 0x%x", rc);
    return 0;
}

int32_t attr_public attr_entry plugin_unload(int32_t argc, const char *argv[])
{
    LOG("unloaded");
    return 0;
}

int32_t attr_module_hidden module_start(int64_t argc, const void *args) { return 0; }
int32_t attr_module_hidden module_stop(int64_t argc, const void *args) { return 0; }
