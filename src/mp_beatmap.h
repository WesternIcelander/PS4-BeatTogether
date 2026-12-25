#pragma once
// MultiplayerCore's MpBeatmapPacket: what a player's suggested custom song is called. Data comes from other players,
// so every length is checked.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MP_TAIL_MAX 4096

typedef struct {
    char hash[41]; // upper case
    char name[256], sub_name[128], author[256], mapper[256], characteristic[64];
    float bpm, duration;
    uint32_t difficulty;
    // Requirements, contributors and colors of the characteristic's difficulties, passed on as received.
    uint8_t tail[MP_TAIL_MAX];
    size_t tail_len; // 0: none known
} MpBeatmap;

// Reads a session message of MultiplayerCore (after its type byte 100): the packet's name, then its content. False if
// it's another packet or broken.
bool mp_beatmap_read(const uint8_t *data, size_t len, MpBeatmap *out);
// Writes the queue entry for the game's reliable queue (length, message types, name, content). Returns its size, or 0
// if it doesn't fit.
size_t mp_beatmap_write(const MpBeatmap *map, uint8_t *out, size_t cap);
// Fills the tail from the song's Info.dat (v2 to v4): the difficulties of map->characteristic and the mods each requires.
// False if it can't be read or fits badly; the tail is empty then.
bool mp_beatmap_details(MpBeatmap *map, const char *info, size_t len);
// Whether the tail lists a difficulty. BeatTogether's server ignores a suggestion whose packet doesn't list its own.
bool mp_beatmap_lists(const MpBeatmap *map, uint32_t difficulty);
// Whether a difficulty is known to require this mod.
bool mp_beatmap_requires(const MpBeatmap *map, uint32_t difficulty, const char *mod);
