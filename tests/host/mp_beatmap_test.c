// Host test for src/mp_beatmap.c. Run with tests/host/run.sh.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "mp_beatmap.h"

static uint8_t g_buf[8192];
static size_t g_len;

static void raw(const void *data, size_t len)
{
    memcpy(g_buf + g_len, data, len);
    g_len += len;
}
static void u32(uint32_t v) { raw(&v, 4); }
static void text(const char *s)
{
    u32((uint32_t)strlen(s));
    raw(s, strlen(s));
}

// As MultiplayerCore writes it: one requirement, one contributor, one color set with the left color.
static void pc_packet(const char *hash, const char *name)
{
    const float bpm = 128.5f, duration = 200.25f, color[3] = {1, 0.5f, 0};
    g_len = 0;
    text("MpBeatmapPacket");
    text(hash), text(name), text("sub"), text("author"), text("mapper");
    raw(&bpm, 4), raw(&duration, 4);
    text("Standard"), u32(4);
    raw("\x01\x04\x01", 3), text("Chroma");
    raw("\x01", 1), text("role"), text("who"), text("icon.png");
    raw("\x01\x04\x01", 3), raw(color, 12);
}

#define HASH "cb3ad14218c3b0389460399b892a0c5319572bf4"

int main(void)
{
    static MpBeatmap a, b;
    static uint8_t out[8192];
    pc_packet(HASH, "#menow \xC3\xA9");
    assert(mp_beatmap_read(g_buf, g_len, &a));
    assert(!strcmp(a.hash, "CB3AD14218C3B0389460399B892A0C5319572BF4") && !strcmp(a.name, "#menow \xC3\xA9"));
    assert(!strcmp(a.author, "author") && !strcmp(a.mapper, "mapper") && !strcmp(a.characteristic, "Standard"));
    assert(a.bpm == 128.5f && a.duration == 200.25f && a.difficulty == 4 && a.tail_len > 0);

    assert(mp_beatmap_requires(&a, 4, "Chroma") && !mp_beatmap_requires(&a, 3, "Chroma"));
    assert(!mp_beatmap_requires(&a, 4, "Noodle Extensions"));
    b = a;
    for (b.tail_len = 0; b.tail_len < 13; b.tail_len++)
        assert(!mp_beatmap_requires(&b, 4, "Chroma"));

    // Written: length (two bytes here), session type, MultiplayerCore's type, then the same content again.
    const size_t len = mp_beatmap_write(&a, out, sizeof(out));
    assert(len > 130 && (out[0] & 0x80) && !(out[1] & 0x80));
    assert(((size_t)(out[0] & 0x7F) | (size_t)out[1] << 7) == len - 2 && out[2] == 7 && out[3] == 100);
    assert(len - 4 == g_len && mp_beatmap_read(out + 4, len - 4, &b));
    memcpy(b.hash, a.hash, sizeof(a.hash));
    assert(!memcmp(&a, &b, sizeof(a)));
    for (size_t cap = 0; cap < len; cap++)
        assert(!mp_beatmap_write(&a, out, cap));

    // Without details: three empty lists.
    const size_t tail = a.tail_len;
    a.tail_len = 0;
    const size_t bare = mp_beatmap_write(&a, out, sizeof(out));
    assert(bare && !out[bare - 1] && !out[bare - 2] && !out[bare - 3]);

    // The tail from Info.dat, v2 and v4: only this characteristic's difficulties, with their required mods.
    static const char v2[] = "{\"_difficultyBeatmapSets\":[{\"_beatmapCharacteristicName\":\"Lawless\",\"_difficultyBeatmaps\":["
        "{\"_difficulty\":\"Easy\"}]},{\"_beatmapCharacteristicName\":\"Standard\",\"_difficultyBeatmaps\":["
        "{\"_difficulty\":\"Hard\"},{\"_difficulty\":\"ExpertPlus\",\"_customData\":{\"_requirements\":[\"Chroma\","
        "\"Noodle Extensions\"]}}]}]}";
    static const char v4[] = "{\"version\":\"4.0.0\",\"difficultyBeatmaps\":[{\"characteristic\":\"Standard\",\"difficulty\":"
        "\"Expert\",\"customData\":{\"requirements\":[\"Chroma\"]}},{\"characteristic\":\"OneSaber\",\"difficulty\":\"Easy\"}]}";
    assert(mp_beatmap_details(&a, v2, strlen(v2)) && a.tail[0] == 2);
    assert(mp_beatmap_lists(&a, 2) && mp_beatmap_lists(&a, 4) && !mp_beatmap_lists(&a, 0) && !mp_beatmap_lists(&a, 3));
    assert(mp_beatmap_requires(&a, 4, "Noodle Extensions") && !mp_beatmap_requires(&a, 2, "Chroma"));
    const size_t own = mp_beatmap_write(&a, out, sizeof(out));
    assert(own && mp_beatmap_read(out + 4, own - 4, &b) && b.tail_len == a.tail_len && !memcmp(a.tail, b.tail, a.tail_len));
    assert(mp_beatmap_details(&a, v4, strlen(v4)) && a.tail[0] == 1 && mp_beatmap_requires(&a, 3, "Chroma"));
    assert(!mp_beatmap_lists(&a, 0));
    strcpy(a.characteristic, "NoArrows");
    assert(!mp_beatmap_details(&a, v2, strlen(v2)) && !a.tail_len && !mp_beatmap_lists(&a, 4));
    assert(!mp_beatmap_details(&a, "{", 1) && !mp_beatmap_details(&a, "[]", 2) && !a.tail_len);

    // Cut off anywhere before the end of the difficulty: refused. An unmapped page follows the data, so reading past
    // the end crashes the test.
    uint8_t *pages = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(pages != MAP_FAILED && mprotect(pages + 4096, 4096, PROT_NONE) == 0);
    for (size_t n = 0; n <= g_len; n++) {
        memcpy(pages + 4096 - n, g_buf, n);
        assert(mp_beatmap_read(pages + 4096 - n, n, &b) == (n >= g_len - tail));
    }

    // Too long a name is cut at a whole character; bad hashes, lengths and other packets are refused.
    char big[601];
    for (int i = 0; i < 600; i += 2)
        memcpy(big + i, "\xC3\xA9", 2);
    big[600] = 0;
    pc_packet(HASH, big);
    assert(mp_beatmap_read(g_buf, g_len, &a) && strlen(a.name) == 254 && !strcmp(a.author, "author"));
    pc_packet("../../../../../../../../../../../../etc/", "x");
    assert(!mp_beatmap_read(g_buf, g_len, &a));
    pc_packet("ABC", "x");
    assert(!mp_beatmap_read(g_buf, g_len, &a));
    pc_packet(HASH, "x");
    memset(g_buf + 19 + 4 + 40, 0xFF, 4);
    assert(!mp_beatmap_read(g_buf, g_len, &a));
    g_len = 0;
    text("MpPlayerData"), text("x");
    assert(!mp_beatmap_read(g_buf, g_len, &a));
    puts("song info packet: ok");
    return 0;
}
