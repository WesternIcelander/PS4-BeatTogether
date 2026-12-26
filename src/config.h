#pragma once
// /data/beatsaber/beattogether.json: the community servers, which one is used, and who the player is there. With no
// server selected the mod stays off and the game keeps its own multiplayer.
//
//   {
//     "selected": "Home",                       a server's name; "" = off. The Online menu's server button changes it
//     "servers": [
//       {
//         "name": "Home",
//         "apiUrl": "http://192.168.0.10:8989", the server's API
//         "statusUrl": "",                      "" = apiUrl + "/status"
//         "maxPlayers": 20,                     the most "Create Server" offers
//         "steamLogin": false                   true: log in as the Steam account below, for servers that check logins
//       }
//     ],
//     "playerName": "PS4 Player",
//     "playerId": "bt-<32 hex digits>"          made up once and kept; never the PSN account id
//     "steamToolUrl": "http://192.168.0.10:8990",  Steam login through the PC tool (tools/steam-login). The tool prints
//     "steamToolKey": "<32 hex digits>",           these three lines. On servers with steamLogin the player is this Steam
//     "steamId": "7656119..."                      account, and playerId isn't used.
//   }
//
// A file without "servers" has a single server's members (apiUrl, statusUrl, maxPlayers) at the top; it uses the Steam
// login if the tool is set.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SERVERS_MAX 8

typedef struct {
    char name[48];
    char api_url[256];
    char status_url[256];
    int max_players;
    bool steam_login;
} BtServer;

typedef struct {
    BtServer servers[SERVERS_MAX];
    int server_count;
    char player_name[64];
    char player_id[64];
    char steam_url[64]; // "" = no Steam tool
    char steam_key[40];
    char steam_id[24];
    // Set by config_select:
    int selected; // index in servers, -1 = off
    char api_url[256];
    char status_url[256];
    char quickplay_url[288];
    int max_players;
    bool steam_login;
    uint8_t steam_ip[4]; // from steam_url
    uint16_t steam_port;
} BtConfig;

// Parses the file's text; missing members get their defaults. false: not a usable JSON object (reason in err).
// Sets `selected` only; config_select does the rest.
bool config_parse(BtConfig *c, const char *text, size_t len, char *err, size_t errcap);
// Uses a server (-1 = none): checks it and the Steam login if it needs that, and sets the members above. false: reason
// in err, and nothing changed.
bool config_select(BtConfig *c, int index, char *err, size_t errcap);
// The next server after the selected one that can be used, or -1 if there is no other.
int config_next(const BtConfig *c);
// Whether one of the selected server's https:// URLs is on this host ("name" or "name:port").
bool config_https_host(const BtConfig *c, const char *host);
// The config as JSON text. Returns the length, or 0 if it doesn't fit.
size_t config_format(const BtConfig *c, char *out, size_t cap);
// "bt-" + 32 hex digits.
void config_make_id(const unsigned char random[16], char out[64]);

// Loads the file, creates it if missing and adds a player id if it has none. false: the mod must stay off (logged).
bool config_load(BtConfig *c);
// Writes the file, e.g. after another server was selected.
bool config_save(const BtConfig *c);
