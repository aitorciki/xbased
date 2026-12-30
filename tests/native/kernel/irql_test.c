/*
 * Host test of the guest-code KfLowerIrql (native/kernel/irql_code.h): its
 * own bytes run an instruction at a time, an interrupt whose routine queues a
 * DPC coming before each one of them in turn. Whichever it comes at, the DPC
 * has run once the call is over with the IRQL below DISPATCH_LEVEL.
 *
 * Built by tools/native/host-tests.sh.
 */
#include "native/kernel/irql_code.h"

#include <stdio.h>
#include <string.h>

static int g_fail;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                                         \
            g_fail++;                                                                                                  \
        }                                                                                                              \
    } while (0)

enum { DISPATCH = 2, DEVICE = 23, PASSIVE_CALL = 64 };

typedef struct Cpu {
    uint8_t irql, pending;      /* the KPCR's */
    uint8_t cl;
    bool zf, cf;
    unsigned queued, ran;       /* the DPCs */
    bool in_kernel;             /* it ended in the kernel's call */
} Cpu;

/* what the kernel does wherever it is with the IRQL below DISPATCH_LEVEL */
static void run_dpcs(Cpu *c)
{
    if (c->irql < DISPATCH) {
        c->ran += c->queued;
        c->queued = 0;
        c->pending = 0;
    }
}

/* the ISR and its return: false where the IRQL holds it */
static bool interrupt(Cpu *c)
{
    if (c->irql >= DEVICE) {
        return false;
    }
    c->queued++;
    c->pending = 1;
    run_dpcs(c);
    return true;
}

static uint8_t *kpcr(Cpu *c, const uint8_t *disp)
{
    const uint32_t at = nc_rd32(disp);
    CHECK(at == 0x24 || at == NC_KPCR_DPC_PENDING);
    return at == 0x24 ? &c->irql : &c->pending;
}

/* The code from its first byte to its RET or its end, the kernel's call
 * there. The interrupt comes before instruction `at` (-1: none). How many
 * instructions ran. */
static int run(Cpu *c, const uint8_t *code, size_t len, int at)
{
    size_t ip = 0;
    for (int n = 0; n < 32; n++) {
        if (n == at && !interrupt(c)) {
            return -1;
        }
        if (ip >= len) {
            c->irql = c->cl;            /* the kernel's KfLowerIrql, the scheduler after it */
            c->in_kernel = true;
            run_dpcs(c);
            return n;
        }
        const uint8_t *p = code + ip;
        if (p[0] == 0x64 && p[1] == 0x80 && p[2] == 0x3D) {             /* cmp byte fs:[disp32], imm8 */
            const uint8_t v = *kpcr(c, p + 3);
            c->zf = v == p[7];
            c->cf = v < p[7];
            ip += 8;
        } else if (p[0] == 0x64 && p[1] == 0x88 && p[2] == 0x0D) {      /* mov fs:[disp32], cl */
            *kpcr(c, p + 3) = c->cl;
            ip += 7;
        } else if (p[0] == 0x80 && p[1] == 0xF9) {                      /* cmp cl, imm8 */
            c->zf = c->cl == p[2];
            c->cf = c->cl < p[2];
            ip += 3;
        } else if (p[0] == 0x77) {                                      /* ja */
            ip += 2 + (!c->cf && !c->zf ? (int8_t)p[1] : 0);
        } else if (p[0] == 0x73) {                                      /* jae */
            ip += 2 + (!c->cf ? (int8_t)p[1] : 0);
        } else if (p[0] == 0x75) {                                      /* jne */
            ip += 2 + (!c->zf ? (int8_t)p[1] : 0);
        } else if (p[0] == 0xC3) {                                      /* ret */
            return n + 1;
        } else {
            printf("no such instruction here: %02x at %u\n", p[0], (unsigned)ip);
            g_fail++;
            return -1;
        }
    }
    CHECK(!"it goes on for ever");
    return -1;
}

/* Every drop, the interrupt at every place: the DPCs left in the queue at the
 * end of a call that went below DISPATCH_LEVEL. */
static unsigned left(const uint8_t *code, size_t len)
{
    static const uint8_t from[] = {0, 1, 2, 20, 23, 28}, to[] = {0, 1, 2, 20, 23};
    unsigned lost = 0;
    for (size_t f = 0; f < sizeof(from); f++) {
        for (size_t t = 0; t < sizeof(to); t++) {
            if (to[t] > from[f]) {
                continue;
            }
            for (int waiting = 0; waiting < 2; waiting++) {
                if (waiting && from[f] < DISPATCH) {
                    continue;           /* nothing waits there */
                }
                Cpu c = {.irql = from[f], .cl = to[t], .queued = (unsigned)waiting, .pending = (uint8_t)waiting};
                const int steps = run(&c, code, len, -1);
                CHECK(steps > 0);
                CHECK(c.irql == to[t]);
                CHECK(to[t] >= DISPATCH || !c.queued);
                CHECK(c.in_kernel == (from[f] > DISPATCH || (waiting && to[t] < DISPATCH)));
                for (int at = 0; at < steps; at++) {
                    Cpu i = {.irql = from[f], .cl = to[t], .queued = (unsigned)waiting, .pending = (uint8_t)waiting};
                    if (run(&i, code, len, at) < 0) {
                        continue;       /* held: it comes as the IRQL drops, in the kernel */
                    }
                    CHECK(i.irql == to[t]);
                    if (to[t] < DISPATCH) {
                        lost += i.queued;
                    } else {
                        CHECK(i.pending == (i.queued != 0));
                    }
                }
            }
        }
    }
    return lost;
}

/* The order up to 1.4.10, the look before the drop: this test has to find
 * what it left behind. */
static const uint8_t k_before[] = {
    0x64, 0x80, 0x3D, 0x24, 0x00, 0x00, 0x00, 0x02,
    0x77, 0x17,
    0x80, 0xF9, 0x02,
    0x73, 0x0A,
    0x64, 0x80, 0x3D, (uint8_t)NC_KPCR_DPC_PENDING, (uint8_t)(NC_KPCR_DPC_PENDING >> 8), 0x00, 0x00, 0x00,
    0x75, 0x08,
    0x64, 0x88, 0x0D, 0x24, 0x00, 0x00, 0x00,
    0xC3,
};

int main(void)
{
    CHECK(left(k_lower_irql, sizeof(k_lower_irql)) == 0);
    CHECK(left(k_before, sizeof(k_before)) > 0);
    CHECK(sizeof(k_lower_irql) == sizeof(k_before));    /* the exports after it stay where savestates have them */
    printf(g_fail ? "%d failed\n" : "irql: ok\n", g_fail);
    return g_fail != 0;
}
