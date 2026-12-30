// Native endpoint adapters own their stream and may only copy samples through
// this bounded queue. The variable-size callbacks do not run the model or do I/O.
#pragma once
#include <stdint.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char id[1024], name[1024], driver[512];
    unsigned input, preferred;
} Endpoint;

typedef struct {
    Endpoint *items;
    size_t count, capacity;
    int failed;
} Endpoints;

typedef struct { float left, right; } Frame;
typedef struct Stream Stream;

struct Stream {
    void *backend;
    Stream *monitor;
    size_t capacity;
    Frame *pcm;
    uint64_t *times;
    _Alignas(8) atomic_uint_fast64_t read, written;
    atomic_uint_fast64_t missing, dropped;
    atomic_uint_fast64_t last;
    atomic_bool failed, started;
    int input, live, playing;
    bool processed;
    size_t initial_frames;
    double phase;
    void *wake;
    atomic_bool waiting;
};

uint64_t audio_ticks(void);
void audio_wait_ms(unsigned ms);
Endpoint *audio_add(Endpoints *list, int input, int preferred);
int audio_discover(Endpoints *list, const char *required_output);
int audio_start(Stream *s, const char *id);
void audio_stop(Stream *s);
void audio_capture(Stream *s, const void *in, size_t n, unsigned channels);
void audio_playback(Stream *s, void *out, size_t n, unsigned channels);

#if defined(__APPLE__) || defined(ORVIA_TEST_TRACE)
typedef struct AudioTrace AudioTrace;
AudioTrace *audio_trace_new(const char *setting);
void audio_trace_worker(AudioTrace *t, const Stream *s, bool running, bool deadline);
void audio_trace_callback(AudioTrace *t, const Stream *s, const float *samples, uint32_t count, uint32_t channels);
void audio_trace_finish(AudioTrace *t, bool input);
#endif
