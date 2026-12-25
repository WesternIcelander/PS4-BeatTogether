#include "config.h"

#include <stdio.h>
#include <string.h>

#include "json.h"

#define DEFAULT_NAME "PS4 Player"
#define DEFAULT_MAX_PLAYERS 5

// Copies a string member; false if it doesn't fit (a cut URL or id would be a different one).
static bool get_str(const JsonNode *root, const char *key, char *out, size_t cap, char *err, size_t errcap)
{
    const char *s = json_get_str(root, key);
    if (!s)
        return true;
    if (strlen(s) >= cap) {
        snprintf(err, errcap, "%s is too long", key);
        return false;
    }
    strcpy(out, s);
    return true;
}

bool config_parse(BtConfig *c, const char *text, size_t len, char *err, size_t errcap)
{
    memset(c, 0, sizeof(*c));
    c->max_players = DEFAULT_MAX_PLAYERS;
    strcpy(c->player_name, DEFAULT_NAME);

    Json json;
    memset(&json, 0, sizeof(json));
    const JsonNode *root = json_parse(&json, text, len);
    bool ok = root && root->type == JSON_OBJECT;
    if (!ok) {
        snprintf(err, errcap, "%s", json.error ? json.error : "not a JSON object");
    } else {
        ok = get_str(root, "apiUrl", c->api_url, sizeof(c->api_url), err, errcap) &&
             get_str(root, "statusUrl", c->status_url, sizeof(c->status_url), err, errcap) &&
             get_str(root, "playerName", c->player_name, sizeof(c->player_name), err, errcap) &&
             get_str(root, "playerId", c->player_id, sizeof(c->player_id), err, errcap);
        const JsonNode *max = json_get(root, "maxPlayers");
        if (max && max->type == JSON_NUMBER && max->num >= 2 && max->num <= 126)
            c->max_players = (int)max->num;
        if (!c->player_name[0]) // the server refuses players without a name
            strcpy(c->player_name, DEFAULT_NAME);
    }
    json_free(&json);
    return ok;
}

static bool is_url(const char *s)
{
    const char *host = strncmp(s, "http://", 7) == 0 ? s + 7 : strncmp(s, "https://", 8) == 0 ? s + 8 : NULL;
    return host && *host && *host != '/' && !strpbrk(s, " \t\r\n");
}

static void trim_slash(char *s)
{
    for (size_t n = strlen(s); n && s[n - 1] == '/'; n--)
        s[n - 1] = 0;
}

bool config_finish(BtConfig *c, char *err, size_t errcap)
{
    if (!c->api_url[0])
        return true;
    trim_slash(c->api_url);
    trim_slash(c->status_url);
    if (!is_url(c->api_url)) {
        snprintf(err, errcap, "apiUrl is not an http(s):// URL");
        return false;
    }
    if (!c->status_url[0]) {
        size_t n = strlen(c->api_url);
        if (n + sizeof("/status") > sizeof(c->status_url)) {
            snprintf(err, errcap, "apiUrl is too long");
            return false;
        }
        memcpy(c->status_url, c->api_url, n);
        strcpy(c->status_url + n, "/status");
    } else if (!is_url(c->status_url)) {
        snprintf(err, errcap, "statusUrl is not an http(s):// URL");
        return false;
    }
    snprintf(c->quickplay_url, sizeof(c->quickplay_url), "%s/mp_override.json", c->status_url);
    return true;
}

static void put_escaped(char *out, size_t cap, const char *s)
{
    size_t n = 0;
    for (; *s && n + 7 < cap; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') {
            out[n++] = '\\';
            out[n++] = (char)ch;
        } else if (ch < 0x20) {
            n += (size_t)snprintf(out + n, cap - n, "\\u%04x", ch);
        } else {
            out[n++] = (char)ch;
        }
    }
    out[n] = 0;
}

size_t config_format(const BtConfig *c, char *out, size_t cap)
{
    // Every character can take 6 bytes (\u00XX).
    static char api[256 * 6 + 8], status[256 * 6 + 8], name[64 * 6 + 8], id[64 * 6 + 8];
    put_escaped(api, sizeof(api), c->api_url);
    put_escaped(status, sizeof(status), c->status_url);
    put_escaped(name, sizeof(name), c->player_name);
    put_escaped(id, sizeof(id), c->player_id);
    int n = snprintf(out, cap,
                     "{\n  \"apiUrl\": \"%s\",\n  \"statusUrl\": \"%s\",\n  \"maxPlayers\": %d,\n"
                     "  \"playerName\": \"%s\",\n  \"playerId\": \"%s\"\n}\n",
                     api, status, c->max_players, name, id);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

void config_make_id(const unsigned char random[16], char out[64])
{
    strcpy(out, "bt-");
    for (int i = 0; i < 16; i++)
        snprintf(out + 3 + i * 2, 3, "%02x", random[i]);
}
