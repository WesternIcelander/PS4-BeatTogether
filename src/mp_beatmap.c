#include "mp_beatmap.h"

#include <ctype.h>
#include <string.h>

#include "json.h"

#define PACKET_NAME "MpBeatmapPacket"
#define TYPE_SESSION 7           // ConnectedPlayerManager.InternalMessageType.MultiplayerSession
#define TYPE_MULTIPLAYER_CORE 100 // MultiplayerSessionManager.MessageType, MultiplayerCore's own

typedef struct {
    const uint8_t *data;
    size_t len, pos;
    bool ok;
} Reader;

static uint32_t read_u32(Reader *r)
{
    uint32_t v = 0;
    if (!r->ok || r->len - r->pos < 4) {
        r->ok = false;
        return 0;
    }
    memcpy(&v, r->data + r->pos, 4);
    r->pos += 4;
    return v;
}

static float read_float(Reader *r)
{
    const uint32_t bits = read_u32(r);
    float v;
    memcpy(&v, &bits, 4);
    return v;
}

// A text that is too long is cut at a whole UTF-8 character. Control characters become spaces.
static void read_text(Reader *r, char *out, size_t cap)
{
    const uint32_t len = read_u32(r);
    out[0] = 0;
    if (!r->ok || len > r->len - r->pos) {
        r->ok = false;
        return;
    }
    const uint8_t *text = r->data + r->pos;
    size_t n = len;
    if (n > cap - 1) {
        n = cap - 1;
        while (n > 0 && (text[n] & 0xC0) == 0x80)
            n--;
    }
    for (size_t i = 0; i < n; i++)
        out[i] = text[i] < 0x20 ? ' ' : (char)text[i];
    out[n] = 0;
    r->pos += len;
}

bool mp_beatmap_read(const uint8_t *data, size_t len, MpBeatmap *out)
{
    Reader r = {data, len, 0, true};
    char text[64];
    memset(out, 0, sizeof(*out));
    read_text(&r, text, sizeof(text));
    if (!r.ok || strcmp(text, PACKET_NAME) != 0)
        return false;
    read_text(&r, text, sizeof(text));
    if (!r.ok || strlen(text) != 40)
        return false;
    for (int i = 0; i < 40; i++) {
        if (!isxdigit((unsigned char)text[i]))
            return false;
        out->hash[i] = (char)toupper((unsigned char)text[i]);
    }
    read_text(&r, out->name, sizeof(out->name));
    read_text(&r, out->sub_name, sizeof(out->sub_name));
    read_text(&r, out->author, sizeof(out->author));
    read_text(&r, out->mapper, sizeof(out->mapper));
    out->bpm = read_float(&r);
    out->duration = read_float(&r);
    read_text(&r, out->characteristic, sizeof(out->characteristic));
    out->difficulty = read_u32(&r);
    if (!r.ok)
        return false;
    if (len - r.pos <= sizeof(out->tail)) {
        out->tail_len = len - r.pos;
        memcpy(out->tail, data + r.pos, out->tail_len);
    }
    return true;
}

typedef struct {
    uint8_t *data;
    size_t cap, pos;
    bool ok;
} Writer;

static void put(Writer *w, const void *data, size_t len)
{
    if (!w->ok || len > w->cap - w->pos) {
        w->ok = false;
        return;
    }
    memcpy(w->data + w->pos, data, len);
    w->pos += len;
}

static void put_text(Writer *w, const char *text)
{
    const uint32_t len = (uint32_t)strlen(text);
    put(w, &len, 4);
    put(w, text, len);
}

size_t mp_beatmap_write(const MpBeatmap *map, uint8_t *out, size_t cap)
{
    // The length in front has 1 to 5 bytes (7 bits each), so the content is written behind the longest one first.
    if (cap < 8)
        return 0;
    Writer w = {out + 5, cap - 5, 0, true};
    const uint8_t types[2] = {TYPE_SESSION, TYPE_MULTIPLAYER_CORE}, no_details[3] = {0, 0, 0};
    put(&w, types, 2);
    put_text(&w, PACKET_NAME);
    put_text(&w, map->hash);
    put_text(&w, map->name);
    put_text(&w, map->sub_name);
    put_text(&w, map->author);
    put_text(&w, map->mapper);
    put(&w, &map->bpm, 4);
    put(&w, &map->duration, 4);
    put_text(&w, map->characteristic);
    put(&w, &map->difficulty, 4);
    if (map->tail_len)
        put(&w, map->tail, map->tail_len);
    else
        put(&w, no_details, 3);
    if (!w.ok)
        return 0;
    size_t head = 0;
    uint32_t left = (uint32_t)w.pos;
    do {
        out[head++] = (uint8_t)((left & 0x7F) | (left > 0x7F ? 0x80 : 0));
        left >>= 7;
    } while (left);
    memmove(out + head, out + 5, w.pos);
    return head + w.pos;
}

static bool text_is(const JsonNode *object, const char *key, const char *value)
{
    const char *text = json_get_str(object, key);
    return text && strcmp(text, value) == 0;
}

// One difficulty of Info.dat: its number, then the count and names of its required mods.
static bool put_difficulty(Writer *w, const JsonNode *entry, const char *name_key, const char *custom, const char *required)
{
    static const char *const names[] = {"Easy", "Normal", "Hard", "Expert", "ExpertPlus"};
    uint8_t which = 0, count = 0;
    while (which < 5 && !text_is(entry, name_key, names[which]))
        which++;
    if (which == 5)
        return false;
    put(w, &which, 1);
    const size_t count_at = w->pos;
    put(w, &count, 1);
    const JsonNode *list = json_get(json_get(entry, custom), required);
    for (const JsonNode *mod = list && list->type == JSON_ARRAY ? list->child : NULL; mod && count < 255; mod = mod->next)
        if (mod->type == JSON_STRING) {
            put_text(w, mod->str);
            count++;
        }
    if (w->ok)
        w->data[count_at] = count;
    return true;
}

bool mp_beatmap_details(MpBeatmap *map, const char *info, size_t len)
{
    Json json;
    memset(&json, 0, sizeof(json));
    const JsonNode *root = json_parse(&json, info, len);
    Writer w = {map->tail, sizeof(map->tail), 0, true};
    uint8_t count = 0;
    put(&w, &count, 1);
    const JsonNode *list = json_get(root, "difficultyBeatmaps"); // v4
    for (const JsonNode *d = list && list->type == JSON_ARRAY ? list->child : NULL; d; d = d->next)
        if (text_is(d, "characteristic", map->characteristic))
            count += put_difficulty(&w, d, "difficulty", "customData", "requirements");
    list = json_get(root, "_difficultyBeatmapSets"); // v2, v3
    for (const JsonNode *set = list && list->type == JSON_ARRAY ? list->child : NULL; set; set = set->next) {
        const JsonNode *maps = json_get(set, "_difficultyBeatmaps");
        if (text_is(set, "_beatmapCharacteristicName", map->characteristic))
            for (const JsonNode *d = maps && maps->type == JSON_ARRAY ? maps->child : NULL; d; d = d->next)
                count += put_difficulty(&w, d, "_difficulty", "_customData", "_requirements");
    }
    const uint8_t no_extras[2] = {0, 0}; // contributors, colors
    put(&w, no_extras, 2);
    json_free(&json);
    map->tail[0] = count;
    map->tail_len = w.ok && count ? w.pos : 0;
    return map->tail_len != 0;
}

// Looks for a difficulty, and in it for a mod unless that is NULL.
static bool find(const MpBeatmap *map, uint32_t difficulty, const char *mod)
{
    // Difficulties (1 byte count), each: difficulty, count (1 byte each), names.
    Reader r = {map->tail, map->tail_len, 0, true};
    const int difficulties = r.len ? r.data[r.pos++] : 0;
    for (int i = 0; i < difficulties && r.len - r.pos >= 2; i++) {
        const uint8_t which = r.data[r.pos++];
        const int names = r.data[r.pos++];
        if (which == difficulty && !mod)
            return true;
        for (int j = 0; j < names; j++) {
            char name[64];
            read_text(&r, name, sizeof(name));
            if (!r.ok)
                return false;
            if (which == difficulty && mod && strcmp(name, mod) == 0)
                return true;
        }
    }
    return false;
}

bool mp_beatmap_lists(const MpBeatmap *map, uint32_t difficulty) { return find(map, difficulty, NULL); }

bool mp_beatmap_requires(const MpBeatmap *map, uint32_t difficulty, const char *mod) { return find(map, difficulty, mod); }
