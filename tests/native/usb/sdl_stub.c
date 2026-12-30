/*
 * usb_test: the audio calls dev/communicator.c makes (SDL's and
 * dev/sounddev.c's), without them: no device opens, so the headset stays
 * silent (the test drives its USB side).
 */
#include "native/dev/sounddev.h"

#include <SDL3/SDL.h>
#include <stdlib.h>

bool nc_sound_up(void)
{
    return false;
}

bool nc_sound_open(NcSound *s, int what, const SDL_AudioSpec *spec, int frames, SDL_AudioStreamCallback cb, void *user)
{
    (void)s, (void)what, (void)spec, (void)frames, (void)cb, (void)user;
    return false;
}

void nc_sound_close(NcSound *s)
{
    (void)s;
}

void nc_sound_pause(NcSound *s, bool on)
{
    (void)s, (void)on;
}

SDL_AudioStream *nc_sound_hold(NcSound *s)
{
    return s->st;
}

void nc_sound_release(void)
{
}

void nc_sound_about(NcSound *s, char *buf, size_t n)
{
    (void)s, (void)buf, (void)n;
}

bool SDL_SetAudioStreamGain(SDL_AudioStream *stream, float gain)
{
    (void)stream, (void)gain;
    return false;
}

int SDL_SetAtomicInt(SDL_AtomicInt *a, int v)
{
    const int was = a->value;
    a->value = v;
    return was;
}

int SDL_GetAtomicInt(SDL_AtomicInt *a)
{
    return a->value;
}

const char *SDL_GetError(void)
{
    return "no SDL in usb_test";
}

SDL_AudioStream *SDL_CreateAudioStream(const SDL_AudioSpec *src_spec, const SDL_AudioSpec *dst_spec)
{
    (void)src_spec, (void)dst_spec;
    return NULL;
}

bool SDL_ClearAudioStream(SDL_AudioStream *stream)
{
    (void)stream;
    return false;
}

int SDL_GetAudioStreamAvailable(SDL_AudioStream *stream)
{
    (void)stream;
    return 0;
}

int SDL_GetAudioStreamData(SDL_AudioStream *stream, void *buf, int len)
{
    (void)stream, (void)buf, (void)len;
    return 0;
}

int SDL_GetAudioStreamQueued(SDL_AudioStream *stream)
{
    (void)stream;
    return 0;
}

bool SDL_LoadWAV(const char *path, SDL_AudioSpec *spec, Uint8 **audio_buf, Uint32 *audio_len)
{
    (void)path, (void)spec, (void)audio_buf, (void)audio_len;
    return false;
}

bool SDL_PutAudioStreamData(SDL_AudioStream *stream, const void *buf, int len)
{
    (void)stream, (void)buf, (void)len;
    return false;
}

bool SDL_SetAudioStreamFormat(SDL_AudioStream *stream, const SDL_AudioSpec *src_spec,
                              const SDL_AudioSpec *dst_spec)
{
    (void)stream, (void)src_spec, (void)dst_spec;
    return false;
}

void SDL_DestroyAudioStream(SDL_AudioStream *stream)
{
    (void)stream;
}

void SDL_free(void *mem)
{
    free(mem);
}
