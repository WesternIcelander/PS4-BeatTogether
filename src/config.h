#pragma once
// /data/beatsaber/beattogether.json: which community server to use, and who the player is there. Without an apiUrl the
// mod stays off and the game keeps its own multiplayer.
//
//   {
//     "apiUrl": "http://192.168.0.10:8989",     the server's API; "" = off
//     "statusUrl": "",                          "" = apiUrl + "/status"
//     "maxPlayers": 5,
//     "playerName": "PS4 Player",
//     "playerId": "bt-<32 hex digits>"          made up once and kept; never the PSN account id
//   }

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char api_url[256];
    char status_url[256];
    char quickplay_url[288];
    int max_players;
    char player_name[64];
    char player_id[64];
} BtConfig;

// Parses the file's text; missing members get their defaults. false: not a JSON object (reason in err).
bool config_parse(BtConfig *c, const char *text, size_t len, char *err, size_t errcap);
// The derived URLs, and the check that the server is usable. false (reason in err) if apiUrl is set but no URL.
bool config_finish(BtConfig *c, char *err, size_t errcap);
// The config as JSON text. Returns the length, or 0 if it doesn't fit.
size_t config_format(const BtConfig *c, char *out, size_t cap);
// "bt-" + 32 hex digits.
void config_make_id(const unsigned char random[16], char out[64]);

// Loads the file, creates it if missing and adds a player id if it has none. false: the mod must stay off (logged).
bool config_load(BtConfig *c);
