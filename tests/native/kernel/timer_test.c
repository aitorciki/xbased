/*
 * Host test of the kernel's timers and DPCs against the IRQL
 * (native/kernel/timer.c, intr.c): nothing runs out at DISPATCH_LEVEL or
 * above, what did meanwhile comes as it drops, and guest code finds that out
 * in the KPCR. No guest code runs: the test stands in for the title, its
 * DPCs and the kernel's look at the time in each call (kernel.c).
 *
 * Built by tools/native/host-tests.sh.
 */
#include "native/kernel/kernel.h"
#include "native/core/irq.h"
#include "native/state/state.h"
#include "hw/xbox/hle/host.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------ what they call elsewhere */

static uint64_t g_now = 1000000000;     /* the host's time: the test's own */
static uint32_t g_lines;                /* asserted interrupt lines */
static struct { const char *name; NcKFn fn; } g_impl[64];
static unsigned g_nimpl;
NcSchedStats g_nc_sched;

void nc_kernel_impl(NcKernel *k, const char *name, NcKFn fn)
{
    (void)k;
    if (g_nimpl < sizeof(g_impl) / sizeof(g_impl[0])) {
        g_impl[g_nimpl].name = name;
        g_impl[g_nimpl++].fn = fn;
    }
}
void nc_log(const char *tag, const char *fmt, ...) { (void)tag; (void)fmt; }
void nc_kernel_clock_arm(NcKernel *k) { (void)k; }
uint64_t nc_ke_now_ns(void) { return g_now; }
uint64_t nc_ke_system_time(void) { return g_now / 100; }
uint64_t nc_ke_due(int64_t due) { return due < 0 ? g_now / 100 + (uint64_t)-due : (uint64_t)due; }
uint64_t nc_ke_due_ns(uint64_t at) { return at ? at * 100 : g_now; }
uint64_t nc_ke_next_tick_ns(uint64_t t) { return t; }
NcThread *nc_ps_thread_of(NcKernel *k, uint32_t ethread) { (void)k; (void)ethread; return NULL; }
void nc_ps_ready(NcKernel *k, NcThread *t) { (void)k; t->state = NC_T_READY; }
bool nc_apc_queue(NcKernel *k, NcThread *t, const NcApc *a) { (void)k; (void)t; (void)a; return false; }
uint32_t nc_ob_create(NcKernel *k, enum NcObType type, uint32_t size) { (void)k; (void)type; (void)size; return 0; }
uint32_t nc_ob_handle(NcKernel *k, uint32_t obj, enum NcObType type) { (void)k; (void)obj; (void)type; return 0; }
uint32_t nc_ob_lookup(NcKernel *k, uint32_t h, enum NcObType *type) { (void)k; (void)h; (void)type; return 0; }
void nc_context_init(NcCpu *cpu, NcCpuContext *c, uint32_t eip, uint32_t esp) { (void)cpu; (void)c; (void)eip; (void)esp; }
uint32_t nc_irq_lines(void) { return g_lines; }
void nc_irq_enable(unsigned line, bool on) { (void)line; (void)on; }
void nc_irq_edge(unsigned line, bool on) { (void)line; (void)on; }
void nc_irq_take(unsigned line) { (void)line; }
void nc_kernel_callout_at_irql(NcKernel *k, NcFrame *f, uint32_t va, const uint32_t *a, unsigned n, uint8_t irql) { (void)k; (void)f; (void)va; (void)a; (void)n; (void)irql; }

/* 64 KiB of guest memory: the KPCR, a stack for the DPCs, a timer, its DPC */
enum { MEM = 0x10000, KPCR = 0x1000, TOP = 0x8000, TIMER = 0x2000, DPC = 0x2100, ROUTINE = 0x3000 };
static uint8_t g_mem[MEM];
static uint32_t g_pte[MEM / NC_PAGE];
static NcVm g_vm;
static NcKernel g_k;

NcThread *nc_ps_kernel_thread(NcKernel *k, uint32_t stack, int prio) { (void)stack; (void)prio; return &k->threads[1]; }

static int g_fail;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                                       \
            g_fail++;                                                                                                  \
        }                                                                                                              \
    } while (0)

static uint64_t call(const char *name, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    const uint32_t a[4] = {a0, a1, a2, a3};
    for (unsigned i = 0; i < g_nimpl; i++) {
        if (!strcmp(g_impl[i].name, name)) {
            return g_impl[i].fn(&g_k, NULL, a);
        }
    }
    printf("no %s\n", name);
    g_fail++;
    return 0;
}

static uint8_t *irql(void) { return &g_mem[KPCR + 0x24]; }
static bool told(void) { return g_mem[KPCR + NC_KPCR_DPC_PENDING] != 0; }  /* what KfLowerIrql's guest code reads */

/* The look at the time every call into the kernel starts with (clock_tick) */
static void look(void)
{
    if (g_k.timer_due_ns && g_now >= g_k.timer_due_ns) {
        if (*irql() >= 2) {
            nc_timer_ran_out(&g_k);
        }
        bool fired;
        nc_timer_poll(&g_k, &fired);
    }
}

/* KfLowerIrql, which comes in only when told to; the scheduler after it */
static void lower(uint8_t to)
{
    *irql() = to;
    if (to < 2 && told()) {
        bool fired;
        nc_timer_poll(&g_k, &fired);
        nc_dpc_dispatch(&g_k);
    }
}

/* KeSetTimer(TIMER, ms from now, DPC) */
static uint64_t set(unsigned ms)
{
    const int64_t due = -(int64_t)ms * 10000;
    return call("KeSetTimer", TIMER, (uint32_t)due, (uint32_t)((uint64_t)due >> 32), DPC);
}

static void setup(void)
{
    nc_timer_end();
    memset(g_mem, 0, sizeof(g_mem));
    for (unsigned i = 0; i < MEM / NC_PAGE; i++) {
        g_pte[i] = (i * NC_PAGE) | NC_PTE_VALID;
    }
    memset(&g_vm, 0, sizeof(g_vm));
    g_vm.base = g_mem;
    g_vm.pte = g_pte;
    memset(&g_k, 0, sizeof(g_k));
    g_k.vm = &g_vm;
    g_k.kpcr_va = KPCR;
    g_k.current = &g_k.threads[0];
    g_k.threads[1].frame_top = TOP;     /* the DPCs' (nc_ps_kernel_thread) */
    g_lines = 0;
    g_nimpl = 0;
    nc_timer_register(&g_k);
    nc_vm_wr32(&g_vm, DPC + 0x0C, ROUTINE);
    call("KeInitializeTimerEx", TIMER, 0, 0, 0);
}

/* A title ends a timer whose DPC sets it again, as Halo 2 its voice chat:
 * the IRQL raised, the timer cancelled, the IRQL lowered. Due already, the
 * timer goes with the rest: its DPC doesn't run any more. */
static void test_cancel_raised(void)
{
    setup();
    set(20);
    CHECK(told() == false);
    *irql() = 2;
    g_now += 21000000;                  /* due, the clock not here yet */
    look();
    CHECK(!nc_dpc_pending());
    CHECK(call("KeCancelTimer", TIMER, 0, 0, 0) == 1);
    CHECK(told());                      /* something ran out: the drop looks */
    lower(0);
    CHECK(!g_k.in_dpc && !nc_dpc_pending() && !told() && !g_k.timer_due_ns);
}

/* Left alone, it comes as the IRQL drops, once */
static void test_due_raised(void)
{
    setup();
    set(20);
    *irql() = 2;
    g_now += 25000000;
    look();
    look();
    CHECK(!nc_dpc_pending() && nc_dpc_waiting() && told());
    CHECK(nc_vm_rd32(&g_vm, TIMER + 4) == 0);   /* not signaled yet either */
    lower(0);
    CHECK(nc_vm_rd32(&g_vm, TIMER + 4) == 1);
    CHECK(g_k.in_dpc && !told() && *irql() == 2);
    look();
    CHECK(!nc_dpc_pending());
    nc_dpc_return(&g_k);
    CHECK(!g_k.in_dpc && *irql() == 0 && !g_k.timer_due_ns);
}

/* At PASSIVE_LEVEL it comes with the first look, and its DPC may set it
 * again before anything of the title's runs */
static void test_due_passive(void)
{
    setup();
    set(20);
    look();
    CHECK(!nc_dpc_pending());
    g_now += 20000000;
    look();
    CHECK(nc_dpc_pending() && told());
    nc_dpc_dispatch(&g_k);
    CHECK(g_k.in_dpc && !told());
    CHECK(set(20) == 0);
    nc_dpc_return(&g_k);
    CHECK(call("KeCancelTimer", TIMER, 0, 0, 0) == 1);
    g_now += 40000000;
    look();
    CHECK(!nc_dpc_pending());
}

/* A DPC itself runs at DISPATCH_LEVEL, and a device that asks again at once
 * keeps the CPU: timers wait for them, not for good (Dead or Alive 3's
 * sound). For the title's own raised IRQL they do. */
static void test_not_for_good(void)
{
    setup();
    set(1);
    g_now += 2000000;
    g_lines = 1;
    look();
    CHECK(!nc_dpc_pending());           /* the interrupt first */
    g_k.runs += 64;
    look();
    CHECK(nc_dpc_pending());
    setup();
    set(1);
    g_now += 2000000;
    *irql() = 2;
    g_k.runs += 64;
    look();
    CHECK(!nc_dpc_pending());
}

int main(void)
{
    test_cancel_raised();
    test_due_raised();
    test_due_passive();
    test_not_for_good();
    printf(g_fail ? "timers: %d FAILED\n" : "timers: all right\n", g_fail);
    return g_fail != 0;
}
