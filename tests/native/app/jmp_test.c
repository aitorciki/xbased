/*
 * Jay's Magic Patcher's patches (native/app/mod_jmp.c) on the executable
 * they were made for: one that writes at file offsets and lists no CRC-32
 * goes in only on a release of the region it names, in its header or in its
 * file's name; one that finds its bytes, or knows the executable, on any.
 */
#include "native/app/mod_jmp.c"

#define LEN 0x2000u
#define TITLE 0x55530008u

static int g_fail, g_checks;

static void check(bool ok, const char *what)
{
    g_checks++;
    if (!ok) {
        g_fail++;
        printf("FAIL %s\n", what);
    }
}

static void wr32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

/* an executable sold in regions, one section */
static void make_xbe(uint8_t *x, uint32_t regions)
{
    memset(x, 0, LEN);
    memcpy(x, "XBEH", 4);
    wr32(x + 0x104, 0x10000);           /* base, headers' size */
    wr32(x + 0x108, 0x400);
    wr32(x + 0x118, 0x10180);           /* certificate */
    wr32(x + 0x11C, 1);                 /* sections, their headers */
    wr32(x + 0x120, 0x10300);
    wr32(x + 0x300 + 0x04, 0x11000);
    wr32(x + 0x300 + 0x08, 0x1000);
    wr32(x + 0x300 + 0x0C, 0x1000);
    wr32(x + 0x300 + 0x10, 0x1000);
    wr32(x + 0x180 + 0x08, TITLE);
    wr32(x + 0x180 + 0xA0, regions);
    memcpy(x + 0x1100, "\xC7\x46\x38\x02\x00\x00\x80", 7);
}

/* the records a patch of that name, region and record applies to an
 * executable sold in regions (-1: left off) */
static int apply(const char *name, const char *region, const char *version, const char *record, uint32_t regions,
                 char *why, size_t wn)
{
    static uint8_t x[LEN];
    make_xbe(x, regions);
    FILE *f = fopen(name, "wb");
    if (!f) {
        return -2;
    }
    fprintf(f, "#Jay's Magic Patcher (www.jayxbox.com)\r\nsystem=Xbox\r\ngame-title=A Game\r\nregion=%s\r\n"
               "version=%s\r\nnotes=60 FPS\r\n#60 FPS\r\n%s\r\n", region, version, record);
    fclose(f);
    why[0] = 0;
    const int n = nc_jmp_lines(name, x, LEN, TITLE, NULL, "id", true, NULL, why, wn);
    remove(name);
    return n;
}

int main(void)
{
    static const char AT[] = "0x1103:01", FIND[] = "C746380200\r\nC746380100", V[] = "55530008 (US-008)";
    char why[200], crc[64];
    static uint8_t x[LEN];

    check(apply("A Game {Misc} (NTSC) [me].JMP", "Global", V, AT, 4, why, sizeof(why)) == -1 &&
          strstr(why, "another region's"), "named (NTSC), its header says any: not on a European release");
    check(apply("A Game {Misc} (NTSC) [me].JMP", "Global", V, AT, 1, why, sizeof(why)) == 1, "on the North American one");
    check(apply("A Game {Misc} (NTSC) [me].JMP", "Global", V, AT, 7, why, sizeof(why)) == 1, "on one sold everywhere");
    check(apply("A Game {720p} (GLOBAL) [me].JMP", "Global", V, AT, 4, why, sizeof(why)) == 1, "any in both: everywhere");
    check(apply("A Game {720p} [me].JMP", "Global", V, AT, 4, why, sizeof(why)) == 1, "no region in its name: its header's");
    check(apply("A Game {Misc} (NTSC) [me].JMP", "NTSC", V, AT, 4, why, sizeof(why)) == -1, "NTSC in both: not on a European one");
    check(apply("A Game {Widescreen} (PAL) [me].JMP", "NTSC", V, AT, 4, why, sizeof(why)) == 1, "named (PAL), its header NTSC: on both");
    check(apply("A Game {Widescreen} (PAL) [me].JMP", "NTSC", V, AT, 1, why, sizeof(why)) == 1, "... and the other");
    check(apply("A Game {Misc} (NTSC) [me].JMP", "Global", V, FIND, 4, why, sizeof(why)) == 1, "one that finds its bytes: on any");
    make_xbe(x, 4);
    snprintf(crc, sizeof(crc), "%s {%08X}", V, crc32_of(x, LEN));
    check(apply("A Game {Misc} (NTSC) [me].JMP", "Global", crc, AT, 4, why, sizeof(why)) == 1, "one that names this executable");
    check(apply("A Game {Misc} (NTSC) [me].JMP", "Global", crc, AT, 1, why, sizeof(why)) == -1, "... and not another");
    check(apply("A Game {Misc} (NTSC) [me].JMP", "Global", "55530009 (US-009)", AT, 1, why, sizeof(why)) == -1, "another game's");

    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}
