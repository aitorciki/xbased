/*
 * xbased — Android's chosen sound devices (android_sound.c), which SDL can't
 * open: it has the system's default alone.
 */
#ifndef NC_ANDROID_SOUND_H
#define NC_ANDROID_SOUND_H

#ifdef __ANDROID__
#include <SDL3/SDL_audio.h>
#include <stdbool.h>

/* A stream on the device id (AudioDeviceInfo's), paused, to and from which
 * its user takes and gives sound as SDL_OpenAudioDeviceStream's. broke: told
 * when the device leaves it (on a thread of AAudio's). NULL, SDL_GetError
 * why, when it can't be opened. */
SDL_AudioStream *nc_android_sound_open(unsigned id, bool rec, const SDL_AudioSpec *spec, int frames,
                                       SDL_AudioStreamCallback cb, void *user, void (*broke)(void));
/* False for a stream that isn't one of these. Paused, no callback of its
 * comes once this is back; closed, it's gone with its device's. */
bool nc_android_sound_pause(SDL_AudioStream *st, bool on);
bool nc_android_sound_close(SDL_AudioStream *st);
/* one of these whose device left it */
bool nc_android_sound_lost(SDL_AudioStream *st);
#endif

#endif
