#include "download.h"

#include <stdio.h>
#include <string.h>

#include "beatsaverdownloader.h"
#include "bridge/il2cpp_bridge.h"
#include "log.h"
#include "server.h"
#include "song_info.h"
#include "songs.h"

#define ZIP_URL "https://r2cdn.beatsaver.com/%s.zip" // any version of a BeatSaver map, by its hash in lower case
#define POLL_US 250000
#define LIBRARY_WAIT_US 20000000 // CustomMaps' reload after an install

// The picked song being fetched (main thread). Only the latest pick is followed; an earlier download still finishes.
static struct {
    int id; // request id, 0: none
    bool installed;
    uint32_t rpc; // GC handle
    uint64_t next_poll, installed_at;
    char level_id[128], characteristic[64];
    int difficulty;
} g_job;
static uintptr_t g_set_entitled;

static void (*orig_update)(void *, const MethodInfo *);

static void finish(const char *note)
{
    LOG("download: %s: %s", g_job.level_id, note[0] ? note : "ready");
    song_info_note(g_job.level_id, note);
    if (g_job.rpc)
        il2cpp.gchandle_free(g_job.rpc);
    memset(&g_job, 0, sizeof(g_job));
}

void download_start(void *rpc, const char *level_id, const char *characteristic, int difficulty)
{
    if (!g_set_entitled)
        return;
    const char *hash = songs_hash(level_id);
    if (!hash || (g_job.id && strcmp(g_job.level_id, level_id) == 0 && g_job.difficulty == difficulty &&
                  strcmp(g_job.characteristic, characteristic) == 0))
        return;
    if (g_job.rpc)
        il2cpp.gchandle_free(g_job.rpc);
    memset(&g_job, 0, sizeof(g_job));
    snprintf(g_job.level_id, sizeof(g_job.level_id), "%s", level_id);
    snprintf(g_job.characteristic, sizeof(g_job.characteristic), "%s", characteristic);
    g_job.difficulty = difficulty;

    if (song_info_needs_unsupported(level_id, characteristic, difficulty)) {
        finish("needs a mod that PS4 doesn't have");
        return;
    }
    beatsaverdownloader_request_url_fn request =
        (beatsaverdownloader_request_url_fn)beatsaverdownloader_find("beatsaverdownloader_request_url");
    if (!request) {
        finish("not on this PS4");
        return;
    }
    char url[128], lower[41];
    for (int i = 0; i < 41; i++)
        lower[i] = hash[i] >= 'A' && hash[i] <= 'F' ? (char)(hash[i] + 32) : hash[i];
    snprintf(url, sizeof(url), ZIP_URL, lower);
    const int id = request(url, lower);
    if (id <= 0) {
        LOG("download: refused (%d)", id);
        finish("download not possible");
        return;
    }
    g_job.id = id;
    g_job.rpc = il2cpp.gchandle_new(rpc, false);
    LOG("download: %s: request %d", level_id, id);
    song_info_note(level_id, "downloading");
}

static void poll(uint64_t now)
{
    if (!g_job.installed) {
        beatsaverdownloader_request_status_fn get =
            (beatsaverdownloader_request_status_fn)beatsaverdownloader_find("beatsaverdownloader_request_status");
        BeatSaverDownloaderStatus status = {.size = sizeof(status)};
        if (!get || get(g_job.id, &status) != 0) {
            finish("download lost");
            return;
        }
        if (status.state == BEATSAVERDOWNLOADER_FAILED || status.state == BEATSAVERDOWNLOADER_CANCELLED) {
            LOG("download: %s", status.error);
            finish("download failed");
        } else if (status.state == BEATSAVERDOWNLOADER_INSTALLED ||
                   status.state == BEATSAVERDOWNLOADER_ALREADY_INSTALLED) {
            g_job.installed = true;
            g_job.installed_at = now;
        } else if (status.state == BEATSAVERDOWNLOADER_DOWNLOADING && status.total > 0) {
            char note[48];
            snprintf(note, sizeof(note), "downloading, %d%%", (int)(status.done * 100 / status.total));
            song_info_note(g_job.level_id, note);
        }
        return;
    }
    if (!songs_in_library(g_job.level_id) || !song_info_refresh(g_job.level_id)) {
        if (now - g_job.installed_at > LIBRARY_WAIT_US)
            finish("installed, but didn't load");
        return;
    }
    const bool ok = songs_can_play(g_job.level_id, g_job.characteristic, g_job.difficulty);
    void *rpc = il2cpp.gchandle_get_target(g_job.rpc);
    if (ok && rpc && song_info_connected())
        ((void (*)(void *, Il2CppString *, int32_t, const MethodInfo *))g_set_entitled)(
            rpc, il2cpp.string_new(g_job.level_id), ENTITLEMENT_OK, NULL);
    finish(ok ? "" : "can't be played on PS4");
}

// MultiplayerSessionManager.Update: once per frame.
static void hook_update(void *self, const MethodInfo *mi)
{
    orig_update(self, mi);
    if (!g_job.id)
        return;
    const uint64_t now = sceKernelGetProcessTime();
    if (now >= g_job.next_poll) {
        g_job.next_poll = now + POLL_US;
        poll(now);
    }
}

bool download_install(void)
{
    const uintptr_t set_entitled = bridge_method_addr(NULL, "", "MenuRpcManager", "SetIsEntitledToLevel", 2);
    if (!set_entitled ||
        !hook_named("MultiplayerSessionManager", "", "Update", 0, (void *)hook_update, (void **)&orig_update))
        return false;
    g_set_entitled = set_entitled;
    return true;
}
