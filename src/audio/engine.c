#include "audio/engine.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>

struct NwAudioEngine {
    _Atomic double time;
    _Atomic float meter_l;
    _Atomic float meter_r;
    _Atomic int playing;
    double phase;
};

NwAudioEngine *nw_audio_create(void) {
    NwAudioEngine *engine = calloc(1, sizeof(*engine));
    if (!engine) return NULL;
    atomic_init(&engine->time, 0.0);
    atomic_init(&engine->meter_l, 0.0f);
    atomic_init(&engine->meter_r, 0.0f);
    atomic_init(&engine->playing, 0);
    engine->phase = 0.0;
    return engine;
}

void nw_audio_destroy(NwAudioEngine *engine) {
    free(engine);
}

void nw_audio_set_playing(NwAudioEngine *engine, int playing) {
    if (!engine) return;
    atomic_store_explicit(&engine->playing, playing ? 1 : 0, memory_order_relaxed);
}

int nw_audio_playing(const NwAudioEngine *engine) {
    if (!engine) return 0;
    return atomic_load_explicit(&engine->playing, memory_order_relaxed);
}

void nw_audio_reset(NwAudioEngine *engine) {
    if (!engine) return;
    atomic_store_explicit(&engine->time, 0.0, memory_order_relaxed);
    atomic_store_explicit(&engine->meter_l, 0.0f, memory_order_relaxed);
    atomic_store_explicit(&engine->meter_r, 0.0f, memory_order_relaxed);
    engine->phase = 0.0;
}

void nw_audio_update(NwAudioEngine *engine, double dt) {
    if (!engine) return;
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.1) dt = 0.1;

    int playing = atomic_load_explicit(&engine->playing, memory_order_relaxed);
    if (playing) {
        double t = atomic_load_explicit(&engine->time, memory_order_relaxed);
        t += dt;
        atomic_store_explicit(&engine->time, t, memory_order_relaxed);

        engine->phase += dt * 6.28318530718;
        float l = 0.55f + 0.35f * (float)sin(engine->phase) +
                  0.08f * (float)sin(engine->phase * 3.7);
        float r = 0.55f + 0.35f * (float)sin(engine->phase + 0.8) +
                  0.08f * (float)sin(engine->phase * 4.3 + 1.1);
        if (l < 0.0f) l = 0.0f;
        if (r < 0.0f) r = 0.0f;
        if (l > 1.0f) l = 1.0f;
        if (r > 1.0f) r = 1.0f;
        atomic_store_explicit(&engine->meter_l, l, memory_order_relaxed);
        atomic_store_explicit(&engine->meter_r, r, memory_order_relaxed);
    } else {
        atomic_store_explicit(&engine->meter_l, 0.0f, memory_order_relaxed);
        atomic_store_explicit(&engine->meter_r, 0.0f, memory_order_relaxed);
    }
}

double nw_audio_time(const NwAudioEngine *engine) {
    if (!engine) return 0.0;
    return atomic_load_explicit(&engine->time, memory_order_relaxed);
}

void nw_audio_meters(const NwAudioEngine *engine, float *left, float *right) {
    if (left) {
        *left = engine ? atomic_load_explicit(&engine->meter_l, memory_order_relaxed) : 0.0f;
    }
    if (right) {
        *right = engine ? atomic_load_explicit(&engine->meter_r, memory_order_relaxed) : 0.0f;
    }
}
