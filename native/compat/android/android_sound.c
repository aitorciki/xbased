/*
 * xbased — Android: a sound on a device the user chose (android_sound.h),
 * through AAudio. SDL's own streams go to the system's default, whichever it
 * is, and stay SDL's.
 *
 * AAudio's callback takes what it plays from the SDL_AudioStream (or gives
 * it what it records) itself. An app in the background is silent, as SDL's
 * devices are: its streams wait until it's back.
 */
#include "native/compat/android/android_sound.h"

#include <SDL3/SDL.h>
#include <aaudio/AAudio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Out {
    struct Out *next;
    SDL_AudioStream *st;
    AAudioStream *aa;
    bool rec;
    int frame_bytes;
    SDL_AtomicInt paused, inside, lost;
    void (*broke)(void);
} Out;

static SDL_SpinLock g_lock;
static Out *g_all;

static aaudio_data_callback_result_t on_data(AAudioStream *aa, void *user, void *data, int32_t frames)
{
    (void)aa;
    Out *o = user;
    const int bytes = frames * o->frame_bytes;
    int got = 0;
    SDL_SetAtomicInt(&o->inside, 1);
    if (!SDL_GetAtomicInt(&o->paused)) {
        if (o->rec) {
            SDL_PutAudioStreamData(o->st, data, bytes);
        } else {
            got = SDL_GetAudioStreamData(o->st, data, bytes);
            got = got < 0 ? 0 : got;
        }
    }
    SDL_SetAtomicInt(&o->inside, 0);
    if (!o->rec) {
        memset((char *)data + got, 0, (size_t)(bytes - got));
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void on_error(AAudioStream *aa, void *user, aaudio_result_t error)
{
    (void)aa;
    (void)error;
    Out *o = user;
    SDL_SetAtomicInt(&o->lost, 1);      /* (it can't be closed from here) */
    o->broke();
}

/* the app behind another: its streams wait, and start again as it returns */
static bool SDLCALL on_event(void *user, SDL_Event *e)
{
    (void)user;
    if (e->type != SDL_EVENT_DID_ENTER_BACKGROUND && e->type != SDL_EVENT_WILL_ENTER_FOREGROUND) {
        return true;
    }
    void (*broke)(void) = NULL;
    SDL_LockSpinlock(&g_lock);
    for (Out *o = g_all; o; o = o->next) {
        if (e->type == SDL_EVENT_DID_ENTER_BACKGROUND) {
            o->rec ? AAudioStream_requestStop(o->aa) : AAudioStream_requestPause(o->aa);
        } else if (AAudioStream_requestStart(o->aa) != AAUDIO_OK) {
            SDL_SetAtomicInt(&o->lost, 1);  /* (the system closes those of an app left behind for long) */
            broke = o->broke;
        }
    }
    SDL_UnlockSpinlock(&g_lock);
    if (broke) {
        broke();
    }
    return true;
}

static void SDLCALL on_permission(void *user, const char *permission, bool granted)
{
    (void)permission;
    SDL_SetAtomicInt((SDL_AtomicInt *)user, granted ? 1 : -1);
}

/* the user asked for the microphone the first time, as SDL does */
static bool may_record(void)
{
    static SDL_AtomicInt answer;
    SDL_SetAtomicInt(&answer, 0);
    if (!SDL_RequestAndroidPermission("android.permission.RECORD_AUDIO", on_permission, &answer)) {
        return false;
    }
    while (!SDL_GetAtomicInt(&answer)) {
        SDL_Delay(10);
    }
    return SDL_GetAtomicInt(&answer) > 0;
}

SDL_AudioStream *nc_android_sound_open(unsigned id, bool rec, const SDL_AudioSpec *spec, int frames,
                                       SDL_AudioStreamCallback cb, void *user, void (*broke)(void))
{
    static SDL_AtomicInt watched;
    if (SDL_CompareAndSwapAtomicInt(&watched, 0, 1)) {
        SDL_AddEventWatch(on_event, NULL);
    }
    if (rec && !may_record()) {
        SDL_SetError("no permission for the microphone");
        return NULL;
    }
    AAudioStreamBuilder *b = NULL;
    Out *o = calloc(1, sizeof(*o));
    if (!o || AAudio_createStreamBuilder(&b) != AAUDIO_OK) {
        free(o);
        SDL_SetError("no AAudio");
        return NULL;
    }
    o->rec = rec;
    o->broke = broke;
    SDL_SetAtomicInt(&o->paused, 1);
    frames = frames > 0 ? frames : spec->freq / 50;     /* 20 ms, SDL's */
    AAudioStreamBuilder_setDeviceId(b, (int32_t)id);
    AAudioStreamBuilder_setDirection(b, rec ? AAUDIO_DIRECTION_INPUT : AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setFormat(b, spec->format == SDL_AUDIO_F32 ? AAUDIO_FORMAT_PCM_FLOAT : AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setSampleRate(b, spec->freq);
    AAudioStreamBuilder_setChannelCount(b, spec->channels);
    AAudioStreamBuilder_setBufferCapacityInFrames(b, 2 * frames);
    AAudioStreamBuilder_setFramesPerDataCallback(b, frames);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setDataCallback(b, on_data, o);
    AAudioStreamBuilder_setErrorCallback(b, on_error, o);
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &o->aa);
    AAudioStreamBuilder_delete(b);
    if (r == AAUDIO_OK) {
        /* what it gave: the stream converts */
        const SDL_AudioSpec dev = {
            AAudioStream_getFormat(o->aa) == AAUDIO_FORMAT_PCM_FLOAT ? SDL_AUDIO_F32 : SDL_AUDIO_S16,
            AAudioStream_getChannelCount(o->aa), AAudioStream_getSampleRate(o->aa)};
        o->frame_bytes = SDL_AUDIO_FRAMESIZE(dev);
        o->st = rec ? SDL_CreateAudioStream(&dev, spec) : SDL_CreateAudioStream(spec, &dev);
        if (!rec) {
            const int burst = AAudioStream_getFramesPerBurst(o->aa);
            AAudioStream_setBufferSizeInFrames(o->aa, 2 * (burst > frames ? burst : frames));
        }
        if (o->st && cb) {
            rec ? SDL_SetAudioStreamPutCallback(o->st, cb, user) : SDL_SetAudioStreamGetCallback(o->st, cb, user);
        }
        r = o->st ? AAudioStream_requestStart(o->aa) : AAUDIO_ERROR_NO_MEMORY;
    }
    if (r != AAUDIO_OK) {
        if (o->aa) {
            AAudioStream_close(o->aa);
        }
        SDL_DestroyAudioStream(o->st);
        free(o);
        SDL_SetError("AAudio: %s", AAudio_convertResultToText(r));
        return NULL;
    }
    SDL_LockSpinlock(&g_lock);
    o->next = g_all;
    g_all = o;
    SDL_UnlockSpinlock(&g_lock);
    return o->st;
}

static Out *find(SDL_AudioStream *st, bool unlink)
{
    SDL_LockSpinlock(&g_lock);
    Out **p = &g_all;
    while (*p && (*p)->st != st) {
        p = &(*p)->next;
    }
    Out *o = *p;
    if (o && unlink) {
        *p = o->next;
    }
    SDL_UnlockSpinlock(&g_lock);
    return o;
}

/* no more of its user's sound asked for or given, and none under way */
static void quiet(Out *o)
{
    SDL_SetAtomicInt(&o->paused, 1);
    while (SDL_GetAtomicInt(&o->inside)) {
        SDL_DelayNS(50000);
    }
}

bool nc_android_sound_pause(SDL_AudioStream *st, bool on)
{
    Out *o = find(st, false);
    if (!o) {
        return false;
    }
    if (on) {
        quiet(o);
    } else {
        SDL_SetAtomicInt(&o->paused, 0);
    }
    return true;
}

bool nc_android_sound_close(SDL_AudioStream *st)
{
    Out *o = find(st, true);
    if (!o) {
        return false;
    }
    quiet(o);
    AAudioStream_requestStop(o->aa);
    AAudioStream_close(o->aa);
    SDL_DestroyAudioStream(o->st);
    /* (before Android 12 a last callback may come with the close: it finds
     * this one paused, there until the next one's closed) */
    static Out *spent;
    SDL_LockSpinlock(&g_lock);
    Out *before = spent;
    spent = o;
    SDL_UnlockSpinlock(&g_lock);
    free(before);
    return true;
}

bool nc_android_sound_lost(SDL_AudioStream *st)
{
    const Out *o = st ? find(st, false) : NULL;
    return o && SDL_GetAtomicInt((SDL_AtomicInt *)&o->lost) != 0;
}
