#include "steam_reply.h"

#include <stdio.h>
#include <string.h>

static bool is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'); }

bool steam_reply_parse(const char *reply, size_t len, char ticket[STEAM_TICKET_CAP], char *why, size_t whycap)
{
    ticket[0] = 0;
    const char *body = NULL;
    for (size_t i = 0; i + 4 <= len; i++)
        if (memcmp(reply + i, "\r\n\r\n", 4) == 0) {
            body = reply + i + 4;
            break;
        }
    if (!body || len < 12 || memcmp(reply, "HTTP/1.1 ", 9) != 0) {
        snprintf(why, whycap, "not an answer from the tool");
        return false;
    }
    size_t n = len - (size_t)(body - reply);
    if (memcmp(reply + 9, "200", 3) != 0) {
        size_t w = 0;
        for (size_t i = 0; i < n && w + 1 < whycap; i++)
            why[w++] = body[i] >= ' ' && body[i] <= '~' ? body[i] : '?';
        why[w] = 0;
        return false;
    }
    bool ok = n > 0 && n % 2 == 0 && n < STEAM_TICKET_CAP;
    for (size_t i = 0; ok && i < n; i++)
        ok = is_hex(body[i]);
    if (!ok) {
        snprintf(why, whycap, "the ticket is damaged");
        return false;
    }
    memcpy(ticket, body, n);
    ticket[n] = 0;
    return true;
}
