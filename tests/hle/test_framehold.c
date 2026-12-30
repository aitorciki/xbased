/*
 * xbased HLE GPU — whether a title's thread waits for a flip before its next
 * frame (hw/xbox/hle/pb/framehold.h): a title, its GPU and the display played
 * in small steps, with the holds and without.
 */
#include "hle_test.h"

#include "hw/xbox/hle/pb/framehold.h"

#include <stdbool.h>
#include <string.h>

#define US 1000ll
#define MS 1000000ll
#define VBLANK 16683000ll
#define HOLD_MAX (50 * MS)              /* the kernel's (ke.c) */
#define HOLD_LONGEST (250 * MS)

/* When a flip comes: at the vblank the frame is due at; the same, or in the
 * frame's trap when it is late by then; always there, xbased's slots pacing
 * it (pbmode.c pace_flip). */
enum { AT_VBLANKS, OR_AT_ONCE, AT_ONCE };

typedef struct Title {
    int interval;                       /* steps of the pace from a flip to the next */
    int buffers;                        /* back buffers and the front one */
    int room;                           /* frames its push buffer holds (0: not a whole one, */
    int fits;                           /* ... but for one in so many) */
    int64_t cpu, gpu;                   /* what a frame takes them (gpu: the decoder) */
    int flip;                           /* AT_VBLANKS... */
    bool whole;                         /* a frame is pushed at its end (else as it's made) */
    bool waits;                         /* after its swap, for the next vblank */
    bool sets;                          /* its interval by the time between its frames */
    bool flips;                         /* its thread does its part of the flips: none while it's held */
    bool lifted;                        /* the frame rate limit lifted, a frame's vblank coming as it's ready, */
    int64_t limit;                      /* ... no sooner after the last than this (0: Unlocked) */
} Title;

typedef struct Play {
    Title g;
    bool on;                            /* with the holds */
    int64_t dt, t, vblank_at, idle, all, left, from, begun, flip_at, slot;
    uint64_t vblanks, seen, flip_vblank;
    uint32_t ends, swapped, flips, taken, held_at;
    enum { WORK, HOLD, BLANK, QUEUE } cpu;
    enum { NONE, DRAWS, PACED } gpu;
    int64_t gpu_all, gpu_left, swapped_at[64], begun_at[64];
    int64_t cpu_hitch, gpu_hitch;       /* added to the next frame's */
    bool before;                        /* its flips show the frame before (one came in a trap) */
    unsigned seed;
    int quicker;
    HleFrameHold h;
    /* since measure() */
    int64_t behind;                     /* from the frames' begins to their flips */
    unsigned frames, late, uneven, held, said[HLE_FHOLD_STOPS + 1];
} Play;

static int64_t jitter(Play *p, int64_t v)
{
    p->seed = p->seed * 1103515245u + 12345u;
    return v + v * ((int)((p->seed >> 16) % 2001) - 1000) / 10000;
}

static void measure(Play *p)
{
    p->frames = p->late = p->uneven = p->held = 0;
    p->behind = 0;
    memset(p->said, 0, sizeof(p->said));
}

static void said(Play *p)
{
    p->said[p->h.said]++;
    p->h.said = 0;
}

static int64_t pace(const Play *p)
{
    return p->g.lifted ? p->g.limit : VBLANK;
}

static void begin(Play *p)
{
    const int64_t d = p->t - p->begun, own = p->g.interval * pace(p);
    if (p->begun) {
        p->uneven += d < own - 3 * MS || d > own + 3 * MS;
        if (p->g.sets) {                /* up with a frame that took longer, down with several that didn't */
            const int n = (int)((d + VBLANK / 2) / VBLANK);
            if (n > p->g.interval) {
                p->g.interval = n > 4 ? 4 : n;
                p->quicker = 0;
            } else if (n < p->g.interval && ++p->quicker > 8) {
                p->g.interval--;
                p->quicker = 0;
            }
        }
    }
    p->begun = p->begun_at[(p->ends + 1) % 64] = p->t;
    p->cpu = WORK;
    p->all = p->left = jitter(p, p->g.cpu) + p->cpu_hitch;
    p->cpu_hitch = 0;
}

/* The rest of the frame, half made, has no room in the push buffer yet. */
static bool stopped(const Play *p)
{
    const uint32_t undrawn = p->ends - p->swapped;
    if (p->cpu != WORK || p->left > p->all / 2) {
        return false;
    }
    if (p->g.room) {
        return undrawn >= (uint32_t)p->g.room;
    }
    return (undrawn || (p->gpu == NONE && !p->g.whole)) && !(p->g.fits && p->ends % (unsigned)p->g.fits == 0);
}

static void go_on(Play *p)
{
    if (p->ends - p->swapped >= 3) {
        p->cpu = QUEUE;                 /* D3D's most */
    } else if (p->g.waits) {
        p->cpu = BLANK;
        p->seen = p->vblanks;
    } else {
        begin(p);
    }
}

static void end(Play *p)
{
    p->ends++;
    p->all = 0;
    const bool hold = hle_framehold_ended(&p->h, p->ends, (int)(p->ends - p->taken), p->t, p->idle);
    said(p);
    if (hold && p->on) {
        p->cpu = HOLD;
        p->held_at = p->flips;
        p->from = p->t;
        p->held++;
    } else {
        go_on(p);
    }
}

static void flip(Play *p, bool in_trap)
{
    const uint32_t was = p->taken;
    p->flips++;
    p->before = p->before || in_trap;
    p->taken = !p->before ? p->flips : p->flips - 1 > was ? p->flips - 1 : was;
    p->frames++;
    p->late += p->t - p->flip_at > p->g.interval * pace(p) + 4 * MS;
    p->behind += p->t - p->begun_at[p->taken % 64];
    p->flip_vblank = p->vblanks;
    p->flip_at = p->t;
    if (p->taken != was) {
        const HleFrameShown s = {
            .frame = p->taken,
            .before = p->taken != p->flips,
            .buffers = p->g.buffers > 2,
            .from = p->g.flip == AT_ONCE ? p->slot : 0,
            .drawn = in_trap ? p->t : p->swapped_at[p->flips % 64],
            .now = p->t,
            .step = pace(p),
        };
        hle_framehold_shown(&p->h, &s);
    }
    hle_framehold_flipped(&p->h, p->t, p->idle, p->cpu != WORK || stopped(p));
    said(p);
}

static bool due(const Play *p)
{
    return p->g.lifted ? p->t - p->flip_at >= p->g.interval * p->g.limit
                       : p->vblanks - p->flip_vblank >= (uint64_t)p->g.interval;
}

static void swapped(Play *p)
{
    p->gpu = NONE;
    p->swapped_at[++p->swapped % 64] = p->t;
}

/* The decoder reaches the end of its frame: the trap, then the swap. */
static void drawn(Play *p)
{
    const int64_t every = pace(p);
    if (p->g.flip == AT_ONCE) {
        if (p->flips == p->swapped) {
            flip(p, true);
        }
        const int64_t next = p->slot + p->g.interval * every;
        p->slot = next > p->t - every / 8 ? next : p->t;
        if (p->slot > p->t + p->g.interval * every / 8) {
            p->gpu = PACED;
            return;
        }
    } else if (p->g.flip == OR_AT_ONCE && p->flips == p->swapped && due(p)) {
        flip(p, true);
    }
    swapped(p);
}

static void gpu(Play *p)
{
    if (p->gpu == PACED && p->t >= p->slot) {
        swapped(p);
    }
    const bool whole = p->ends != p->swapped;
    if (p->gpu == NONE && (whole || (!p->g.whole && p->cpu == WORK && p->all)) &&
        p->flips + (uint32_t)p->g.buffers - 2u >= p->swapped) {
        p->gpu = DRAWS;
        p->gpu_all = p->gpu_left = jitter(p, p->g.gpu) + p->gpu_hitch;
        p->gpu_hitch = 0;
    }
    if (p->gpu != DRAWS) {
        return;
    }
    /* (a frame still being made: no further than it) */
    const int64_t made = whole ? p->gpu_all : p->all ? (p->all - p->left) * p->gpu_all / p->all : 0;
    if (p->gpu_left > 0 && p->gpu_all - p->gpu_left <= made) {
        p->gpu_left -= p->dt;
    }
    if (p->gpu_left <= 0 && whole) {
        drawn(p);
    }
}

static void cpu(Play *p)
{
    p->idle += p->cpu != WORK || stopped(p) ? p->dt : 0;
    switch (p->cpu) {
    case WORK:
        if (!stopped(p) && (p->left -= p->dt) <= 0) {
            end(p);
        }
        break;
    case HOLD: {
        const bool came = p->flips != p->held_at, coming = p->gpu != NONE && p->swapped == p->flips;
        if (came || (p->t - p->from >= HOLD_MAX && (!coming || p->t - p->from >= HOLD_LONGEST))) {
            hle_framehold_over(&p->h, p->t, came || coming);
            said(p);
            go_on(p);
        }
        break;
    }
    case QUEUE:
        if (p->ends - p->swapped < 3) {
            go_on(p);
        }
        break;
    case BLANK:
        if (p->vblanks != p->seen) {
            begin(p);
        }
        break;
    }
}

static void play(Play *p, int64_t len)
{
    for (const int64_t to = p->t + len; p->t < to; p->t += p->dt) {
        bool now = p->g.lifted;
        if (p->t >= p->vblank_at) {
            p->vblank_at += VBLANK;
            p->vblanks++;
            now = true;
        }
        if (now && p->g.flip != AT_ONCE && p->swapped != p->flips && due(p) && !(p->g.flips && p->cpu == HOLD)) {
            flip(p, false);
        }
        gpu(p);
        cpu(p);
    }
}

static void start(Play *p, Title g, bool on, int64_t dt)
{
    memset(p, 0, sizeof(*p));
    p->g = g;
    p->on = on;
    p->seed = 1;
    p->dt = p->t = dt;
    p->vblank_at = VBLANK;
    begin(p);
    play(p, 3000 * MS);
    measure(p);
}

static Title title(int interval, int cpu, int gpu)
{
    return (Title){.interval = interval, .buffers = 3, .room = 3, .cpu = interval * VBLANK * cpu / 100,
                   .gpu = interval * VBLANK * gpu / 100, .whole = true};
}

static Play a, b;                       /* without the holds, with them */

static void both(Title g, int64_t len, int64_t dt)
{
    start(&a, g, false, dt);
    play(&a, len);
    start(&b, g, true, dt);
    play(&b, len);
}

/* a quick CPU: every frame begun at a flip, as evenly as they are shown */
static void quick(void)
{
    for (int interval = 1; interval <= 2; interval++) {
        for (int cpu = 5; cpu <= 40; cpu += 5) {
            start(&b, title(interval, cpu, 50), true, 50 * US);
            play(&b, 5000 * MS);
            HT_EQ_INT(b.late, 0);
            HT_CHECK(b.uneven <= 1);
            HT_CHECK(b.held + 1 >= b.frames);
        }
    }
}

/* a CPU that takes more than half, with three to show */
static void deep(void)
{
    for (int whole = 0; whole <= 1; whole++) {
        for (int cpu = 50; cpu <= 60; cpu += 5) {
            Title g = title(2, cpu, 80);
            g.buffers = 2;
            g.whole = whole;
            both(g, 5000 * MS, 50 * US);
            HT_CHECK(a.uneven > 20);
            HT_EQ_INT(b.late, 0);
            HT_CHECK(b.uneven <= 1);
            HT_CHECK(b.held + 1 >= b.frames);
        }
    }
}

/* flips in the traps, each showing the frame before: held with two not shown,
 * the decoder follows the CPU. As near to the pad as it gets while both fit
 * between two flips, with a frame more to show when they don't */
static void one_behind_the_other(void)
{
    for (int cpu = 15; cpu <= 40; cpu += 5) {
        for (int gpu = 20; gpu <= 95; gpu += 5) {
            Title g = title(1, cpu, gpu);
            g.flip = AT_ONCE;
            for (int on = 0; on <= 1; on++) {
                Play *p = on ? &b : &a;
                start(p, g, on, 50 * US);
                p->cpu_hitch = 60 * MS;         /* (few to show after it) */
                play(p, 6000 * MS);
            }
            HT_CHECK(b.frames + 6 >= a.frames);
            HT_CHECK(b.behind / b.frames <= a.behind / a.frames + MS);
            if (cpu + gpu <= 70) {
                HT_CHECK(b.held + 10 >= b.frames);
                HT_EQ_INT(b.said[HLE_FHOLD_TIGHT], 0);
            }
        }
    }
}

/* the GPU at its limit, just in time or just not: no holds, the pictures come
 * as without any; held again once it has time to spare */
static void at_its_limit(void)
{
    for (int n = 0; n < 2 * 2 * 4; n++) {
        const int interval = 1 + n % 2, gpu = 98 + n / 4 * 2;
        for (int on = 0; on <= 1; on++) {
            Play *p = on ? &b : &a;
            Title g = title(interval, 30, 50);
            g.flip = n & 2 ? AT_ONCE : OR_AT_ONCE;
            g.buffers = 2;
            start(p, g, on, 50 * US);
            play(p, 1000 * MS);
            HT_CHECK(!on || p->held + 1 >= p->frames);
            p->g.gpu = interval * VBLANK * gpu / 100;
            play(p, 1000 * MS);
            measure(p);
            play(p, 10000 * MS);
        }
        HT_CHECK(b.held * 10 <= b.frames);
        HT_EQ_INT(b.frames, a.frames);
        HT_CHECK(b.late <= a.late + 1);
        HT_CHECK(b.uneven <= a.uneven + 1);
        b.g.gpu = interval * VBLANK / 2;
        play(&b, 40000 * MS);           /* (its longest rest here) */
        measure(&b);
        play(&b, 3000 * MS);
        HT_CHECK(b.held + 1 >= b.frames);
    }
}

/* no pace to keep: no holds, the CPU and the decoder side by side. Burnout 3
 * unlocked: 1 ms of work a frame and 2 for the decoder; held, 337 of 479 fps */
static void unlocked(void)
{
    for (int flips = AT_VBLANKS; flips <= AT_ONCE; flips++) {
        Title g = title(1, 0, 0);
        g.cpu = 950 * US;
        g.gpu = 2050 * US;
        g.flip = flips;
        g.lifted = true;
        both(g, 3000 * MS, 10 * US);
        HT_EQ_INT(b.held, 0);
        HT_EQ_INT(b.frames, a.frames);
        HT_CHECK(b.frames > 1400);
        /* a limit it can't reach by far, one it can */
        g.limit = VBLANK / 2;
        both(g, 3000 * MS, 50 * US);
        HT_CHECK(b.held + 8 >= b.frames);
        HT_CHECK(b.frames + 4 >= a.frames);
    }
}

/* a hold costs the display nothing, whatever the CPU and the GPU take, however
 * the flips come, and whether the title waits for the vblank by itself */
static void cost(void)
{
    unsigned cases = 0, fewer = 0, in_time = 0, held = 0;
    for (int n = 0; n < 2 * 2 * 3 * 2 * 2 * 3; n++) {
        for (int cpu = 10; cpu <= 115; cpu += 15) {
            for (int gpu = 10; gpu <= 130; gpu += 20) {
                Title g = title(1 + n % 2, cpu, gpu);
                g.buffers = 2 + n / 2 % 2;
                g.room = n / 4 % 3 ? 1 + n / 4 % 3 : 0;
                g.fits = 4;
                g.waits = n / 12 % 2;
                g.whole = n / 24 % 2;
                g.flip = n / 48;
                both(g, 4000 * MS, 100 * US);
                cases++;
                held += b.held > b.frames / 2;
                if (b.frames + 6 < a.frames) {
                    fewer++;
                    in_time += cpu <= 80 && gpu <= 80;
                }
            }
        }
    }
    printf("%u titles, %u held, %u slower so, %u of them in time without\n", cases, held, fewer, in_time);
    HT_CHECK(held > cases / 10);
    HT_CHECK(fewer <= cases / 500);
    HT_EQ_INT(in_time, 0);
}

/* frames that fill the push buffer, all but one in some, and one back buffer:
 * that one followed by the next at once, that one by none for two flips */
static void stops(void)
{
    for (int interval = 1; interval <= 2; interval++) {
        for (int fits = 3; fits <= 6; fits++) {
            Title g = title(interval, 14, 8);
            g.buffers = 2;
            g.room = 0;
            g.fits = fits;
            g.whole = false;
            both(g, 5000 * MS, 50 * US);
            HT_CHECK(a.uneven > 40);
            HT_CHECK(b.uneven <= 2);
            HT_CHECK(b.h.in);
            HT_CHECK(b.frames + 1 >= a.frames);
        }
    }
}

/* a frame that took long, on the CPU or the GPU: held after it as before */
static void hitches(void)
{
    static const int k_ms[] = {20, 40, 60, 150, 240, 480};
    for (int interval = 1; interval <= 2; interval++) {
        for (unsigned i = 0; i < 4 * sizeof(k_ms) / sizeof(k_ms[0]); i++) {
            for (int on = 0; on <= 1; on++) {
                Play *p = on ? &b : &a;
                Title g = title(interval, 25, 40);
                g.flip = i / 6 % 2 ? OR_AT_ONCE : AT_VBLANKS;
                start(p, g, on, 50 * US);
                for (int n = 0; n < 5; n++) {
                    *(i / 12 ? &p->gpu_hitch : &p->cpu_hitch) = k_ms[i % 6] * MS;
                    play(p, 1500 * MS);
                }
            }
            HT_CHECK(b.h.in && !b.h.off);
            HT_CHECK(b.held * 10 >= b.frames * 9);
            HT_CHECK(b.uneven <= a.uneven + 1);
            HT_CHECK(b.frames + 15 >= a.frames);
        }
    }
}

/* two holds in a row with no flip, the GPU at work: not the title's doing */
static void late_twice(void)
{
    start(&b, title(2, 25, 40), true, 50 * US);
    for (int n = 0; n < 4; n++) {
        b.gpu_hitch = 120 * MS;
        play(&b, 60 * MS);
        b.gpu_hitch = 120 * MS;
        play(&b, 1500 * MS);
    }
    HT_CHECK(!b.h.off);
    HT_EQ_INT(b.said[HLE_FHOLD_STOPS], 0);
    HT_CHECK(b.held * 10 >= b.frames * 9);
}

/* a menu at 60 fps, its game at 30, and the menu again */
static void scenes(void)
{
    start(&b, title(1, 10, 20), true, 50 * US);
    play(&b, 3000 * MS);
    HT_CHECK(b.held + 1 >= b.frames);
    b.g = title(2, 25, 40);
    measure(&b);
    play(&b, 5000 * MS);
    HT_CHECK(b.h.in && !b.h.off);
    HT_EQ_INT(b.h.own, 2);
    HT_CHECK(b.held + 10 >= b.frames);
    HT_CHECK(b.uneven <= 3);
    b.g = title(1, 10, 20);
    measure(&b);
    play(&b, 5000 * MS);
    HT_EQ_INT(b.h.own, 1);
    HT_CHECK(b.held + 10 >= b.frames);
    HT_CHECK(b.uneven <= 3);
}

/* a title that sets its interval by the time between its frames, and waits
 * for the vblank by itself: held, it never saw room to go back (#407) */
static void own_interval(void)
{
    for (int cpu = 10; cpu <= 70; cpu += 10) {
        for (int on = 0; on <= 1; on++) {
            Play *p = on ? &b : &a;
            Title g = title(1, 5, 10);
            g.waits = g.sets = true;
            start(p, g, on, 50 * US);
            p->g.interval = 2;          /* a loading screen's, 30 fps */
            play(p, 2000 * MS);
            p->g.cpu = VBLANK * cpu / 100;
            p->g.gpu = VBLANK / 2;
            p->cpu_hitch = 60 * MS;
            play(p, 2000 * MS);
            measure(p);
            play(p, 8000 * MS);
        }
        HT_CHECK(b.g.interval <= a.g.interval);
        HT_CHECK(b.frames + 8 >= a.frames);
        HT_CHECK(b.held <= 20);
    }
}

/* its flips wait for the held thread: no more after two */
static void its_own_flips(void)
{
    Title g = title(1, 20, 30);
    g.flips = true;
    start(&b, g, true, 50 * US);
    HT_CHECK(b.h.off);
    play(&b, 3000 * MS);
    HT_EQ_INT(b.held, 0);
    HT_CHECK(b.frames >= 170);
}

/* the frame counts' own rules, by hand: another pace learnt anew, one that
 * moves by millionths the same, and none in fast forward */
static void paces(void)
{
    HleFrameHold h;
    int64_t t = 1000 * MS, step = VBLANK, idle = 0;
    uint32_t n = 1;
    hle_framehold_reset(&h);
    bool hold = false;
    for (int part = 0; part < 3; part++) {
        for (int i = 0; i < 40; i++, n++) {
            t += step;
            idle += step - 2 * MS;      /* (2 ms of work a frame) */
            const int64_t is = part == 1 ? 0 : step + (i & 1 ? 900 : -900);
            hle_framehold_shown(&h, &(HleFrameShown){.frame = n - 1, .drawn = t - 5 * MS, .now = t, .step = is});
            hle_framehold_flipped(&h, t, idle, true);
            hold = hle_framehold_ended(&h, n + 1, 2, t + 2 * MS, idle);
            HT_CHECK(hold == (part != 1 && i >= 2 * HLE_FHOLD_ROW - 1));
        }
        step = part == 1 ? VBLANK / 2 : step;       /* (Up to 120 after it) */
    }
    HT_CHECK(hold && h.own == 1);
    /* frames none of which waits to be shown: nothing to wait for */
    HT_CHECK(!hle_framehold_ended(&h, n + 1, 1, t + 5 * MS, idle));
    /* counts that make no sense */
    HT_CHECK(!hle_framehold_ended(&h, n + 2, 7, t + 9 * MS, idle));
}

int main(void)
{
    HT_RUN(quick);
    HT_RUN(deep);
    HT_RUN(one_behind_the_other);
    HT_RUN(at_its_limit);
    HT_RUN(unlocked);
    HT_RUN(cost);
    HT_RUN(stops);
    HT_RUN(hitches);
    HT_RUN(late_twice);
    HT_RUN(scenes);
    HT_RUN(own_interval);
    HT_RUN(its_own_flips);
    HT_RUN(paces);
    HT_DONE();
}
