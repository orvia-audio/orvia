// Miniaudio 0.11.26 is pinned by tools/prepare.py. Use only the native
// backend, with explicit IDs. Never allow a null-device or speaker fallback.
#include "audio.h"
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MA_NO_GENERATION
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#ifdef _WIN32
#define MA_ENABLE_WASAPI
#else
#define MA_ENABLE_COREAUDIO
#endif
#define MINIAUDIO_IMPLEMENTATION
#include "vendor/miniaudio.h"
#if defined(__APPLE__) && !defined(ORVIA_PRESERVE_COREAUDIO_PERIOD)
#error "Run python3 tools/prepare.py to prepare the macOS audio backend"
#endif

#ifndef _WIN32
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <pthread/qos.h>
void *audio_begin_activity(void);
void audio_end_activity(void *token);

// Opt-in callback diagnostics. Each device has a single writer. Report only
// counts and monotonic times after uninit, never samples or device names.
typedef struct {
    uint64_t last, interval, late_at, quiet, longest, quiet_at, frames;
    uint64_t progress, advanced_at, stall, stall_at;
    uint32_t smallest, largest;
    bool audible;
} Timing;

typedef struct {
    ma_device device;
    void *activity;
    pthread_override_t priority;
    Timing timing;
    atomic_bool recording;
    uint64_t missing, dropped;
    bool trace, measured, deadline;
} AppleDevice;

static void trace_worker(Stream *s, bool running) {
    AppleDevice *apple=s->backend;
    if (!apple->trace) return;
    // The devices shut down sequentially after the worker has returned.
    // Exclude the resulting playback starvation from the trace.
    atomic_store(&apple->recording,running);
    if (!running) {
        apple->measured=true;
        apple->missing=atomic_load(&s->missing);
        apple->dropped=atomic_load(&s->dropped);
    }
}

// This dedicated worker processes 480 frames at 48 kHz. Request 1 ms
// of CPU time in a 2 ms window per block. The device callbacks keep their
// own policies and never wait for this thread. All units here are absolute
// Mach ticks, including on Apple silicon where one tick is not 1 ns.
static bool request_deadline(void) {
    mach_timebase_info_data_t clock;
    if (mach_timebase_info(&clock)!=KERN_SUCCESS || !clock.numer) return false;
    const uint64_t ms=1000000ull*clock.denom/clock.numer;
    if (!ms || ms>UINT32_MAX/10) return false;
    thread_time_constraint_policy_data_t policy={
        .period=(uint32_t)(10*ms), .computation=(uint32_t)ms,
        .constraint=(uint32_t)(2*ms), .preemptible=TRUE
    };
    return thread_policy_set(pthread_mach_thread_np(pthread_self()),THREAD_TIME_CONSTRAINT_POLICY,
                             (thread_policy_t)&policy,THREAD_TIME_CONSTRAINT_POLICY_COUNT)==KERN_SUCCESS;
}

void orvia_audio_worker(uint64_t input, uint64_t output, uint32_t running) {
    AppleDevice *apple=((Stream*)input)->backend;
    if (running) {
        apple->activity=audio_begin_activity();
        apple->deadline=request_deadline();
        if (!apple->deadline)
            apple->priority=pthread_override_qos_class_start_np(pthread_self(),QOS_CLASS_USER_INTERACTIVE,0);
    } else if (apple->deadline) {
        thread_standard_policy_data_t standard={0};
        thread_policy_set(pthread_mach_thread_np(pthread_self()),THREAD_STANDARD_POLICY,
                          (thread_policy_t)&standard,THREAD_STANDARD_POLICY_COUNT);
    } else if (apple->priority) {
        pthread_override_qos_class_end_np(apple->priority);
        apple->priority=NULL;
    }
    trace_worker((Stream*)input,running!=0);
    trace_worker((Stream*)output,running!=0);
    if (!running && apple->activity) {
        audio_end_activity(apple->activity);
        apple->activity=NULL;
    }
}

static void observe_callback(Timing *t, const Stream *s, const float *samples,
                             uint32_t count, uint32_t channels) {
    uint64_t now=atomic_load(&s->last);
    uint64_t progress=atomic_load_explicit(s->input ? &s->read : &s->written,memory_order_relaxed);
    if (t->advanced_at && now-t->advanced_at>t->stall) {
        t->stall=now-t->advanced_at;
        t->stall_at=now;
    }
    if (progress!=t->progress) {
        t->progress=progress;
        t->advanced_at=now;
    }
    if (t->last && now-t->last > t->interval) {
        t->interval = now-t->last;
        t->late_at = now;
    }
    t->last=now;
    t->frames+=count;
    if (!t->smallest || count<t->smallest) t->smallest=count;
    if (count>t->largest) t->largest=count;
    if (!channels) return;
    for (uint32_t i=0; i<count; ++i) {
        if (samples && (fabsf(samples[i*channels])>=.0001f ||
                        fabsf(samples[i*channels+(channels>1)])>=.0001f)) {
            t->audible=true;
            t->quiet=0;
        } else if (t->audible && ++t->quiet>t->longest) {
            t->longest=t->quiet;
            t->quiet_at=now;
        }
    }
}

int audio_discover(Endpoints *list, const char *required_output) {
    (void)required_output;
    ma_context ctx;
    if (ma_context_init(NULL,0,NULL,&ctx)!=MA_SUCCESS) return 0;
    ma_device_info *devices[2];
    ma_uint32 counts[2];
    ma_result result=ma_context_get_devices(&ctx,&devices[0],&counts[0],&devices[1],&counts[1]);
    if (result==MA_SUCCESS) {
        for (int input=0;input<2;++input) {
            for (ma_uint32 i=0;i<counts[input];++i) {
                const ma_device_info *info=&devices[input][i];
                Endpoint *item=audio_add(list,input,info->isDefault);
                if (!item) break;
                snprintf(item->name,sizeof(item->name),"%s",info->name);
                snprintf(item->id,sizeof(item->id),"%s",info->id.coreaudio);
            }
        }
    }
    ma_context_uninit(&ctx);
    return result==MA_SUCCESS;
}
#endif

static void callback(ma_device *device, void *out, const void *in, ma_uint32 frames) {
    Stream *s=device->pUserData;
    if (s->input) audio_capture(s,in,frames,device->capture.channels);
    else audio_playback(s,out,frames,device->playback.channels);
#ifndef _WIN32
    AppleDevice *apple=(AppleDevice*)device;
    if (apple->trace && atomic_load(&apple->recording)) observe_callback(&apple->timing,s,s->input ? in : out,frames,
        s->input ? device->capture.channels : device->playback.channels);
#endif
}

static void changed(const ma_device_notification *n) {
    Stream *s=n->pDevice->pUserData;
    if (n->type==ma_device_notification_type_stopped ||
        n->type==ma_device_notification_type_interruption_began ||
        n->type==ma_device_notification_type_rerouted) atomic_store(&s->failed,true);
}

int audio_start(Stream *s, const char *name) {
    ma_device_id id={0};
#ifdef _WIN32
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,name,-1,id.wasapi,64)) return 0;
#else
    if (strlen(name)>=sizeof(id.coreaudio)) return 0;
    strcpy(id.coreaudio,name);
#endif
    ma_device_config config=ma_device_config_init(s->input ? ma_device_type_capture : ma_device_type_playback);
    config.sampleRate=48000;
    config.noFixedSizedCallback=MA_TRUE;
#ifdef _WIN32
    config.periodSizeInFrames=480;
    config.wasapi.noAutoStreamRouting=MA_TRUE;
#endif
    // Leave channel counts at zero to expose native device lanes to audio.c.
    config.dataCallback=callback;
    config.notificationCallback=changed;
    config.pUserData=s;
    if (s->input) {
        config.capture.pDeviceID=&id;
        config.capture.format=ma_format_f32;
    } else {
        config.playback.pDeviceID=&id;
        config.playback.format=ma_format_f32;
    }
#ifdef _WIN32
    ma_device *device=calloc(1,sizeof(*device));
    if (!device) return 0;
#else
    AppleDevice *apple=calloc(1,sizeof(*apple));
    if (!apple) return 0;
    const char *trace=getenv("ORVIA_AUDIO_TRACE");
    apple->trace=trace && !strcmp(trace,"1");
    ma_device *device=&apple->device;
#endif
    if (ma_device_init(NULL,&config,device)!=MA_SUCCESS) { free(device); return 0; }
    s->backend=device;
    return ma_device_start(device)==MA_SUCCESS;
}

void audio_stop(Stream *s) {
    ma_device_uninit(s->backend);
#ifndef _WIN32
    AppleDevice *apple=s->backend;
    if (apple->measured) {
        if (s->input) fprintf(stderr,"Engine worker deadline request: %s\n",apple->deadline ? "accepted" : "fallback");
        const Timing *t=&apple->timing;
        fprintf(stderr, "Engine %s: %llu frames, callbacks %u..%u, longest interval %llu ms at %llu, "
                "worker progress interval %llu ms at %llu, longest near-silence after start %.2f ms at %llu, "
                "missing %llu, dropped %llu\n",
                s->input ? "capture" : "playback", t->frames, t->smallest, t->largest, t->interval,
                t->late_at, t->stall, t->stall_at, t->longest/48.0, t->quiet_at,
                apple->missing, apple->dropped);
    }
#endif
    free(s->backend);
}
