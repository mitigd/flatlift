/* Host SDL3 audio output for lifted Wine DirectSound (fl_audio host API). */
#define _GNU_SOURCE
#include "../win32.h"
#include <SDL3/SDL.h>
#include <pthread.h>
#include <string.h>

#define FL_AUDIO_SLOTS 8
typedef struct {
    int used;
    SDL_AudioStream *stream;
    uint32_t channels;
    uint32_t bytes_frame;
} FlAudio;
static FlAudio g_audio[FL_AUDIO_SLOTS];
static pthread_mutex_t g_audio_mutex = PTHREAD_MUTEX_INITIALIZER;

static FlAudio *audio_for(uint32_t handle) {
    return (handle >= 1 && handle <= FL_AUDIO_SLOTS && g_audio[handle - 1].used)
               ? &g_audio[handle - 1] : NULL;
}

static uint32_t api_open(Ctx *c) {
    (void)c;
    uint32_t rate = ARG(0), channels = ARG(1), flags = ARG(2);
    (void)flags;
    if (!rate) rate = 48000;
    if (!channels) channels = 2;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return 0;
    /* The stream converts to the device format; 1024 frames per device pull. */
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "1024");
    const SDL_AudioSpec spec = {SDL_AUDIO_F32, (int)channels, (int)rate};
    SDL_AudioStream *stream =
        SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!stream) return 0;
    pthread_mutex_lock(&g_audio_mutex);
    int slot = -1;
    for (int i = 0; i < FL_AUDIO_SLOTS; ++i) if (!g_audio[i].used) { slot = i; break; }
    if (slot < 0) { pthread_mutex_unlock(&g_audio_mutex); SDL_DestroyAudioStream(stream); return 0; }
    g_audio[slot].used = 1;
    g_audio[slot].stream = stream;
    g_audio[slot].channels = channels;
    g_audio[slot].bytes_frame = channels * 4u;
    pthread_mutex_unlock(&g_audio_mutex);
    SDL_ResumeAudioStreamDevice(stream);
    return (uint32_t)(slot + 1);
}

static uint32_t api_write(Ctx *c) {
    uint32_t handle = ARG(0), ptr = ARG(1), bytes = ARG(2);
    FlAudio *a = audio_for(handle);
    if (!a || ptr < LOW || ptr > c->memsz || bytes > c->memsz - ptr) return 0;
    if (bytes == 0) return 1;
    return SDL_PutAudioStreamData(a->stream, c->mem + ptr, (int)bytes) ? 1u : 0u;
}

static uint32_t api_pending(Ctx *c) {
    (void)c;
    FlAudio *a = audio_for(ARG(0));
    if (!a || !a->bytes_frame) return 0;
    int queued = SDL_GetAudioStreamQueued(a->stream);
    return queued > 0 ? (uint32_t)queued / a->bytes_frame : 0u;
}

static uint32_t api_close(Ctx *c) {
    (void)c;
    uint32_t handle = ARG(0);
    pthread_mutex_lock(&g_audio_mutex);
    FlAudio *a = audio_for(handle);
    SDL_AudioStream *stream = a ? a->stream : NULL;
    if (a) { a->used = 0; a->stream = NULL; }
    pthread_mutex_unlock(&g_audio_mutex);
    if (stream) SDL_DestroyAudioStream(stream);
    return 0;
}

const ApiDef fl_audio_apis[] = {
    {"fl_audio.dll", "fl_audio_open", 3, api_open},
    {"fl_audio.dll", "fl_audio_write", 3, api_write},
    {"fl_audio.dll", "fl_audio_pending", 1, api_pending},
    {"fl_audio.dll", "fl_audio_close", 1, api_close},
};
const size_t fl_audio_api_count = sizeof(fl_audio_apis) / sizeof(fl_audio_apis[0]);
