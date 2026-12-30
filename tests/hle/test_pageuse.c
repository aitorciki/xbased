#include "hw/xbox/hle/mem/pageuse.h"
#include "hle_test.h"

static void test_pageuse(void)
{
    HlePageUse p;
    HT_CHECK(hle_pageuse_init(&p, 1u << 20));       /* 256 pages */
    hle_pageuse_mark(&p, 0x1800, 0x2000, 7);        /* pages 1..3 */
    hle_pageuse_mark(&p, 0x3000, 0x10, 4);          /* page 3 keeps max 7 */
    HT_CHECK(hle_pageuse_get(&p, 0x0000, 0x1000) == 0);
    HT_CHECK(hle_pageuse_get(&p, 0x3FFC, 4) == 7);
    HT_CHECK(hle_pageuse_get(&p, 0x0000, 0x100000) == 7);
    HT_CHECK(hle_pageuse_get(&p, 0xFFFFF000, 0x1000) == 0);   /* outside */
    HT_CHECK(p.max == 7);
    hle_pageuse_fini(&p);
}

/* Parts of pages: a range's value is the bytes' it shares, a part marked
 * again keeps the greater value, one the GPU is done with makes room. */
static void test_partuse(void)
{
    static HlePartUse p;
    HT_CHECK(hle_partuse_mark(&p, 0x41F80, 0x80, 7, 0));    /* a 16 x 2 target in the middle of a page */
    HT_CHECK(hle_partuse_get(&p, 0x41E88, 4) == 0);         /* the title's data on the same page */
    HT_CHECK(hle_partuse_get(&p, 0x41F7C, 4) == 0);
    HT_CHECK(hle_partuse_get(&p, 0x41F7D, 4) == 7);
    HT_CHECK(hle_partuse_get(&p, 0x41FFF, 1) == 7);
    HT_CHECK(hle_partuse_get(&p, 0x42000, 4) == 0);
    HT_CHECK(hle_partuse_get(&p, 0x41000, 0x1000) == 7);    /* the page whole */
    HT_CHECK(hle_partuse_mark(&p, 0x41F00, 0x80, 9, 0));    /* another beside it */
    HT_CHECK(hle_partuse_get(&p, 0x41F40, 0x80) == 9);
    HT_EQ_U32(p.n, 2);
    HT_CHECK(hle_partuse_mark(&p, 0x41F80, 0x80, 12, 0));   /* the same again: one entry, the later value */
    HT_CHECK(hle_partuse_mark(&p, 0x41F80, 0x80, 10, 0));
    HT_EQ_U32(p.n, 2);
    HT_CHECK(hle_partuse_get(&p, 0x41F80, 4) == 12);
    HT_CHECK(hle_partuse_get(&p, 0x41F80, 0) == 0);
    for (unsigned i = p.n; i < HLE_PARTS; i++) {
        HT_CHECK(hle_partuse_mark(&p, 0x100000 + i * 0x100, 0x10, 20 + i, 0));
    }
    HT_CHECK(!hle_partuse_mark(&p, 0x200000, 0x10, 500, 5));    /* full, none of them done */
    HT_CHECK(hle_partuse_get(&p, 0x200000, 0x10) == 0);
    HT_CHECK(hle_partuse_mark(&p, 0x200000, 0x10, 500, 9));     /* 9 is: its place taken */
    HT_CHECK(hle_partuse_get(&p, 0x200000, 0x10) == 500);
    HT_CHECK(hle_partuse_get(&p, 0x41F00, 0x80) == 0);
    HT_CHECK(hle_partuse_get(&p, 0x41F80, 4) == 12);
}

/* A range's count moves when any page of it is freed, and only then. */
static void test_pagefree(void)
{
    HlePageFree p;
    HT_CHECK(hle_pagefree_init(&p, 1u << 20));      /* 256 pages */
    const uint32_t pa = 0x5800, len = 0x2850;       /* a 112 x 23 target of 32 bits: pages 5..8 */
    const uint32_t c0 = hle_pagefree_count(&p, pa, len);
    HT_EQ_U32(c0, 0);
    hle_pagefree_mark(&p, 0x4000, 0x1000);          /* the page before */
    hle_pagefree_mark(&p, 0x9000, 0x3000);          /* the pages after */
    HT_EQ_U32(hle_pagefree_count(&p, pa, len), c0);
    hle_pagefree_mark(&p, 0x8000, 0x1000);          /* its last page */
    const uint32_t c1 = hle_pagefree_count(&p, pa, len);
    HT_CHECK(c1 != c0);
    hle_pagefree_mark(&p, 0x5FFF, 1);               /* one byte of its first page */
    const uint32_t c2 = hle_pagefree_count(&p, pa, len);
    HT_CHECK(c2 != c1);
    hle_pagefree_mark(&p, 0, 1u << 20);             /* everything */
    HT_EQ_U32(hle_pagefree_count(&p, pa, len), c2 + 4);
    HT_EQ_U32(hle_pagefree_count(&p, pa, 0), 0);
    /* outside the memory, and a range that runs past its end */
    hle_pagefree_mark(&p, 0xFFFFF000u, 0x1000);
    HT_EQ_U32(hle_pagefree_count(&p, 0xFFFFF000u, 0x1000), 0);
    HT_EQ_U32(hle_pagefree_count(&p, 0xFF000, 0x10000000u), 1);     /* its one page inside */
    hle_pagefree_fini(&p);
    HlePageFree none = { 0 };                       /* never set up: nothing counted */
    hle_pagefree_mark(&none, 0, 0x1000);
    HT_EQ_U32(hle_pagefree_count(&none, 0, 0x1000), 0);
}

static void test_overlap(void)
{
    HT_CHECK(hle_ranges_overlap(0x1000, 0x1000, 0x1FFF, 1));
    HT_CHECK(!hle_ranges_overlap(0x1000, 0x1000, 0x2000, 1));
    HT_CHECK(!hle_ranges_overlap(0x1000, 0x1000, 0x0FFF, 1));
    HT_CHECK(hle_ranges_overlap(0x1000, 0x1000, 0x0FFF, 2));
    HT_CHECK(hle_ranges_overlap(0x1000, 1, 0, 0x100000000ull));
    HT_CHECK(!hle_ranges_overlap(0x1000, 0, 0, 0x100000000ull));
    HT_CHECK(!hle_ranges_overlap(0x1000, 0x1000, 0x1800, 0));
    /* ends past 4 GiB */
    HT_CHECK(hle_ranges_overlap(0xFFFFF000u, 0x2000, 0xFFFFFFFFu, 1));
    HT_CHECK(!hle_ranges_overlap(0xFFFFF000u, 0x2000, 0x0, 0x1000));
}

int main(void)
{
    HT_RUN(test_pageuse);
    HT_RUN(test_partuse);
    HT_RUN(test_pagefree);
    HT_RUN(test_overlap);
    HT_DONE();
}
