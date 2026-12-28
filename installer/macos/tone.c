// Inject a reference into the 16-channel test loop and measure the two-channel
// loop independently of Orvia's own meters. Never select a system default.
#include "../../platform/audio.h"
#include <math.h>
#include <stdio.h>

uint64_t orvia_audio_open(const char *, size_t, uint32_t, uint32_t, uint64_t);
uint64_t orvia_audio_push(uint64_t, const void *, size_t);
uint64_t orvia_audio_pull(uint64_t, void *, size_t, uint32_t);
uint64_t orvia_audio_counter(uint64_t, uint32_t);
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

enum { rate = 48000, chunk = 4800, windows = 4, span = 2 * rate };

// Count silence separately. A buffer of zeroes loses crossings without
// changing the pitch of the samples that arrived. Include every window
// in the totals, including any that do not pass the individual checks.
typedef struct {
    int crossings, quiet, longest;
    double energy;
} Reading;

static void observe(Reading *r, float previous, float value) {
    r->energy += (double)value * value;
    if (previous <= 0 && value > 0) ++r->crossings;
    r->quiet = fabsf(value) < .0001f ? r->quiet + 1 : 0;
    if (r->quiet > r->longest) r->longest = r->quiet;
}

static double analyze(const char *label, const Reading readings[windows], double expected) {
    int crossings = 0, clean = 0, valid = 1;
    double energy = 0;
    for (int i = 0; i < windows; ++i) {
        Reading r = readings[i];
        crossings += r.crossings;
        energy += r.energy;
        double level = sqrt(r.energy / rate);
        fprintf(stderr, "%s window %d: %.1f Hz, amplitude %.5f, longest near-silence %.2f ms\n",
                label, i + 1, r.crossings / 2.0, level, r.longest / 48.0);
        if (abs(r.crossings - 880) > 12 || !(fabs(level / expected - 1) <= .05)) valid = 0;
        else if (r.longest < 48) ++clean;
    }
    double hz = crossings / (2.0 * windows);
    double level = sqrt(energy / (rate * windows));
    fprintf(stderr, "%s: %.2f Hz, amplitude %.5f, %d/%d clean windows\n", label, hz, level, clean, windows);
    if (clean != windows) fprintf(stderr, "::warning::%s had an interrupted or out-of-range window\n", label);
    if (!valid || clean < windows - 1) return 0;
    return level;
}

enum { total = rate + span * windows, dropped = 2 };

typedef struct {
    int frames;
    Reading left[windows], right[windows];
    Frame previous;
} Trace;

static void add_sample(Trace *t, Frame sample) {
    // Allow one second for CoreAudio to start both streams.
    if (t->frames >= rate) {
        int slot = (t->frames - rate) / span;
        observe(&t->left[slot], t->previous.left, sample.left);
        observe(&t->right[slot], t->previous.right, sample.right);
    }
    ++t->frames;
    t->previous = sample;
}

static void receive(Trace *t, uint64_t stream) {
    Frame result[chunk];
    size_t got = orvia_audio_pull(stream, result, 2 * chunk, 0);
    for (size_t i = 0; i < got && t->frames < total; ++i) add_sample(t, result[i]);
}

// Record the injected signal as well as the receiver. This distinguishes
// gaps already present at the input from changes introduced later.
static int measure(uint64_t playback, uint64_t reference, uint64_t capture, double expected) {
    Frame tone[chunk];
    for (int i = 0; i < chunk; ++i) {
        float value = 0.25 * sin(i * 440 * (2 * M_PI / rate));
        tone[i] = (Frame){value, value};
    }
    uint64_t deadline = audio_ticks() + 15000;
    size_t cursor = 0;
    Trace before = {0}, after = {0};
    while ((before.frames < total || after.frames < total) && audio_ticks() < deadline) {
        cursor += orvia_audio_push(playback, tone + cursor, 2 * (chunk - cursor));
        if (cursor == chunk) cursor = 0;
        receive(&before, reference);
        receive(&after, capture);
        audio_wait_ms(10);
    }
    if (before.frames != total || after.frames != total ||
        orvia_audio_counter(reference, dropped) || orvia_audio_counter(capture, dropped)) {
        fprintf(stderr, "Incomplete test capture: source %d, receiver %d of %d frames\n",
                before.frames, after.frames, total);
        return 2;
    }
    double in_left = analyze("Source L", before.left, .25);
    double in_right = analyze("Source R", before.right, .25);
    double out_left = analyze("Receiver L", after.left, expected);
    double out_right = analyze("Receiver R", after.right, expected);
    if (in_left == 0 || in_right == 0 || out_left == 0 || out_right == 0) return 3;
    printf("%.7f\n", (out_left + out_right) / 2);
    return 0;
}

int main(int argc, char **argv) {
    if (!present()) return 1;
    if (argc == 2 && strcmp(argv[1], "--check") == 0) return 0;
    if (argc != 2 || (strcmp(argv[1], "100") && strcmp(argv[1], "50"))) return 5;
    double expected = strcmp(argv[1], "100") == 0 ? .25 : .125;
    uint64_t out = orvia_audio_open(source, strlen(source), 0, 0, 0);
    uint64_t ref = orvia_audio_open(source, strlen(source), 1, 0, 0);
    uint64_t in = orvia_audio_open(receiver, strlen(receiver), 1, 0, 0);
    int result = out && ref && in ? measure(out, ref, in, expected) : 4;
    orvia_audio_close(in);
    orvia_audio_close(ref);
    orvia_audio_close(out);
    return result;
}
