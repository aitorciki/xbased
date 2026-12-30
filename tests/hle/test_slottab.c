/*
 * xbased HLE GPU — the places of the surfaces sampled (hw/xbox/hle/vk/slottab.h).
 */
#include "hle_test.h"

#include "hw/xbox/hle/vk/slottab.h"

static HleSlotTab g_t;
static unsigned g_gone;
static uint64_t g_gone_slots;

static void gone(const HleSlotEnt *e)
{
    g_gone++;
    g_gone_slots += e->slot;
}

static HleSlotEnt *put(uint32_t id, uint32_t how, uint32_t slot)
{
    HleSlotEnt *e = hle_slottab_add(&g_t, id, how);
    if (e) {
        e->slot = slot;
    }
    return e;
}

/* As many surfaces as a game keeps, each with its own place whichever was
 * read last (the ones past the 256th had none, #954) */
static void test_many(void)
{
    for (uint32_t i = 0; i < 3000; i++) {
        HT_CHECK(!hle_slottab_get(&g_t, 100 + i, 0));
        HT_CHECK(put(100 + i, 0, i + 1) != NULL);
    }
    for (uint32_t i = 0; i < 3000; i++) {
        const HleSlotEnt *e = hle_slottab_get(&g_t, 100 + i, 0);
        HT_CHECK(e != NULL);
        HT_EQ_U32(e ? e->slot : 0, i + 1);
    }
    HT_CHECK(!hle_slottab_get(&g_t, 99, 0));
    HT_CHECK(!hle_slottab_get(&g_t, 3100, 0));
    HT_CHECK(!hle_slottab_get(&g_t, 100, 1));
}

/* A surface read two ways has two; it goes with both, the ones that share
 * its chain stay, and the next surfaces take what it left */
static void test_drop(void)
{
    const uint32_t id = 777, same = id + HLE_SLOTTAB_HEADS;     /* (both in the table above) */
    HT_CHECK(put(id, 0x100, 5000) != NULL);
    HT_CHECK(put(id, 3, 6000) != NULL);
    HT_EQ_U32(hle_slottab_get(&g_t, id, 0x100)->slot, 5000);
    HT_EQ_U32(hle_slottab_get(&g_t, id, 3)->slot, 6000);
    const uint32_t n = g_t.n, slot0 = hle_slottab_get(&g_t, id, 0)->slot;
    g_gone = 0;
    g_gone_slots = 0;
    hle_slottab_drop(&g_t, id, gone);
    HT_EQ_U32(g_gone, 3);
    HT_EQ_U32((uint32_t)g_gone_slots, slot0 + 5000 + 6000);
    HT_CHECK(!hle_slottab_get(&g_t, id, 0) && !hle_slottab_get(&g_t, id, 0x100) && !hle_slottab_get(&g_t, id, 3));
    HT_CHECK(hle_slottab_get(&g_t, same, 0) != NULL);
    hle_slottab_drop(&g_t, id, gone);                           /* it has none left */
    HT_EQ_U32(g_gone, 3);
    for (uint32_t k = 0; k < 3; k++) {
        HT_CHECK(put(9000 + k, 0, 1) != NULL);
    }
    HT_EQ_U32(g_t.n, n);
    HT_CHECK(put(9003, 0, 1) != NULL);
    HT_EQ_U32(g_t.n, n + 1);
}

/* Surfaces that come and go for hours take no more room than the most kept
 * at once */
static void test_turnover(void)
{
    hle_slottab_clear(&g_t);
    HT_CHECK(!hle_slottab_get(&g_t, 100, 0));
    for (uint32_t i = 0; i < 200000; i++) {
        HT_CHECK(put(1 + i, 0, i) != NULL);
        if (i >= 700) {
            hle_slottab_drop(&g_t, 1 + i - 700, gone);
            HT_CHECK(!hle_slottab_get(&g_t, 1 + i - 700, 0));
        }
    }
    HT_EQ_U32(g_t.n, 701);
    for (uint32_t i = 200000 - 700; i < 200000; i++) {
        const HleSlotEnt *e = hle_slottab_get(&g_t, 1 + i, 0);
        HT_CHECK(e && e->slot == i);
    }
    hle_slottab_clear(&g_t);
    HT_CHECK(!hle_slottab_get(&g_t, 200000, 0) && !g_t.e && !g_t.n && !g_t.free);
}

int main(void)
{
    HT_RUN(test_many);
    HT_RUN(test_drop);
    HT_RUN(test_turnover);
    HT_DONE();
}
