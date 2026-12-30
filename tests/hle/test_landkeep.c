/*
 * xbased HLE GPU — what a landing writes beside the guest's own bytes
 * (hw/xbox/hle/vk/landkeep.h).
 */
#include "hle_test.h"

#include "hw/xbox/hle/vk/landkeep.h"

/* Whether byte a of the range lands, said plainly */
static int lands(uint32_t a, uint32_t len, uint32_t head, uint32_t tail, uint32_t pa, uint32_t npa, uint32_t nlen)
{
    const int kept = a < head || a >= len - (tail < len ? tail : len);
    return !kept || (nlen && pa + a >= npa && pa + a - npa < nlen);
}

/* Every shape of a small range against the plain rule: the pieces are in
 * order, don't touch and hold just those bytes */
static void test_pieces(void)
{
    const uint32_t pa = 100;
    unsigned bad = 0, cases = 0;
    for (uint32_t len = 1; len <= 12; len++) {
        for (uint32_t head = 0; head <= len; head++) {
            for (uint32_t tail = 0; tail <= len - head; tail++) {
                for (uint32_t npa = pa - 3; npa < pa + len + 2; npa++) {
                    for (uint32_t nlen = 0; nlen <= len + 4; nlen++) {
                        HleLandPiece p[HLE_LAND_PIECES];
                        const unsigned n = hle_land_pieces(pa, len, head, tail, npa, nlen, p);
                        uint8_t dst[16], src[16];
                        memset(dst, 1, sizeof(dst));
                        memset(src, 2, sizeof(src));
                        hle_land_copy(dst, src, 0, len, p, n);
                        for (uint32_t a = 0; a < sizeof(dst); a++) {
                            bad += dst[a] != (a < len && lands(a, len, head, tail, pa, npa, nlen) ? 2 : 1);
                        }
                        bad += n > HLE_LAND_PIECES;
                        for (unsigned k = 1; k < n; k++) {
                            bad += p[k].off <= p[k - 1].off + p[k - 1].len;
                        }
                        cases++;
                    }
                }
            }
        }
    }
    HT_EQ_U32(bad, 0);
    HT_CHECK(cases > 50000);
}

/* A picture's rows, narrower than their pitch: what is between them isn't
 * written, nor the ends the guest keeps */
static void test_rows(void)
{
    enum { PITCH = 64, ROW = 40, ROWS = 8, LEN = PITCH * (ROWS - 1) + ROW };
    static uint8_t dst[LEN + 8], src[LEN + 8];
    memset(dst, 1, sizeof(dst));
    memset(src, 2, sizeof(src));
    HleLandPiece p[HLE_LAND_PIECES];
    const unsigned n = hle_land_pieces(0x1f00, LEN, 100, 50, 0, 0, p);
    HT_EQ_U32(n, 1);
    for (uint32_t y = 0; y < ROWS; y++) {
        hle_land_copy(dst, src, y * PITCH, ROW, p, n);
    }
    unsigned bad = 0;
    for (uint32_t a = 0; a < sizeof(dst); a++) {
        bad += dst[a] != (a >= 100 && a < LEN - 50 && a % PITCH < ROW ? 2 : 1);
    }
    HT_EQ_U32(bad, 0);
}

/* The end of memory: no sum wraps */
static void test_high(void)
{
    HleLandPiece p[HLE_LAND_PIECES];
    HT_EQ_U32(hle_land_pieces(0xfffff000u, 0x1000, 16, 16, 0xfffffff8u, 8, p), 2);
    HT_EQ_U32(p[0].off, 16);
    HT_EQ_U32(p[0].len, 0x1000 - 32);
    HT_EQ_U32(p[1].off, 0xff8);
    HT_EQ_U32(p[1].len, 8);
}

int main(void)
{
    HT_RUN(test_pieces);
    HT_RUN(test_rows);
    HT_RUN(test_high);
    HT_DONE();
}
