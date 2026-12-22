/* Host audio driver for lifted Wine mmdevapi (fl_mmdev.dll!fl_mmdev_call).
 *
 * Wine's mmdevapi talks to a Unix driver (winepulse.drv, winealsa.drv) through
 * __wine_unix_call; flatlift's copy calls fl_mmdev_call(code, params) instead.
 * code is enum unix_funcs and params points at the i386 layout of the matching
 * struct in third_party/wine/dlls/mmdevapi/unixlib.h (Wine 11.22). Ported from
 * project-destiny's WineAudioDriver.cpp.
 *
 * Data path (one render endpoint, shared mode only):
 *   get_render_buffer      guest scratch buffer (per stream, buf_frames)
 *   release_render_buffer  converted to float stereo into the stream's held ring
 *                          (held = GetCurrentPadding)
 *   timer thread           every 10 ms moves elapsed-time worth of frames from held
 *                          into the stream's FIFO and signals the stream's event
 *   SDL callback           drains each FIFO into one shared SDL device, resampling
 *                          to MIX_FREQ
 * Frames moved into the FIFO count as played, as frames handed to ALSA do in
 * winealsa. The FIFO is primed with an SDL chunk plus two periods before it plays. */
#define _GNU_SOURCE
#include "../win32.h"
#include "../../ntdll/ntdll.h"
#include <SDL3/SDL.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    process_attach, process_detach, main_loop_start, main_loop_stop, get_endpoint_ids,
    create_stream, release_stream, start, stop, reset, get_render_buffer,
    release_render_buffer, get_capture_buffer, release_capture_buffer, is_format_supported,
    get_loopback_capture_device, get_mix_format, get_device_period, get_buffer_size,
    get_latency, get_current_padding, get_next_packet_size, get_frequency, get_position,
    set_volumes, set_event_handle, set_sample_rate, test_connect, is_started, get_prop_value,
    midi_get_driver, midi_init, midi_release, midi_out_message, midi_in_message,
    midi_notify_wait, aux_message,
};

#define S_OK_ 0u
#define S_FALSE_ 1u
#define E_NOTIMPL_ 0x80004001u
#define E_OUTOFMEMORY_ 0x8007000Eu
#define E_INVALIDARG_ 0x80070057u
#define E_POINTER_ 0x80004003u
#define E_INSUFFICIENT_BUFFER_ 0x8007007Au
#define AUDCLNT_E_NOT_INITIALIZED 0x88890001u
#define AUDCLNT_E_WRONG_ENDPOINT_TYPE 0x88890003u
#define AUDCLNT_E_DEVICE_INVALIDATED 0x88890004u
#define AUDCLNT_E_NOT_STOPPED 0x88890005u
#define AUDCLNT_E_BUFFER_TOO_LARGE 0x88890006u
#define AUDCLNT_E_OUT_OF_ORDER 0x88890007u
#define AUDCLNT_E_UNSUPPORTED_FORMAT 0x88890008u
#define AUDCLNT_E_INVALID_SIZE 0x88890009u
#define AUDCLNT_E_BUFFER_OPERATION_PENDING 0x8889000Bu
#define AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED 0x8889000Eu
#define AUDCLNT_E_EVENTHANDLE_NOT_EXPECTED 0x88890011u
#define AUDCLNT_E_EVENTHANDLE_NOT_SET 0x88890014u
#define AUDCLNT_STREAMFLAGS_EVENTCALLBACK 0x00040000u
#define AUDCLNT_BUFFERFLAGS_SILENT 0x2u
#define eRender 0u
#define Priority_Preferred 3u

#define WAVE_FORMAT_PCM 1u
#define WAVE_FORMAT_IEEE_FLOAT 3u
#define WAVE_FORMAT_EXTENSIBLE 0xFFFEu
/* KSDATAFORMAT_SUBTYPE_PCM / _IEEE_FLOAT: {0000000X-0000-0010-8000-00AA00389B71} */
static const uint8_t kSubtypeTail[12] = {0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};

#define PERIOD_100NS 100000ll /* 10 ms: default and minimum device period */
#define PERIOD_MS 10
#define MIX_FREQ 48000u
#define MIX_SAMPLES 1024u /* SDL pull size, frames */
#define MIX_CHANNELS 2u
#define MIX_BITS 32u
#define MAX_STREAMS 32

static const char kEndpointName[] = "flatlift"; /* written to the guest as WCHAR */
static const char kEndpointDevice[] = "default";

/* Stereo float frames in a fixed-capacity ring. */
typedef struct {
    float *buf; /* 2 floats per frame */
    uint32_t cap, start, count;
} Ring;

static int ring_init(Ring *r, uint32_t frames) {
    r->buf = calloc((size_t)frames * 2, sizeof(float));
    r->cap = frames; r->start = r->count = 0;
    return r->buf != NULL;
}
static uint32_t ring_free(const Ring *r) { return r->cap - r->count; }
static const float *ring_frame(const Ring *r, uint32_t i) { return &r->buf[((r->start + i) % r->cap) * 2]; }
static uint32_t ring_push(Ring *r, const float *src, uint32_t n) {
    if (n > ring_free(r)) n = ring_free(r);
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t at = (r->start + r->count + i) % r->cap;
        r->buf[at * 2] = src[i * 2];
        r->buf[at * 2 + 1] = src[i * 2 + 1];
    }
    r->count += n;
    return n;
}
static void ring_drop(Ring *r, uint32_t n) {
    if (n > r->count) n = r->count;
    r->start = (r->start + n) % r->cap;
    r->count -= n;
}
static void ring_move(Ring *src, Ring *dst, uint32_t n) {
    if (n > src->count) n = src->count;
    if (n > ring_free(dst)) n = ring_free(dst);
    for (uint32_t i = 0; i < n; ++i) ring_push(dst, ring_frame(src, i), 1);
    ring_drop(src, n);
}

typedef struct {
    int used;
    uint32_t rate, channels, block_align, bits;
    int is_float;
    uint32_t flags, buf_frames, period_frames;
    uint32_t guest_buf;   /* get_render_buffer scratch, buf_frames * block_align bytes */
    uint32_t getbuf_last; /* frames handed out by the pending get_render_buffer */
    Ring held, fifo;
    int primed;
    double resample_pos;
    uint64_t written, last_pos;
    int started;
    uint32_t event;
    float vol_l, vol_r;
    double last_tick, owed;
} Stream;

static Stream g_streams[MAX_STREAMS];
static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_timer_cv = PTHREAD_COND_INITIALIZER;
static int g_timer_running;
static SDL_AudioStream *g_dev;

static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec / 1e9;
}
static uint32_t muldiv(uint64_t a, uint64_t b, uint64_t c) { return c ? (uint32_t)(a * b / c) : 0; }

static int ok(Ctx *c, uint32_t p, uint32_t n) { return p >= LOW && p <= c->memsz && n <= c->memsz - p; }
static uint32_t R32(Ctx *c, uint32_t a) { return ok(c, a, 4) ? ld(c, a, 4) : 0; }
static uint16_t R16(Ctx *c, uint32_t a) { return ok(c, a, 2) ? (uint16_t)ld(c, a, 2) : 0; }
static uint64_t R64(Ctx *c, uint32_t a) { return (uint64_t)R32(c, a) | ((uint64_t)R32(c, a + 4) << 32); }
static float RF(Ctx *c, uint32_t a) { uint32_t v = R32(c, a); float f; memcpy(&f, &v, 4); return f; }
static void W32(Ctx *c, uint32_t a, uint32_t v) { if (ok(c, a, 4)) st(c, a, v, 4); }
static void W16(Ctx *c, uint32_t a, uint16_t v) { if (ok(c, a, 2)) st(c, a, v, 2); }
static void W64(Ctx *c, uint32_t a, uint64_t v) { W32(c, a, (uint32_t)v); W32(c, a + 4, (uint32_t)(v >> 32)); }

static Stream *find(uint64_t h) {
    return (h >= 1 && h <= MAX_STREAMS && g_streams[h - 1].used) ? &g_streams[h - 1] : NULL;
}

/* --- formats --------------------------------------------------------------- */

typedef struct {
    uint16_t tag, channels, block_align, bits;
    uint32_t rate;
    int is_float, known;
} Format;

static Format read_format(Ctx *c, uint32_t wfx) {
    Format f = {0};
    if (!ok(c, wfx, 16)) return f;
    f.tag = R16(c, wfx);
    f.channels = R16(c, wfx + 2);
    f.rate = R32(c, wfx + 4);
    f.block_align = R16(c, wfx + 12);
    f.bits = R16(c, wfx + 14);
    uint16_t sub = f.tag;
    if (f.tag == WAVE_FORMAT_EXTENSIBLE) {
        sub = 0;
        if (R16(c, wfx + 16) >= 22 && ok(c, wfx + 24, 16)) {
            const uint8_t *g = c->mem + wfx + 24;
            if (!memcmp(g + 4, kSubtypeTail, 12) && !g[1] && !g[2] && !g[3]) sub = g[0];
        }
    }
    f.is_float = sub == WAVE_FORMAT_IEEE_FLOAT;
    int int_ok = sub == WAVE_FORMAT_PCM && (f.bits == 8 || f.bits == 16 || f.bits == 24 || f.bits == 32);
    int float_ok = f.is_float && f.bits == 32;
    f.known = (int_ok || float_ok) && f.channels >= 1 && f.channels <= 8 && f.rate >= 1000 &&
              f.rate <= 384000 && f.block_align == f.channels * f.bits / 8;
    return f;
}

static float sample_at(const uint8_t *p, uint32_t bits, int is_float) {
    if (is_float) { float f; memcpy(&f, p, 4); return f; }
    switch (bits) {
    case 8: return ((int)p[0] - 128) / 128.0f;
    case 16: return (int16_t)(p[0] | (p[1] << 8)) / 32768.0f;
    case 24: return (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) / 2147483648.0f;
    default: return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24) / 2147483648.0f;
    }
}

/* Client frames -> float stereo. Mono is duplicated; beyond two channels only
 * front left/right are kept (the endpoint reports stereo speakers). */
static void to_stereo(const Stream *s, const uint8_t *src, uint32_t frames, float *out) {
    uint32_t bps = s->bits / 8;
    for (uint32_t i = 0; i < frames; ++i) {
        const uint8_t *f = src + (size_t)i * s->block_align;
        float l = sample_at(f, s->bits, s->is_float);
        out[i * 2] = l;
        out[i * 2 + 1] = s->channels > 1 ? sample_at(f + bps, s->bits, s->is_float) : l;
    }
}

/* --- SDL device and mixer --------------------------------------------------- */

static uint32_t prime_frames(const Stream *s) {
    /* One SDL pull plus two periods, at the stream's rate. */
    return muldiv(MIX_SAMPLES, s->rate, MIX_FREQ) + 2 * s->period_frames;
}

static void mix(float *out, int frames) {
    memset(out, 0, (size_t)frames * 2 * sizeof(float));
    pthread_mutex_lock(&g_mutex);
    for (int k = 0; k < MAX_STREAMS; ++k) {
        Stream *s = &g_streams[k];
        if (!s->used) continue;
        if (!s->primed) {
            if (s->fifo.count < prime_frames(s)) continue;
            s->primed = 1;
        }
        double step = (double)s->rate / MIX_FREQ, pos = s->resample_pos;
        int i = 0;
        for (; i < frames; ++i) {
            uint32_t idx = (uint32_t)pos;
            if (idx + 1 >= s->fifo.count) break;
            float t = (float)(pos - idx);
            const float *a = ring_frame(&s->fifo, idx), *b = ring_frame(&s->fifo, idx + 1);
            out[i * 2] += (a[0] + (b[0] - a[0]) * t) * s->vol_l;
            out[i * 2 + 1] += (a[1] + (b[1] - a[1]) * t) * s->vol_r;
            pos += step;
        }
        uint32_t consumed = (uint32_t)pos;
        ring_drop(&s->fifo, consumed);
        s->resample_pos = pos - consumed;
        /* Ran dry: wait for a full prime again rather than crackling on every pull. */
        if (i < frames) s->primed = 0;
    }
    pthread_mutex_unlock(&g_mutex);
    for (int i = 0; i < frames * 2; ++i) {
        if (out[i] > 1.0f) out[i] = 1.0f;
        else if (out[i] < -1.0f) out[i] = -1.0f;
    }
}

/* SDL's device thread asks for more data; mix in MIX_SAMPLES-frame pulls. */
static void SDLCALL mix_callback(void *user, SDL_AudioStream *stream, int additional, int total) {
    static float buf[MIX_SAMPLES * 2];
    (void)user; (void)total;
    while (additional > 0) {
        mix(buf, MIX_SAMPLES);
        SDL_PutAudioStreamData(stream, buf, (int)sizeof buf);
        additional -= (int)sizeof buf;
    }
}

/* Called with g_mutex held. */
static int ensure_device(void) {
    if (g_dev) return 1;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return 0;
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "1024"); /* MIX_SAMPLES */
    const SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, MIX_FREQ};
    g_dev = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, mix_callback, NULL);
    if (!g_dev) {
        fprintf(stderr, "flatlift: mmdevapi audio: SDL_OpenAudioDeviceStream failed: %s\n", SDL_GetError());
        return 0;
    }
    SDL_ResumeAudioStreamDevice(g_dev);
    return 1;
}

/* --- timer ------------------------------------------------------------------ */

static int any_started(void) {
    for (int k = 0; k < MAX_STREAMS; ++k) if (g_streams[k].used && g_streams[k].started) return 1;
    return 0;
}

static void *timer_loop(void *arg) {
    (void)arg;
    uint32_t events[MAX_STREAMS];
    double next = now_s();
    for (;;) {
        int nev = 0;
        pthread_mutex_lock(&g_mutex);
        if (!any_started()) {
            while (!any_started()) pthread_cond_wait(&g_timer_cv, &g_mutex);
            next = now_s();
        }
        double now = now_s();
        uint32_t pull = 0;
        for (int k = 0; k < MAX_STREAMS; ++k) {
            Stream *s = &g_streams[k];
            if (!s->used || !s->started) continue;
            s->owed += (now - s->last_tick) * s->rate;
            s->last_tick = now;
            uint32_t frames = (uint32_t)s->owed;
            s->owed -= frames;
            /* A FIFO this far ahead means SDL is not draining: hold the data back so
             * padding stays up and the client waits, as a stalled device would. */
            pull = muldiv(MIX_SAMPLES, s->rate, MIX_FREQ);
            if (s->fifo.count > prime_frames(s) + 2 * pull) frames = 0;
            ring_move(&s->held, &s->fifo, frames);
            if (s->event) events[nev++] = s->event;
        }
        pthread_mutex_unlock(&g_mutex);
        for (int i = 0; i < nev; ++i) nt_object_signal(events[i]);
        next += PERIOD_MS / 1000.0;
        now = now_s();
        if (next < now - 5 * PERIOD_MS / 1000.0) next = now; /* fell far behind: resync */
        double wait = next - now;
        if (wait > 0) {
            struct timespec ts = {(time_t)wait, (long)((wait - (time_t)wait) * 1e9)};
            nanosleep(&ts, NULL);
        }
    }
    return NULL;
}

/* Called with g_mutex held. */
static void ensure_timer(void) {
    if (!g_timer_running) {
        pthread_t t;
        if (pthread_create(&t, NULL, timer_loop, NULL) == 0) {
            pthread_detach(t);
            g_timer_running = 1;
        }
    }
    pthread_cond_broadcast(&g_timer_cv);
}

/* --- calls ------------------------------------------------------------------ */

/* get_endpoint_ids_params { flow; endpoints; size; result; num; default_idx; } */
static void call_get_endpoint_ids(Ctx *c, uint32_t p) {
    uint32_t flow = R32(c, p), buf = R32(c, p + 4), size = R32(c, p + 8);
    if (flow != eRender) { W32(c, p + 16, 0); W32(c, p + 20, 0); W32(c, p + 12, S_OK_); return; }
    uint32_t name_bytes = (uint32_t)(sizeof kEndpointName) * 2;  /* WCHAR, includes NUL */
    uint32_t dev_bytes = ((uint32_t)sizeof kEndpointDevice + 1) & ~1u;
    uint32_t needed = 8 + name_bytes + dev_bytes;
    W32(c, p + 16, 1);
    W32(c, p + 20, 0);
    if (needed > size || !ok(c, buf, needed)) { W32(c, p + 8, needed); W32(c, p + 12, E_INSUFFICIENT_BUFFER_); return; }
    W32(c, buf, 8);                 /* endpoint.name: offset of the WCHAR name */
    W32(c, buf + 4, 8 + name_bytes); /* endpoint.device: offset of the char device */
    for (uint32_t i = 0; i < sizeof kEndpointName; ++i) W16(c, buf + 8 + i * 2, (uint8_t)kEndpointName[i]);
    memcpy(c->mem + buf + 8 + name_bytes, kEndpointDevice, sizeof kEndpointDevice);
    W32(c, p + 12, S_OK_);
}

/* get_mix_format_params { device; flow; fmt (WAVEFORMATEXTENSIBLE*); result; } */
static void call_get_mix_format(Ctx *c, uint32_t p) {
    uint32_t flow = R32(c, p + 4), fmt = R32(c, p + 8);
    if (flow != eRender) { W32(c, p + 12, AUDCLNT_E_DEVICE_INVALIDATED); return; }
    if (!ok(c, fmt, 40)) { W32(c, p + 12, E_POINTER_); return; }
    uint16_t block = MIX_CHANNELS * MIX_BITS / 8;
    W16(c, fmt, WAVE_FORMAT_EXTENSIBLE);
    W16(c, fmt + 2, MIX_CHANNELS);
    W32(c, fmt + 4, MIX_FREQ);
    W32(c, fmt + 8, MIX_FREQ * block);
    W16(c, fmt + 12, block);
    W16(c, fmt + 14, MIX_BITS);
    W16(c, fmt + 16, 22);       /* cbSize */
    W16(c, fmt + 18, MIX_BITS); /* Samples.wValidBitsPerSample */
    W32(c, fmt + 20, 0x3);      /* SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT */
    uint8_t guid[16] = {WAVE_FORMAT_IEEE_FLOAT, 0, 0, 0};
    memcpy(guid + 4, kSubtypeTail, 12);
    memcpy(c->mem + fmt + 24, guid, 16);
    W32(c, p + 12, S_OK_);
}

/* is_format_supported_params { device; flow; share; fmt_in; result; } */
static void call_is_format_supported(Ctx *c, uint32_t p) {
    uint32_t flow = R32(c, p + 4), share = R32(c, p + 8);
    Format f = read_format(c, R32(c, p + 12));
    uint32_t hr = S_OK_;
    if (flow != eRender) hr = AUDCLNT_E_DEVICE_INVALIDATED;
    else if (share != 0) hr = AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED;
    else if (!f.known) hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
    W32(c, p + 16, hr);
}

/* get_device_period_params { device; flow; result; def_period*; min_period*; } */
static void call_get_device_period(Ctx *c, uint32_t p) {
    W64(c, R32(c, p + 12), PERIOD_100NS);
    W64(c, R32(c, p + 16), PERIOD_100NS);
    W32(c, p + 8, S_OK_);
}

/* create_stream_params { name; device; flow; share; flags; [pad]
 *   duration@24; period@32; fmt@40; result@44; channel_count*@48; stream*@52 } */
static void call_create_stream(Ctx *c, uint32_t p) {
    uint32_t flow = R32(c, p + 8), share = R32(c, p + 12), flags = R32(c, p + 16);
    int64_t duration = (int64_t)R64(c, p + 24);
    Format f = read_format(c, R32(c, p + 40));
    if (flow != eRender) { W32(c, p + 44, AUDCLNT_E_DEVICE_INVALIDATED); return; }
    if (share != 0) { W32(c, p + 44, AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED); return; }
    if (!f.known) { W32(c, p + 44, AUDCLNT_E_UNSUPPORTED_FORMAT); return; }
    if (duration < 3 * PERIOD_100NS) duration = 3 * PERIOD_100NS;
    uint32_t buf_frames = muldiv((uint64_t)duration, f.rate, 10000000);
    uint32_t period_frames = muldiv(PERIOD_100NS, f.rate, 10000000);
    if (!buf_frames || !period_frames) { W32(c, p + 44, E_INVALIDARG_); return; }
    uint32_t guest_buf = win32_guest_alloc(c, buf_frames * f.block_align);
    if (!guest_buf) { W32(c, p + 44, E_OUTOFMEMORY_); return; }

    pthread_mutex_lock(&g_mutex);
    int slot = -1;
    for (int k = 0; k < MAX_STREAMS; ++k) if (!g_streams[k].used) { slot = k; break; }
    uint32_t hr = S_OK_;
    if (!ensure_device()) hr = AUDCLNT_E_DEVICE_INVALIDATED;
    else if (slot < 0) hr = E_OUTOFMEMORY_;
    else {
        Stream *s = &g_streams[slot];
        memset(s, 0, sizeof *s);
        s->rate = f.rate; s->channels = f.channels; s->block_align = f.block_align;
        s->bits = f.bits; s->is_float = f.is_float; s->flags = flags;
        s->buf_frames = buf_frames; s->period_frames = period_frames;
        s->guest_buf = guest_buf;
        s->vol_l = s->vol_r = 1.0f;
        uint32_t pull = muldiv(MIX_SAMPLES, f.rate, MIX_FREQ);
        if (!ring_init(&s->held, buf_frames) ||
            !ring_init(&s->fifo, prime_frames(s) + 4 * pull + period_frames)) {
            free(s->held.buf); free(s->fifo.buf);
            hr = E_OUTOFMEMORY_;
        } else s->used = 1;
    }
    pthread_mutex_unlock(&g_mutex);
    if (hr == S_OK_) {
        W32(c, R32(c, p + 48), f.channels);
        W64(c, R32(c, p + 52), (uint64_t)(slot + 1));
        if (getenv("FL_LOG"))
            fprintf(stderr, "[mmdevapi] create_stream %d: %uHz %uch %u%s buffer=%ums flags=0x%x\n", slot + 1,
                    f.rate, f.channels, f.bits, f.is_float ? "f" : "i", (uint32_t)(duration / 10000), flags);
    }
    W32(c, p + 44, hr);
}

static void call_release_stream(Ctx *c, uint32_t p) {
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(R64(c, p));
    if (s) {
        free(s->held.buf); free(s->fifo.buf);
        memset(s, 0, sizeof *s); /* guest_buf is guest heap memory, never freed */
    }
    pthread_mutex_unlock(&g_mutex);
    W32(c, p + 8, S_OK_);
}

/* start/stop/reset/is_started params: { stream; result@8 } */
static void call_start(Ctx *c, uint32_t p) {
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(R64(c, p));
    uint32_t hr = S_OK_;
    if (!s) hr = AUDCLNT_E_NOT_INITIALIZED;
    else if ((s->flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) && !s->event) hr = AUDCLNT_E_EVENTHANDLE_NOT_SET;
    else if (s->started) hr = AUDCLNT_E_NOT_STOPPED;
    else {
        s->started = 1;
        s->last_tick = now_s();
        s->owed = 0.0;
        ensure_timer();
    }
    pthread_mutex_unlock(&g_mutex);
    W32(c, p + 8, hr);
}

static void call_stop(Ctx *c, uint32_t p) {
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(R64(c, p));
    uint32_t hr = !s ? AUDCLNT_E_NOT_INITIALIZED : !s->started ? S_FALSE_ : S_OK_;
    if (s) s->started = 0; /* the FIFO plays out what was already moved */
    pthread_mutex_unlock(&g_mutex);
    W32(c, p + 8, hr);
}

static void call_reset(Ctx *c, uint32_t p) {
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(R64(c, p));
    uint32_t hr = S_OK_;
    if (!s) hr = AUDCLNT_E_NOT_INITIALIZED;
    else if (s->started) hr = AUDCLNT_E_NOT_STOPPED;
    else if (s->getbuf_last) hr = AUDCLNT_E_BUFFER_OPERATION_PENDING;
    else {
        s->held.start = s->held.count = 0;
        s->fifo.start = s->fifo.count = 0;
        s->primed = 0;
        s->resample_pos = 0.0;
        s->written = s->last_pos = 0;
    }
    pthread_mutex_unlock(&g_mutex);
    W32(c, p + 8, hr);
}

static void call_is_started(Ctx *c, uint32_t p) {
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(R64(c, p));
    uint32_t hr = !s ? AUDCLNT_E_NOT_INITIALIZED : s->started ? S_OK_ : S_FALSE_;
    pthread_mutex_unlock(&g_mutex);
    W32(c, p + 8, hr);
}

/* get_render_buffer_params { stream; frames@8; result@12; data**@16 } */
static void call_get_render_buffer(Ctx *c, uint32_t p) {
    uint32_t frames = R32(c, p + 8), data = R32(c, p + 16);
    uint32_t hr = S_OK_, buf = 0, bytes = 0;
    uint8_t silence = 0;
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(R64(c, p));
    if (!s) hr = AUDCLNT_E_NOT_INITIALIZED;
    else if (s->getbuf_last) hr = AUDCLNT_E_OUT_OF_ORDER;
    else if (frames && s->held.count + frames > s->buf_frames) hr = AUDCLNT_E_BUFFER_TOO_LARGE;
    else if (frames) {
        s->getbuf_last = frames;
        buf = s->guest_buf;
        bytes = frames * s->block_align;
        silence = (s->bits == 8 && !s->is_float) ? 0x80 : 0;
    }
    pthread_mutex_unlock(&g_mutex);
    if (buf && ok(c, buf, bytes)) {
        memset(c->mem + buf, silence, bytes);
        W32(c, data, buf);
    }
    W32(c, p + 12, hr);
}

/* release_render_buffer_params { stream; written_frames@8; flags@12; result@16 } */
static void call_release_render_buffer(Ctx *c, uint32_t p) {
    uint64_t h = R64(c, p);
    uint32_t frames = R32(c, p + 8), flags = R32(c, p + 12);
    uint32_t hr = S_OK_;
    Stream snap;
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(h);
    if (!s) hr = AUDCLNT_E_NOT_INITIALIZED;
    else if (!frames) s->getbuf_last = 0;
    else if (!s->getbuf_last) hr = AUDCLNT_E_OUT_OF_ORDER;
    else if (frames > s->getbuf_last) hr = AUDCLNT_E_INVALID_SIZE;
    else snap = *s;
    pthread_mutex_unlock(&g_mutex);
    if (hr != S_OK_ || !frames) { W32(c, p + 16, hr); return; }

    /* Convert outside the lock: the SDL callback takes it too. */
    float *stereo = calloc((size_t)frames * 2, sizeof(float));
    if (!stereo) { W32(c, p + 16, E_OUTOFMEMORY_); return; }
    if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && ok(c, snap.guest_buf, frames * snap.block_align))
        to_stereo(&snap, c->mem + snap.guest_buf, frames, stereo);
    pthread_mutex_lock(&g_mutex);
    if ((s = find(h))) {
        ring_push(&s->held, stereo, frames);
        s->written += frames;
        s->getbuf_last = 0;
    }
    pthread_mutex_unlock(&g_mutex);
    free(stereo);
    W32(c, p + 16, S_OK_);
}

/* get_buffer_size / get_latency / get_current_padding / get_next_packet_size /
 * get_frequency params: { stream; result@8; out*@12 } */
static void call_stream_value(Ctx *c, uint32_t p, uint32_t code) {
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(R64(c, p));
    uint32_t out = R32(c, p + 12);
    if (s) switch (code) {
    case get_buffer_size: W32(c, out, s->buf_frames); break;
    /* The SDL-side FIFO is hidden latency, like winealsa's hidden_frames. */
    case get_latency: W64(c, out, PERIOD_100NS); break;
    case get_current_padding: W32(c, out, s->held.count); break;
    case get_next_packet_size: W32(c, out, s->held.count < s->period_frames ? 0 : s->period_frames); break;
    case get_frequency: W64(c, out, (uint64_t)s->rate * s->block_align); break; /* shared mode: bytes */
    }
    pthread_mutex_unlock(&g_mutex);
    W32(c, p + 8, s ? S_OK_ : AUDCLNT_E_NOT_INITIALIZED);
}

/* get_position_params { stream; device@8; result@12; pos*@16; qpctime*@20 } */
static void call_get_position(Ctx *c, uint32_t p) {
    if (R32(c, p + 8)) { W32(c, p + 12, E_NOTIMPL_); return; } /* device position: unused */
    uint64_t pos;
    uint32_t block;
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(R64(c, p));
    if (!s) { pthread_mutex_unlock(&g_mutex); W32(c, p + 12, AUDCLNT_E_NOT_INITIALIZED); return; }
    pos = s->written - s->held.count;
    if (s->started && s->held.count) {
        /* Interpolate inside the current period, as winealsa does. */
        uint64_t since = (uint64_t)((now_s() - s->last_tick) * s->rate);
        pos += since < s->period_frames ? since : s->period_frames;
    }
    if (pos > s->written) pos = s->written;
    if (pos < s->last_pos) pos = s->last_pos;
    else s->last_pos = pos;
    block = s->block_align;
    pthread_mutex_unlock(&g_mutex);
    W64(c, R32(c, p + 16), pos * block);
    if (R32(c, p + 20)) W64(c, R32(c, p + 20), (uint64_t)(now_s() * 1e7)); /* 100 ns units */
    W32(c, p + 12, S_OK_);
}

/* set_volumes_params { stream; master_volume@8; volumes*@12; session_volumes*@16 } */
static void call_set_volumes(Ctx *c, uint32_t p) {
    float master = RF(c, p + 8);
    uint32_t vols = R32(c, p + 12), sess = R32(c, p + 16);
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(R64(c, p));
    if (s) {
        float g[2];
        for (uint32_t ch = 0; ch < 2; ++ch) {
            uint32_t k = ch < s->channels ? ch : 0;
            g[ch] = master * (vols ? RF(c, vols + k * 4) : 1.0f) * (sess ? RF(c, sess + k * 4) : 1.0f);
        }
        s->vol_l = g[0]; s->vol_r = g[1];
    }
    pthread_mutex_unlock(&g_mutex);
}

/* set_event_handle_params { stream; event@8; result@12 } */
static void call_set_event_handle(Ctx *c, uint32_t p) {
    pthread_mutex_lock(&g_mutex);
    Stream *s = find(R64(c, p));
    uint32_t hr = S_OK_;
    if (!s) hr = AUDCLNT_E_NOT_INITIALIZED;
    else if (!(s->flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK)) hr = AUDCLNT_E_EVENTHANDLE_NOT_EXPECTED;
    else if (s->event) hr = 0x8007007Bu; /* HRESULT_FROM_WIN32(ERROR_INVALID_NAME), as winealsa */
    else s->event = R32(c, p + 8);
    pthread_mutex_unlock(&g_mutex);
    W32(c, p + 12, hr);
}

/* get_prop_value_params { device; flow; guid*; prop*; result@16; value*@20; buffer@24; buffer_size*@28 } */
static void call_get_prop_value(Ctx *c, uint32_t p) {
    /* PKEY_AudioEndpoint_PhysicalSpeakers {1da5d803-d492-4edd-8c23-e0c0ffee7f0e},3 */
    static const uint8_t kPhysicalSpeakers[16] = {0x03, 0xd8, 0xa5, 0x1d, 0x92, 0xd4, 0xdd, 0x4e,
                                                  0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e};
    uint32_t prop = R32(c, p + 12), value = R32(c, p + 20);
    if (ok(c, prop, 20) && ok(c, value, 16) && R32(c, p + 4) == eRender &&
        !memcmp(c->mem + prop, kPhysicalSpeakers, 16) && R32(c, prop + 16) == 3) {
        W16(c, value, 19); /* VT_UI4 */
        W16(c, value + 2, 0); W32(c, value + 4, 0);
        W32(c, value + 8, 0x3); /* KSAUDIO_SPEAKER_STEREO */
        W32(c, p + 16, S_OK_);
        return;
    }
    W32(c, p + 16, E_NOTIMPL_); /* mmdevapi falls back to its own defaults */
}

/* MIDI and aux: no devices. { dev_id; msg@4; user@8; param_1@12; param_2@16; err*@20; [notify*@24] } */
static void call_midi_or_aux(Ctx *c, uint32_t code, uint32_t p) {
    uint32_t msg = R32(c, p + 4);
    int num_devs = (code == midi_out_message && msg == 1 /*MODM_GETNUMDEVS*/) ||
                   (code == midi_in_message && msg == 60 /*MIDM_GETNUMDEVS*/) ||
                   (code == aux_message && msg == 3 /*AUXDM_GETNUMDEVS*/);
    W32(c, R32(c, p + 20), num_devs ? 0 : 2 /*MMSYSERR_BADDEVICEID*/);
    if (code != aux_message) W32(c, R32(c, p + 24), 0); /* notify_context.send_notify = FALSE */
}

/* NTSTATUS fl_mmdev_call(code, params): always STATUS_SUCCESS (mmdevapi asserts
 * it); errors go in each struct's result field. */
static uint32_t api_call(Ctx *c) {
    uint32_t code = ARG(0), p = ARG(1);
    switch (code) {
    case process_attach: case process_detach: case main_loop_start: case main_loop_stop: break;
    case test_connect: W32(c, p + 4, Priority_Preferred); break;
    case get_endpoint_ids: call_get_endpoint_ids(c, p); break;
    case create_stream: call_create_stream(c, p); break;
    case release_stream: call_release_stream(c, p); break;
    case start: call_start(c, p); break;
    case stop: call_stop(c, p); break;
    case reset: call_reset(c, p); break;
    case get_render_buffer: call_get_render_buffer(c, p); break;
    case release_render_buffer: call_release_render_buffer(c, p); break;
    case get_capture_buffer: W32(c, p + 8, AUDCLNT_E_WRONG_ENDPOINT_TYPE); break;
    case release_capture_buffer: W32(c, p + 12, AUDCLNT_E_WRONG_ENDPOINT_TYPE); break;
    case is_format_supported: call_is_format_supported(c, p); break;
    case get_loopback_capture_device: W32(c, p + 16, E_NOTIMPL_); break;
    case get_mix_format: call_get_mix_format(c, p); break;
    case get_device_period: call_get_device_period(c, p); break;
    case get_buffer_size: case get_latency: case get_current_padding:
    case get_next_packet_size: case get_frequency: call_stream_value(c, p, code); break;
    case get_position: call_get_position(c, p); break;
    case set_volumes: call_set_volumes(c, p); break;
    case set_event_handle: call_set_event_handle(c, p); break;
    case set_sample_rate: W32(c, p + 12, E_NOTIMPL_); break;
    case is_started: call_is_started(c, p); break;
    case get_prop_value: call_get_prop_value(c, p); break;
    case midi_get_driver: W16(c, p, 0); break;  /* WCHAR[64]: "" = no separate MIDI driver */
    case midi_init: W32(c, R32(c, p), 0); break; /* DRV_FAILURE: no notify thread */
    case midi_release: break;
    case midi_out_message: case midi_in_message: case aux_message: call_midi_or_aux(c, code, p); break;
    case midi_notify_wait: W32(c, R32(c, p), 1); break; /* *quit = TRUE */
    default: fprintf(stderr, "flatlift: mmdevapi audio: unknown driver call %u\n", code); break;
    }
    return 0;
}

const ApiDef fl_mmdev_apis[] = {
    {"fl_mmdev.dll", "fl_mmdev_call", 2, api_call},
};
const size_t fl_mmdev_api_count = sizeof(fl_mmdev_apis) / sizeof(fl_mmdev_apis[0]);
