// Host test for src/config.c. Run with tests/host/run.sh.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "config.h"

int main(void)
{
    BtConfig c, d;
    char err[128] = "", text[8192];
#define PARSE(s) config_parse(&c, s, strlen(s), err, sizeof(err))
    assert(PARSE("{}") && !c.api_url[0] && c.max_players == 5 && !strcmp(c.player_name, "PS4 Player") && !c.player_id[0]);
    assert(config_finish(&c, err, sizeof(err)));
    assert(!PARSE("{ broken") && err[0]);
    assert(!PARSE("[]"));

    assert(PARSE("{\"apiUrl\":\"http://10.0.0.2:8989/\",\"maxPlayers\":500,\"playerName\":\"\"}"));
    assert(config_finish(&c, err, sizeof(err)));
    assert(!strcmp(c.api_url, "http://10.0.0.2:8989") && !strcmp(c.status_url, "http://10.0.0.2:8989/status"));
    assert(!strcmp(c.quickplay_url, "http://10.0.0.2:8989/status/mp_override.json"));
    assert(c.max_players == 5 && !strcmp(c.player_name, "PS4 Player"));

    assert(PARSE("{\"apiUrl\":\"10.0.0.2:8989\"}") && !config_finish(&c, err, sizeof(err)));
    assert(PARSE("{\"apiUrl\":\"http:///x\"}") && !config_finish(&c, err, sizeof(err)));
    assert(PARSE("{\"apiUrl\":\"http://a\",\"statusUrl\":\"b\"}") && !config_finish(&c, err, sizeof(err)));

    // A value that doesn't fit is an error, not a cut-off value.
    char big[400];
    memset(big, 'a', sizeof(big));
    big[299] = 0;
    snprintf(text, sizeof(text), "{\"playerId\":\"%s\"}", big);
    assert(!config_parse(&c, text, strlen(text), err, sizeof(err)));

    // Written and read back: the same config, also with quotes, backslashes, control characters and UTF-8.
    memset(&c, 0, sizeof(c));
    strcpy(c.api_url, "https://example.org/bt");
    strcpy(c.player_name, "S\"i\\g\x01gi \xC3\xA9");
    c.max_players = 12;
    unsigned char random[16] = {0, 1, 0xAB, 0xFF};
    config_make_id(random, c.player_id);
    assert(!strcmp(c.player_id, "bt-0001abff000000000000000000000000"));
    size_t n = config_format(&c, text, sizeof(text));
    assert(n && config_parse(&d, text, n, err, sizeof(err)));
    assert(!memcmp(&c, &d, sizeof(c)));
    assert(config_format(&c, text, 20) == 0);
    puts("config: ok");
    return 0;
}
