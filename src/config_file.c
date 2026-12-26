// The console side of config.h: reading and writing /data/beatsaber/beattogether.json.

#include <string.h>

#include <orbis/libkernel.h>

#include "config.h"
#include "log.h"

#define CONFIG_PATH "/data/beatsaber/beattogether.json"
#define TEMP_PATH CONFIG_PATH ".tmp"
#define ENOENT_RC ((int)0x80020002)

static char g_text[32768];

bool config_save(const BtConfig *c)
{
    size_t len = config_format(c, g_text, sizeof(g_text));
    int fd = len ? sceKernelOpen(TEMP_PATH, 0x0001 | 0x0200 | 0x0400, 0666) : -1; // write, create, truncate
    if (fd < 0)
        return false;
    bool ok = sceKernelWrite(fd, g_text, len) == len;
    sceKernelClose(fd);
    return ok && sceKernelRename(TEMP_PATH, CONFIG_PATH) == 0;
}

static bool random_bytes(unsigned char *out, size_t len)
{
    int fd = sceKernelOpen("/dev/urandom", 0, 0);
    if (fd < 0)
        return false;
    bool ok = sceKernelRead(fd, out, len) == len;
    sceKernelClose(fd);
    return ok;
}

bool config_load(BtConfig *c)
{
    char err[160] = "";
    size_t len = 0;
    int fd = sceKernelOpen(CONFIG_PATH, 0, 0);
    if (fd >= 0) {
        ssize_t n = sceKernelRead(fd, g_text, sizeof(g_text));
        sceKernelClose(fd);
        if (n < 0 || n == (ssize_t)sizeof(g_text)) {
            LOG("config: can't read %s, or it is too big: staying off", CONFIG_PATH);
            return false;
        }
        len = (size_t)n;
    } else if (fd == ENOENT_RC) {
        strcpy(g_text, "{}");
        len = 2;
    } else {
        LOG("config: can't open %s (0x%x): staying off", CONFIG_PATH, fd);
        return false;
    }

    // A file with a mistake in it is left as it is, so nothing the player wrote gets lost.
    if (!config_parse(c, g_text, len, err, sizeof(err))) {
        LOG("config: %s: %s: staying off", CONFIG_PATH, err);
        return false;
    }
    if (!c->player_id[0]) {
        unsigned char random[16];
        if (!random_bytes(random, sizeof(random))) {
            LOG("config: no random numbers for a player id: staying off");
            return false;
        }
        config_make_id(random, c->player_id);
        if (!config_save(c)) {
            LOG("config: can't save the new player id: staying off");
            return false;
        }
        LOG("config: made a new player id and saved %s", CONFIG_PATH);
    }
    if (!config_select(c, c->selected, err, sizeof(err))) {
        LOG("config: %s: staying off", err);
        return false;
    }
    return true;
}
