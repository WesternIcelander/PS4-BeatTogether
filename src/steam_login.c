#include "steam_login.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <orbis/Net.h>
#include <orbis/libkernel.h>

#include "log.h"
#include "steam_reply.h"

#define TIMEOUT_US (12 * 1000 * 1000) // the tool itself waits up to 8 s for Steam
#define POLL_US 10000

#define SOL_SOCKET_NET 0xffff
#define SO_NBIO_NET 0x1200 // non-blocking
#define NET_EWOULDBLOCK ((int)0x80410123)
#define NET_EINPROGRESS ((int)0x80410124)
#define NET_EALREADY ((int)0x80410125)
#define NET_EISCONN ((int)0x80410138)

typedef struct {
    uint8_t len, family;
    uint16_t port;
    uint32_t addr;
    uint8_t zero[8];
} SockaddrIn;

static const BtConfig *g_config;
static int g_state = STEAM_IDLE; // atomic
static char g_reply[8192];
static char g_ticket[STEAM_TICKET_CAP];

static bool expired(uint64_t end) { return sceKernelGetProcessTime() >= end; }

static int connect_until(int s, const SockaddrIn *addr, uint64_t end)
{
    for (;;) {
        int rc = sceNetConnect(s, (const OrbisNetSockaddr *)addr, sizeof(*addr));
        if (rc >= 0 || rc == NET_EISCONN)
            return 0;
        if ((rc != NET_EINPROGRESS && rc != NET_EALREADY && rc != NET_EWOULDBLOCK) || expired(end))
            return rc;
        sceKernelUsleep(POLL_US);
    }
}

// Sends the request and reads until the tool closes the connection. Returns the reply's length or an error.
static int exchange(int s, const char *request, size_t len, uint64_t end)
{
    for (size_t sent = 0; sent < len;) {
        int rc = sceNetSend(s, request + sent, len - sent, 0);
        if (rc > 0)
            sent += (size_t)rc;
        else if (rc != NET_EWOULDBLOCK || expired(end))
            return rc < 0 ? rc : -1;
        else
            sceKernelUsleep(POLL_US);
    }
    size_t got = 0;
    while (got < sizeof(g_reply)) {
        int rc = sceNetRecv(s, g_reply + got, sizeof(g_reply) - got, 0);
        if (rc == 0)
            return (int)got;
        if (rc > 0)
            got += (size_t)rc;
        else if (rc != NET_EWOULDBLOCK || expired(end))
            return rc;
        else
            sceKernelUsleep(POLL_US);
    }
    return -1; // too long for a ticket
}

static void fetch(void)
{
    const uint64_t end = sceKernelGetProcessTime() + TIMEOUT_US;
    int s = sceNetSocket("bt_steam", ORBIS_NET_AF_INET, ORBIS_NET_SOCK_STREAM, 0);
    if (s < 0) {
        LOG("steam: no socket (0x%x)", s);
        return;
    }
    int one = 1;
    int rc = sceNetSetsockopt(s, SOL_SOCKET_NET, SO_NBIO_NET, &one, sizeof(one));
    if (rc < 0) {
        LOG("steam: can't set up the socket (0x%x)", rc);
    } else {
        SockaddrIn addr;
        memset(&addr, 0, sizeof(addr));
        addr.len = sizeof(addr);
        addr.family = ORBIS_NET_AF_INET;
        addr.port = sceNetHtons(g_config->steam_port);
        memcpy(&addr.addr, g_config->steam_ip, 4);
        char request[384], why[160] = "";
        int len = snprintf(request, sizeof(request),
                           "POST /ticket HTTP/1.1\r\nHost: %u.%u.%u.%u:%u\r\nX-Key: %s\r\nX-Steam-Id: %s\r\n"
                           "Content-Length: 0\r\nConnection: close\r\n\r\n",
                           g_config->steam_ip[0], g_config->steam_ip[1], g_config->steam_ip[2], g_config->steam_ip[3],
                           g_config->steam_port, g_config->steam_key, g_config->steam_id);
        if ((rc = connect_until(s, &addr, end)) < 0)
            LOG("steam: can't reach the tool on the PC (0x%x): is it running?", rc);
        else if ((rc = exchange(s, request, (size_t)len, end)) < 0)
            LOG("steam: no answer from the tool (0x%x)", rc);
        else if (!steam_reply_parse(g_reply, (size_t)rc, g_ticket, why, sizeof(why)))
            LOG("steam: no ticket: %s", why);
        else
            LOG("steam: got a ticket");
        memset(request, 0, sizeof(request));
    }
    sceNetSocketClose(s);
    memset(g_reply, 0, sizeof(g_reply));
}

static void *__attribute__((force_align_arg_pointer)) fetch_thread(void *arg)
{
    fetch();
    __atomic_store_n(&g_state, STEAM_DONE, __ATOMIC_RELEASE);
    scePthreadExit(NULL);
    return NULL;
}

bool steam_login_start(const BtConfig *config)
{
    if (steam_login_state() != STEAM_IDLE)
        return false;
    g_config = config;
    g_ticket[0] = 0;
    __atomic_store_n(&g_state, STEAM_BUSY, __ATOMIC_RELEASE);
    OrbisPthread thread;
    int rc = scePthreadCreate(&thread, NULL, fetch_thread, NULL, "bt_steam");
    if (rc != 0) {
        LOG("steam: no thread (0x%x)", rc);
        __atomic_store_n(&g_state, STEAM_IDLE, __ATOMIC_RELEASE);
        return false;
    }
    scePthreadDetach(thread);
    return true;
}

SteamState steam_login_state(void) { return (SteamState)__atomic_load_n(&g_state, __ATOMIC_ACQUIRE); }

const char *steam_login_ticket(void) { return g_ticket[0] ? g_ticket : NULL; }

void steam_login_clear(void)
{
    memset(g_ticket, 0, sizeof(g_ticket));
    __atomic_store_n(&g_state, STEAM_IDLE, __ATOMIC_RELEASE);
}
