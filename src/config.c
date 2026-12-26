#include "config.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "json.h"

#define DEFAULT_NAME "PS4 Player"
#define DEFAULT_MAX_PLAYERS 20 // as BeatTogether on PC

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

static bool get_server(const JsonNode *node, BtServer *s, char *err, size_t errcap)
{
    s->max_players = DEFAULT_MAX_PLAYERS;
    const JsonNode *max = json_get(node, "maxPlayers"), *steam = json_get(node, "steamLogin");
    if (max && max->type == JSON_NUMBER && max->num >= 2 && max->num <= 126)
        s->max_players = (int)max->num;
    s->steam_login = steam && steam->type == JSON_BOOL && steam->num != 0;
    return get_str(node, "name", s->name, sizeof(s->name), err, errcap) &&
           get_str(node, "apiUrl", s->api_url, sizeof(s->api_url), err, errcap) &&
           get_str(node, "statusUrl", s->status_url, sizeof(s->status_url), err, errcap);
}

static bool get_servers(BtConfig *c, const JsonNode *root, char *err, size_t errcap)
{
    const JsonNode *list = json_get(root, "servers");
    if (!list) {
        BtServer *s = &c->servers[0];
        if (!get_server(root, s, err, errcap))
            return false;
        if (s->api_url[0]) {
            strcpy(s->name, "Server");
            s->steam_login = c->steam_url[0] != 0;
            c->server_count = 1;
            c->selected = 0;
        }
        return true;
    }
    if (list->type != JSON_ARRAY) {
        snprintf(err, errcap, "servers is not a list");
        return false;
    }
    char selected[sizeof(c->servers[0].name)] = "";
    if (!get_str(root, "selected", selected, sizeof(selected), err, errcap))
        return false;
    for (const JsonNode *node = list->child; node; node = node->next) {
        if (c->server_count == SERVERS_MAX) {
            snprintf(err, errcap, "more than %d servers", SERVERS_MAX);
            return false;
        }
        BtServer *s = &c->servers[c->server_count];
        if (node->type != JSON_OBJECT || !get_server(node, s, err, errcap) || !s->name[0]) {
            if (!err[0])
                snprintf(err, errcap, "server %d has no name", c->server_count + 1);
            return false;
        }
        if (selected[0] && c->selected < 0 && strcmp(s->name, selected) == 0)
            c->selected = c->server_count;
        c->server_count++;
    }
    if (selected[0] && c->selected < 0) {
        snprintf(err, errcap, "the selected server \"%s\" is not in the list", selected);
        return false;
    }
    return true;
}

bool config_parse(BtConfig *c, const char *text, size_t len, char *err, size_t errcap)
{
    memset(c, 0, sizeof(*c));
    c->selected = -1;
    strcpy(c->player_name, DEFAULT_NAME);
    if (errcap)
        err[0] = 0;

    Json json;
    memset(&json, 0, sizeof(json));
    const JsonNode *root = json_parse(&json, text, len);
    bool ok = root && root->type == JSON_OBJECT;
    if (!ok) {
        snprintf(err, errcap, "%s", json.error ? json.error : "not a JSON object");
    } else {
        ok = get_str(root, "playerName", c->player_name, sizeof(c->player_name), err, errcap) &&
             get_str(root, "playerId", c->player_id, sizeof(c->player_id), err, errcap) &&
             get_str(root, "steamToolUrl", c->steam_url, sizeof(c->steam_url), err, errcap) &&
             get_str(root, "steamToolKey", c->steam_key, sizeof(c->steam_key), err, errcap) &&
             get_str(root, "steamId", c->steam_id, sizeof(c->steam_id), err, errcap) &&
             get_servers(c, root, err, errcap);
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

bool config_https_host(const BtConfig *c, const char *host)
{
    const char *const urls[] = {c->api_url, c->status_url, c->quickplay_url};
    const size_t len = strcspn(host, ":");
    for (size_t i = 0; len && i < sizeof(urls) / sizeof(urls[0]); i++)
        if (strncmp(urls[i], "https://", 8) == 0 && strcspn(urls[i] + 8, ":/?#") == len &&
            strncasecmp(urls[i] + 8, host, len) == 0)
            return true;
    return false;
}

static void trim_slash(char *s)
{
    for (size_t n = strlen(s); n && s[n - 1] == '/'; n--)
        s[n - 1] = 0;
}

static bool only(const char *s, const char *allowed, size_t len)
{
    return strlen(s) == len && strspn(s, allowed) == len;
}

// "http://a.b.c.d:port": an address, no name, so a login never waits for a name lookup.
static bool parse_tool_url(BtConfig *c)
{
    unsigned a, b, d, e, port;
    int end = 0;
    if (sscanf(c->steam_url, "http://%3u.%3u.%3u.%3u:%5u%n", &a, &b, &d, &e, &port, &end) != 5 || c->steam_url[end] ||
        a > 255 || b > 255 || d > 255 || e > 255 || port == 0 || port > 65535)
        return false;
    c->steam_ip[0] = (uint8_t)a;
    c->steam_ip[1] = (uint8_t)b;
    c->steam_ip[2] = (uint8_t)d;
    c->steam_ip[3] = (uint8_t)e;
    c->steam_port = (uint16_t)port;
    return true;
}

static bool use_server(BtConfig *c, const BtServer *s, char *err, size_t errcap)
{
    strcpy(c->api_url, s->api_url);
    strcpy(c->status_url, s->status_url);
    c->max_players = s->max_players;
    c->steam_login = s->steam_login;
    trim_slash(c->api_url);
    trim_slash(c->status_url);
    if (!is_url(c->api_url)) {
        snprintf(err, errcap, "%s: apiUrl is not an http(s):// URL", s->name);
        return false;
    }
    if (!c->status_url[0]) {
        size_t n = strlen(c->api_url);
        if (n + sizeof("/status") > sizeof(c->status_url)) {
            snprintf(err, errcap, "%s: apiUrl is too long", s->name);
            return false;
        }
        memcpy(c->status_url, c->api_url, n);
        strcpy(c->status_url + n, "/status");
    } else if (!is_url(c->status_url)) {
        snprintf(err, errcap, "%s: statusUrl is not an http(s):// URL", s->name);
        return false;
    }
    snprintf(c->quickplay_url, sizeof(c->quickplay_url), "%s/mp_override.json", c->status_url);
    if (c->steam_login) {
        trim_slash(c->steam_url);
        const char *bad = !parse_tool_url(c) ? "steamToolUrl is not http://<address>:<port>"
                          : !only(c->steam_key, "0123456789abcdef", 32) ? "steamToolKey is not the tool's key"
                          : !only(c->steam_id, "0123456789", 17) ? "steamId is not a SteamID64"
                                                                  : NULL;
        if (bad) {
            snprintf(err, errcap, "%s needs the Steam login: %s", s->name, bad);
            return false;
        }
    }
    return true;
}

bool config_select(BtConfig *c, int index, char *err, size_t errcap)
{
    static BtConfig next; // one thread at a time: at start, later the main thread
    next = *c;
    next.selected = index >= 0 && index < c->server_count ? index : -1;
    if (next.selected < 0) {
        next.api_url[0] = next.status_url[0] = next.quickplay_url[0] = 0;
        next.steam_login = false;
    } else if (!use_server(&next, &c->servers[index], err, errcap)) {
        return false;
    }
    *c = next;
    return true;
}

int config_next(const BtConfig *c)
{
    static BtConfig trial;
    char err[160];
    for (int i = 1; i <= c->server_count; i++) {
        const int index = (c->selected + i) % c->server_count;
        if (index == c->selected)
            break;
        trial = *c;
        if (config_select(&trial, index, err, sizeof(err)))
            return index;
    }
    return -1;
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
    static char a[256 * 6 + 8], b[256 * 6 + 8], d[64 * 6 + 8];
    size_t n = 0;
#define ADD(...)                                                   \
    do {                                                           \
        const int added = snprintf(out + n, cap - n, __VA_ARGS__); \
        if (added < 0 || (size_t)added >= cap - n)                 \
            return 0;                                              \
        n += (size_t)added;                                        \
    } while (0)
    put_escaped(d, sizeof(d), c->selected >= 0 ? c->servers[c->selected].name : "");
    ADD("{\n  \"selected\": \"%s\",\n  \"servers\": [", d);
    for (int i = 0; i < c->server_count; i++) {
        const BtServer *s = &c->servers[i];
        put_escaped(d, sizeof(d), s->name);
        put_escaped(a, sizeof(a), s->api_url);
        put_escaped(b, sizeof(b), s->status_url);
        ADD("%s\n    {\n      \"name\": \"%s\",\n      \"apiUrl\": \"%s\",\n      \"statusUrl\": \"%s\",\n"
            "      \"maxPlayers\": %d,\n      \"steamLogin\": %s\n    }",
            i ? "," : "", d, a, b, s->max_players, s->steam_login ? "true" : "false");
    }
    put_escaped(a, sizeof(a), c->player_name);
    put_escaped(b, sizeof(b), c->player_id);
    ADD("%s],\n  \"playerName\": \"%s\",\n  \"playerId\": \"%s\",\n", c->server_count ? "\n  " : "", a, b);
    put_escaped(a, sizeof(a), c->steam_url);
    put_escaped(b, sizeof(b), c->steam_key);
    put_escaped(d, sizeof(d), c->steam_id);
    ADD("  \"steamToolUrl\": \"%s\",\n  \"steamToolKey\": \"%s\",\n  \"steamId\": \"%s\"\n}\n", a, b, d);
#undef ADD
    return n;
}

void config_make_id(const unsigned char random[16], char out[64])
{
    strcpy(out, "bt-");
    for (int i = 0; i < 16; i++)
        snprintf(out + 3 + i * 2, 3, "%02x", random[i]);
}
