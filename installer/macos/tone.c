// Exercise only the disposable BlackHole devices. Use the native IOProc
// interface so neither injection nor observation depends on Orvia's queue,
// its audio backend, or a user-space timer feeding the device.
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { rate = 48000, cycle = 1200, windows = 4, span = 2 * rate, total = rate + windows * span };
typedef struct { float left, right; } Frame;
static float tone[cycle];
static AudioObjectID ids[2];

static uint64_t ticks(void) {
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000000;
}

static const char source[] = "BlackHole16ch_UID", receiver[] = "BlackHole2ch_UID";

// Core Audio reports a client-specific buffer size on the hosted Macs.
// Observe the device defaults here and compare with the actual engine
// callback sizes. Never force a larger period just for the probe.
static UInt32 periods[2];
enum Phase { verify, remember, discover };

static int check_periods(enum Phase phase) {
    const char *devices[] = {source, receiver};
    const AudioObjectPropertyAddress translate = {
        kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain
    };
    const AudioObjectPropertyAddress period = {
        kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain
    };
    const char *host = getenv("RUNNER_ENVIRONMENT");
    if (!host || strcmp(host, "github-hosted")) return 0;
    for (int i = 0; i < 2; ++i) {
        CFStringRef uid = CFStringCreateWithCString(NULL, devices[i], kCFStringEncodingUTF8);
        if (!uid) return 0;
        AudioObjectID id = kAudioObjectUnknown;
        UInt32 size = sizeof(id);
        OSStatus status = AudioObjectGetPropertyData(kAudioObjectSystemObject, &translate, sizeof(uid), &uid, &size, &id);
        CFRelease(uid);
        if (status != noErr || id == kAudioObjectUnknown) return 0;
        if (phase != verify) ids[i] = id;
        const AudioObjectPropertyAddress freq = {
            kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain
        };
        Float64 hz = 0;
        size = sizeof(hz);
        if (ids[i] != id || AudioObjectGetPropertyData(id, &freq, 0, NULL, &size, &hz) != noErr || hz != rate)
            return 0;
        UInt32 frames = 0;
        size = sizeof(frames);
        if (AudioObjectGetPropertyData(id, &period, 0, NULL, &size, &frames) != noErr || !frames) return 0;
        fprintf(stderr, "%s period: %u frames\n", devices[i], (unsigned)frames);
        if (phase == remember) periods[i] = frames;
        if (phase == verify && frames != periods[i]) return 0;
    }
    return 1;
}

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
    int crossings = 0, clean = 0;
    double energy = 0;
    for (int i = 0; i < windows; ++i) {
        Reading r = readings[i];
        crossings += r.crossings;
        energy += r.energy;
        double level = sqrt(r.energy / rate);
        fprintf(stderr, "%s window %d: %.1f Hz, amplitude %.5f, longest near-silence %.2f ms\n",
                label, i + 1, r.crossings / 2.0, level, r.longest / 48.0);
        if (abs(r.crossings - 880) <= 12 && fabs(level / expected - 1) <= .05 && r.longest < 48)
            ++clean;
    }
    double hz = crossings / (2.0 * windows);
    double level = sqrt(energy / (rate * windows));
    fprintf(stderr, "%s: %.2f Hz, amplitude %.5f, %d/%d clean windows\n", label, hz, level, clean, windows);
    if (clean != windows) fprintf(stderr, "::warning::%s had an interrupted or out-of-range window\n", label);
    if (clean != windows) return 0;
    return level;
}

typedef struct {
    int frames;
    Reading left[windows], right[windows];
    Frame previous;
    double next;
    uint64_t previous_ms, interval, late_at, quiet_at;
    unsigned jumps, longest, quiet;
} Trace;

static void add_sample(Trace *t, Frame sample) {
    // Allow one second for CoreAudio to start both streams.
    if (t->frames >= rate) {
        if (fabsf(sample.left)<.0001f && fabsf(sample.right)<.0001f) {
            if (++t->quiet > t->longest) {
                t->longest = t->quiet;
                t->quiet_at = t->previous_ms;
            }
        } else t->quiet = 0;
        int slot = (t->frames - rate) / span;
        if (slot && (t->frames - rate) % span == 0) {
            // Don't split an interruption between adjacent windows.
            t->left[slot].quiet = t->left[slot-1].quiet;
            t->right[slot].quiet = t->right[slot-1].quiet;
        }
        observe(&t->left[slot], t->previous.left, sample.left);
        observe(&t->right[slot], t->previous.right, sample.right);
    }
    ++t->frames;
    t->previous = sample;
}

static int has_gap(const Trace *t) {
    for (int i = 0; i < windows; ++i)
        if (t->left[i].longest >= 48 || t->right[i].longest >= 48) return 1;
    return 0;
}

typedef struct {
    AudioObjectID device;
    AudioDeviceIOProcID proc;
    UInt32 channels;
    unsigned cursor;
    atomic_bool generate, recording, failed, active;
    Trace trace;
} Loop;

static int valid(const AudioBufferList *list, UInt32 channels) {
    return list && list->mNumberBuffers == 1 && list->mBuffers[0].mNumberChannels == channels &&
           list->mBuffers[0].mData && list->mBuffers[0].mDataByteSize % (channels * sizeof(float)) == 0;
}

// Core Audio owns the buffers. Only this thread touches the trace between
// the acquire of recording=true and the release of recording=false.
static OSStatus callback(AudioObjectID id, const AudioTimeStamp *now, const AudioBufferList *input,
                         const AudioTimeStamp *stamp, AudioBufferList *output,
                         const AudioTimeStamp *out_stamp, void *context) {
    (void)now;
    (void)out_stamp;
    Loop *loop = context;
    UInt32 channels = loop->channels;
    if (id != loop->device || !valid(input, channels) || !valid(output, channels) ||
        !(stamp->mFlags & kAudioTimeStampSampleTimeValid)) {
        atomic_store(&loop->failed, true);
        return kAudioHardwareUnspecifiedError;
    }
    AudioBuffer *dst = &output->mBuffers[0];
    memset(dst->mData, 0, dst->mDataByteSize);
    if (atomic_load(&loop->generate)) {
        float *out = dst->mData;
        for (size_t i = 0; i < dst->mDataByteSize / sizeof(float); i += channels) {
            out[i] = out[i+1] = tone[loop->cursor];
            loop->cursor = (loop->cursor + 1) % cycle;
        }
    }
    if (atomic_load(&loop->recording)) {
        Trace *t = &loop->trace;
        const AudioBuffer *src = &input->mBuffers[0];
        const float *in = src->mData;
        size_t frames = src->mDataByteSize / (channels * sizeof(float));
        uint64_t ms = ticks();
        if (t->frames) {
            if (t->frames >= rate && stamp->mSampleTime != t->next) ++t->jumps;
            if (ms - t->previous_ms > t->interval) {
                t->interval = ms - t->previous_ms;
                t->late_at = ms;
            }
        }
        t->previous_ms = ms;
        t->next = stamp->mSampleTime + frames;
        for (size_t i = 0; i < frames && t->frames < total; ++i, in += channels)
            add_sample(t, (Frame){in[0], in[1]});
        if (t->frames == total) atomic_store(&loop->recording, false);
    }
    atomic_store_explicit(&loop->active, true, memory_order_relaxed);
    return noErr;
}

static int start(Loop *loop, bool generate) {
    atomic_store(&loop->generate, generate);
    return AudioDeviceCreateIOProcID(loop->device, callback, loop, &loop->proc) == noErr &&
           AudioDeviceStart(loop->device, loop->proc) == noErr;
}

static void stop(Loop *loop) {
    if (loop->proc) {
        AudioDeviceStop(loop->device, loop->proc);
        AudioDeviceDestroyIOProcID(loop->device, loop->proc);
    }
}

static void report(const char *name, const Trace *t) {
    fprintf(stderr, "%s: %u sample-time jumps, longest callback interval %llu ms at %llu, "
            "longest stereo near-silence %.2f ms at %llu\n",
            name, t->jumps, t->interval, t->late_at, t->longest / 48.0, t->quiet_at);
}

enum { pass, incomplete, interrupted_capture, bad_signal };

// A recording clock jump can invalidate a take. An isolated receiver
// gap on a continuous clock during playback must never trigger a retry.
static int classify(const Trace *before, const Trace *after, int gain, int in_range) {
    if (has_gap(before)) return interrupted_capture;
    if (has_gap(after)) return !gain || after->jumps ? interrupted_capture : bad_signal;
    if (!in_range) return bad_signal;
    if (before->jumps || after->jumps) return interrupted_capture;
    return pass;
}

static int measure(Loop *source_loop, Loop *receiver_loop, int gain) {
    if (!check_periods(verify)) return incomplete;
    Trace *before = &source_loop->trace, *after = &receiver_loop->trace;
    *before = (Trace){0};
    *after = (Trace){0};
    uint64_t previous = ticks(), longest = 0, late_at = 0;
    const uint64_t deadline = previous + 15000;
    atomic_store(&source_loop->recording, true);
    atomic_store(&receiver_loop->recording, true);
    while (atomic_load(&source_loop->recording) || atomic_load(&receiver_loop->recording)) {
        if (ticks() >= deadline || atomic_load(&source_loop->failed) || atomic_load(&receiver_loop->failed)) {
            fprintf(stderr, "Incomplete native Core Audio capture\n");
            return incomplete;
        }
        // A scheduling witness outside the engine. This thread neither
        // feeds nor drains audio, and its timing never excuses a failed take.
        usleep(10000);
        uint64_t now = ticks();
        if (now - previous > longest) {
            longest = now - previous;
            late_at = now;
        }
        previous = now;
    }
    fprintf(stderr, "Probe: longest 10 ms sleep %llu ms at %llu\n", longest, late_at);
    report("Source", before);
    report("Receiver", after);
    double in_left = analyze("Source L", before->left, .25);
    double in_right = analyze("Source R", before->right, .25);
    double expected = gain ? gain / 400.0 : .25;
    double out_left = analyze("Receiver L", after->left, expected);
    double out_right = analyze("Receiver R", after->right, expected);
    int result = classify(before, after, gain, in_left && in_right && out_left && out_right);
    if (gain && result == pass) {
        printf("%.7f\n", (out_left + out_right) / 2);
        fflush(stdout);
    }
    return result;
}

enum { unstable_control = 7 };

// Keep the measuring clients open across both controls and both gains.
// A second process supplies the receiver tone for the second control,
// exercising the same number of clients as the packaged application.
static int preflight(Loop *a, Loop *b, const char *label, int *interruptions) {
    int needed = 1;
    for (int attempt = 1; needed; ++attempt) {
        fprintf(stderr, "Control: %s, engine not running, take %d\n", label, attempt);
        int control = measure(a, b, 0);
        if (control == pass) {
            --needed;
            continue;
        }
        if (control != interrupted_capture) return control;
        fprintf(stderr, "::warning::Direct control interrupted without Orvia\n");
        if (++(*interruptions) >= 2) return unstable_control;
        // After an interruption require sustained recovery over the
        // duration of both gain measurements before starting the app.
        needed = 2;
    }
    return pass;
}

static int peer(Loop *a, Loop *b) {
    // Open both endpoints, writing silence to the source. No Orvia code
    // or inter-device audio queue participates in this reference.
    if (!start(a, false) || !start(b, true)) return 4;
    puts("peer ready");
    fflush(stdout);
    int command;
    if (scanf("%d", &command) != 1 || command != 0) return 5;
    if (!atomic_load(&a->active) || !atomic_load(&b->active) ||
        atomic_load(&a->failed) || atomic_load(&b->failed)) return incomplete;
    return check_periods(verify) ? pass : 6;
}

static int session(Loop *a, Loop *b) {
    if (!start(a, true) || !start(b, true)) return 4;
    int interruptions = 0;
    int result = preflight(a, b, "direct Core Audio on both devices", &interruptions);
    if (result != pass) return result;
    atomic_store(&b->generate, false);
    puts("start peer");
    fflush(stdout);
    int request;
    if (scanf("%d", &request) != 1 || request != 1) return 5;
    result = preflight(a, b, "separate Core Audio sender", &interruptions);
    if (result != pass) return result;
    puts("ready");
    fflush(stdout);
    for (int gain = 100; gain >= 50; gain -= 50) {
        int command;
        if (scanf("%d", &command) != 1 || command != gain) return 5;
        result = interrupted_capture;
        for (int attempt = 1; attempt <= 3 && result == interrupted_capture; ++attempt) {
            fprintf(stderr, "Gain %d%%, complete take %d\n", gain, attempt);
            result = measure(a, b, gain);
            if (result == interrupted_capture)
                fprintf(stderr, "::warning::Source gap or discontinuous Core Audio sample time\n");
        }
        if (result != pass) return result;
    }
    return check_periods(verify) ? 0 : 6;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--check") == 0) return check_periods(discover) ? 0 : 1;
    if (argc != 2 || (strcmp(argv[1], "--session") && strcmp(argv[1], "--peer"))) return 5;
    if (!check_periods(remember)) return 6;
    for (int i = 0; i < cycle; ++i) tone[i] = .25 * sin(i * 440 * (2 * M_PI / rate));
    Loop a = {.device = ids[0], .channels = 16}, b = {.device = ids[1], .channels = 2};
    if (!strcmp(argv[1], "--peer")) {
        int result = peer(&a, &b);
        stop(&b);
        stop(&a);
        return result;
    }
    int result = session(&a, &b);
    if (result == unstable_control) {
        stop(&b);
        stop(&a);
        puts("unstable control");
        return result;
    }
    // Keep injecting until the worker stops. Otherwise the diagnostic
    // trace would report shutdown silence as the longest interruption.
    if (result) {
        printf("failed %d\n", result);
        fflush(stdout);
    }
    int command;
    if (scanf("%d", &command) != 1 || command != 0) result = 5;
    else if (!atomic_load(&b.generate) && (result == interrupted_capture || result == bad_signal)) {
        // The controller has waited for the engine to exit. Use the same
        // clients to bracket the failure without changing its verdict.
        atomic_store(&b.generate, true);
        fprintf(stderr, "Control: direct Core Audio after engine exit, original failure %d\n", result);
        int control = measure(&a, &b, 0);
        fprintf(stderr, "Post-failure control: %s (status %d)\n", control == pass ? "clean" : "failed", control);
    }
    stop(&b);
    stop(&a);
    return result;
}
