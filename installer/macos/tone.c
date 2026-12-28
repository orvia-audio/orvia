// Inject a reference into the 16-channel test loop and measure the two-channel
// loop independently of Orvia's own meters. Never select a system default.
#include "../../platform/audio.h"
#include <math.h>
#include <stdio.h>

uint64_t orvia_audio_open(const char *, size_t, uint32_t, uint32_t, uint64_t);
uint64_t orvia_audio_push(uint64_t, const void *, size_t);
uint64_t orvia_audio_pull(uint64_t, void *, size_t, uint32_t);
void orvia_audio_close(uint64_t);

static const char source[] = "BlackHole16ch_UID", receiver[] = "BlackHole2ch_UID";

static int present(void) {
    Endpoints list = {0};
    int mask = 0;
    if (audio_discover(&list, NULL)) {
        for (size_t i = 0; i < list.count; ++i) {
            const Endpoint *d = &list.items[i];
            if (strcmp(d->id, source) == 0) mask |= d->input ? 1 : 2;
            if (strcmp(d->id, receiver) == 0) mask |= d->input ? 4 : 8;
        }
    }
    free(list.items);
    return mask == 15;
}

static int measure(uint64_t playback, uint64_t capture) {
    enum { rate = 48000, chunk = 4800 };
    Frame tone[chunk], result[chunk];
    for (int i = 0; i < chunk; ++i) {
        float value = 0.25 * sin(i * 440 * (2 * M_PI / rate));
        tone[i] = (Frame){value, value};
    }
    uint64_t deadline = audio_ticks() + 7000;
    int n = 0, crossings = 0;
    size_t cursor = 0;
    double sum = 0;
    float previous = 0;
    while (n < 3 * rate && audio_ticks() < deadline) {
        cursor += orvia_audio_push(playback, tone + cursor, 2 * (chunk - cursor));
        if (cursor == chunk) cursor = 0;
        size_t got = orvia_audio_pull(capture, result, 2 * chunk, 0);
        for (size_t i = 0; i < got && n < 3 * rate; ++i, ++n) {
            float x = result[i].left;
            if (n >= rate) {
                sum += x * x;
                if (previous <= 0 && x > 0) ++crossings;
            }
            previous = x;
        }
        audio_wait_ms(10);
    }
    if (n < 3 * rate) return 2;
    double amplitude = sqrt(sum / rate);
    fprintf(stderr, "Receiver: %.1f Hz, amplitude %.5f\n", crossings / 2.0, amplitude);
    if (abs(crossings - 880) > 12 || !(amplitude > .005 && amplitude < .5)) return 3;
    printf("%.7f\n", amplitude);
    return 0;
}

int main(int argc, char **argv) {
    if (!present()) return 1;
    if (argc == 2 && strcmp(argv[1], "--check") == 0) return 0;
    uint64_t out = orvia_audio_open(source, strlen(source), 0, 0, 0);
    uint64_t in = orvia_audio_open(receiver, strlen(receiver), 1, 0, 0);
    int result = out && in ? measure(out, in) : 4;
    orvia_audio_close(in);
    orvia_audio_close(out);
    return result;
}
