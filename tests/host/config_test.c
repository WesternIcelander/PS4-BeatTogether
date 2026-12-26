// Host test for src/config.c. Run with tests/host/run.sh.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "steam_reply.h"

int main(void)
{
    BtConfig c, d;
    static char text[32768];
    char err[160] = "";
#define PARSE(s) config_parse(&c, s, strlen(s), err, sizeof(err))
    assert(PARSE("{}") && !c.server_count && c.selected == -1 && !strcmp(c.player_name, "PS4 Player") && !c.player_id[0]);
    assert(config_select(&c, c.selected, err, sizeof(err)));
    assert(!PARSE("{ broken") && err[0]);
    assert(!PARSE("[]"));

    assert(PARSE("{\"apiUrl\":\"http://10.0.0.2:8989/\",\"maxPlayers\":500,\"playerName\":\"\"}"));
    assert(config_select(&c, c.selected, err, sizeof(err)));
    assert(!strcmp(c.api_url, "http://10.0.0.2:8989") && !strcmp(c.status_url, "http://10.0.0.2:8989/status"));
    assert(!strcmp(c.quickplay_url, "http://10.0.0.2:8989/status/mp_override.json"));
    assert(c.max_players == 20 && !strcmp(c.player_name, "PS4 Player"));

    assert(PARSE("{\"apiUrl\":\"10.0.0.2:8989\"}") && !config_select(&c, c.selected, err, sizeof(err)));
    assert(PARSE("{\"apiUrl\":\"http:///x\"}") && !config_select(&c, c.selected, err, sizeof(err)));
    assert(PARSE("{\"apiUrl\":\"http://a\",\"statusUrl\":\"b\"}") && !config_select(&c, c.selected, err, sizeof(err)));

    // A value that doesn't fit is an error, not a cut-off value.
    char big[400];
    memset(big, 'a', sizeof(big));
    big[299] = 0;
    snprintf(text, sizeof(text), "{\"playerId\":\"%s\"}", big);
    assert(!config_parse(&c, text, strlen(text), err, sizeof(err)));

    // Written and read back: the same config, also with quotes, backslashes, control characters and UTF-8.
    memset(&c, 0, sizeof(c));
    strcpy(c.servers[0].name, "A");
    strcpy(c.servers[0].api_url, "https://example.org/bt");
    c.servers[0].max_players = 5;
    strcpy(c.servers[1].name, "B \"q\"");
    strcpy(c.servers[1].api_url, "http://b");
    strcpy(c.servers[1].status_url, "http://b/s");
    c.servers[1].max_players = 12;
    c.servers[1].steam_login = true;
    c.server_count = 2;
    c.selected = 1;
    strcpy(c.player_name, "S\"i\\g\x01gi \xC3\xA9");
    unsigned char random[16] = {0, 1, 0xAB, 0xFF};
    config_make_id(random, c.player_id);
    assert(!strcmp(c.player_id, "bt-0001abff000000000000000000000000"));
    size_t n = config_format(&c, text, sizeof(text));
    assert(n && config_parse(&d, text, n, err, sizeof(err)));
    assert(!memcmp(&c, &d, sizeof(c)));
    for (size_t cap = 1; cap <= n; cap++)
        assert(config_format(&c, text, cap) == 0);
    memset(&c, 0, sizeof(c)); // no servers
    c.selected = -1;
    strcpy(c.player_name, "PS4 Player");
    n = config_format(&c, text, sizeof(text));
    assert(n && config_parse(&d, text, n, err, sizeof(err)) && !memcmp(&c, &d, sizeof(c)));

    // Several servers: "bad" has no usable URL and "steam" needs the Steam tool, so both are passed over.
#define LIST(sel, extra) "{\"selected\":\"" sel "\",\"servers\":[{\"name\":\"one\",\"apiUrl\":\"http://a/\"}," \
    "{\"name\":\"bad\",\"apiUrl\":\"a\"},{\"name\":\"steam\",\"apiUrl\":\"http://s\",\"steamLogin\":true}," \
    "{\"name\":\"two\",\"apiUrl\":\"http://b\",\"maxPlayers\":10}]" extra "}"
#define TOOL ",\"steamToolUrl\":\"http://10.0.0.2:8990\",\"steamToolKey\":\"00112233445566778899aabbccddeeff\"," \
    "\"steamId\":\"76561190000000000\""
    assert(PARSE(LIST("one", "")) && c.server_count == 4 && c.selected == 0);
    assert(config_select(&c, 0, err, sizeof(err)) && !strcmp(c.api_url, "http://a") && c.max_players == 20);
    assert(config_next(&c) == 3 && c.selected == 0);
    d = c;
    assert(!config_select(&c, 1, err, sizeof(err)) && !config_select(&c, 2, err, sizeof(err)) && !memcmp(&c, &d, sizeof(c)));
    assert(config_select(&c, 3, err, sizeof(err)) && !strcmp(c.api_url, "http://b") && c.max_players == 10);
    assert(!strcmp(c.status_url, "http://b/status") && config_next(&c) == 0);
    assert(PARSE(LIST("one", TOOL)) && config_select(&c, 0, err, sizeof(err)) && !c.steam_login && config_next(&c) == 2);
    assert(config_select(&c, 2, err, sizeof(err)) && c.steam_login && c.steam_port == 8990);
    assert(config_select(&c, 3, err, sizeof(err)) && !c.steam_login);
    assert(PARSE(LIST("", "")) && c.selected == -1 && config_select(&c, -1, err, sizeof(err)) && !c.api_url[0]);
    assert(!PARSE(LIST("three", "")) && !PARSE("{\"servers\":{}}") && !PARSE("{\"servers\":[{}]}") && err[0]);
    assert(PARSE("{\"apiUrl\":\"http://a\"}") && c.server_count == 1 && config_next(&c) == -1);

    // Only the selected server's https:// hosts get the bundled root certificates.
    assert(PARSE("{\"apiUrl\":\"https://Bt.example:8443/x\",\"statusUrl\":\"http://plain.example/s\"}"));
    assert(!config_https_host(&c, "bt.example")); // not selected yet
    assert(config_select(&c, 0, err, sizeof(err)) && config_https_host(&c, "bt.example"));
    assert(config_https_host(&c, "bt.example:443") && !config_https_host(&c, "plain.example"));
    assert(!config_https_host(&c, "bt.exampl") && !config_https_host(&c, "bt.example.org") && !config_https_host(&c, ""));

    // Steam login: all three members, or none.
#define STEAM(url, key, id) (PARSE("{\"apiUrl\":\"http://a\",\"steamToolUrl\":\"" url "\",\"steamToolKey\":\"" key \
                                   "\",\"steamId\":\"" id "\"}") && config_select(&c, c.selected, err, sizeof(err)))
#define KEY "00112233445566778899aabbccddeeff"
#define ID "76561190000000000"
    assert(STEAM("", "", "") && !c.steam_url[0]);
    assert(STEAM("http://10.0.0.2:8990/", KEY, ID));
    assert(c.steam_ip[0] == 10 && c.steam_ip[3] == 2 && c.steam_port == 8990);
    assert(!STEAM("http://10.0.0.2", KEY, ID) && !STEAM("http://10.0.0.256:1", KEY, ID));
    assert(!STEAM("https://10.0.0.2:8990", KEY, ID) && !STEAM("http://10.0.0.2:8990/x", KEY, ID));
    assert(!STEAM("http://10.0.0.2:0", KEY, ID) && !STEAM("http://10.0.0.2:70000", KEY, ID));
    assert(!STEAM("http://10.0.0.2:8990", "short", ID) && !STEAM("http://10.0.0.2:8990", KEY, "123"));
    puts("config: ok");

    char ticket[STEAM_TICKET_CAP], why[24];
#define REPLY(s) steam_reply_parse(s, strlen(s), ticket, why, sizeof(why))
    assert(REPLY("HTTP/1.1 200 OK\r\nA: b\r\n\r\n14AAff") && !strcmp(ticket, "14AAff"));
    assert(!REPLY("HTTP/1.1 200 OK\r\n\r\n14A") && !ticket[0]);
    assert(!REPLY("HTTP/1.1 200 OK\r\n\r\n") && !REPLY("HTTP/1.1 200 OK\r\n\r\nzz") && !REPLY("") && !REPLY("SSH-2.0"));
    assert(!REPLY("HTTP/1.1 503 X\r\n\r\nSteam is offline\n") && !strcmp(why, "Steam is offline?"));
    assert(!REPLY("HTTP/1.1 503 X\r\n\r\nmuch longer than the room for it") && strlen(why) == sizeof(why) - 1);
    memset(text, 'A', sizeof(text));
    memcpy(text, "HTTP/1.1 200 OK\r\n\r\n", 19);
    assert(!steam_reply_parse(text, sizeof(text), ticket, why, sizeof(why)));
    assert(steam_reply_parse(text, 19 + STEAM_TICKET_CAP - 1, ticket, why, sizeof(why)));
    puts("steam reply: ok");
    return 0;
}
