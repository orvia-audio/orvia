#ifdef __linux__
#define _POSIX_C_SOURCE 200809L
#endif
#include "audio.h"
#include <math.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#include <errno.h>
#endif

enum {
    BLOCK = 480, FRAMES_PER_MS = BLOCK/10, STALL_MS = 100,
    INPUT_LIMIT = STALL_MS*FRAMES_PER_MS, OUTPUT_LIMIT = 2*INPUT_LIMIT
};
_Static_assert(sizeof(Frame) == 8 && ATOMIC_LLONG_LOCK_FREE == 2, "real-time queue requires lock-free counters");

#ifndef __APPLE__
#ifdef _WIN32
#include <avrt.h>
// MMCSS registrations belong to the calling thread. Only the dedicated
// audio worker enters this scope, never the UI or either device callback.
static thread_local HANDLE audio_task;
#endif

void orvia_audio_worker(uint64_t input, uint64_t output, uint32_t running) {
    (void)input;
    (void)output;
#ifdef _WIN32
    if (running && !audio_task) {
        DWORD index = 0;
        audio_task = AvSetMmThreadCharacteristicsW(L"Audio", &index);
    } else if (!running && audio_task && AvRevertMmThreadCharacteristics(audio_task)) {
        audio_task = NULL;
    }
#else
    (void)running;
#endif
}
#endif

uint64_t audio_ticks(void) {
#ifdef ORVIA_TEST_TIME
    if (ORVIA_TEST_TIME) return ORVIA_TEST_TIME;
#endif
#ifdef _WIN32
    // The system tick can be coarser than an entire processor block.
    // Split the seconds off before scaling to avoid a long-uptime overflow.
    LARGE_INTEGER counter, frequency;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    const uint64_t ticks = (uint64_t)counter.QuadPart;
    const uint64_t hz = (uint64_t)frequency.QuadPart;
    return (ticks/hz)*1000 + (ticks%hz)*1000/hz;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec/1000000;
#endif
}

void audio_wait_ms(unsigned ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec t = {ms/1000, (ms%1000)*1000000};
    while (nanosleep(&t, &t) < 0 && errno == EINTR) {}
#endif
}

#ifdef _WIN32
static void *new_wake(void) { return CreateEventW(NULL, FALSE, FALSE, NULL); }
static void notify(void *w) { SetEvent(w); }
static void wait_for(void *w) { WaitForSingleObject(w, 15); }
static void free_wake(void *w) { CloseHandle(w); }
#elif defined(__APPLE__)
#include <dispatch/dispatch.h>
static void *new_wake(void) { return dispatch_semaphore_create(0); }
static void notify(void *w) { dispatch_semaphore_signal(w); }
static void wait_for(void *w) {
    dispatch_semaphore_wait(w, dispatch_time(DISPATCH_TIME_NOW, 15000000));
}
static void free_wake(void *w) { dispatch_release((dispatch_semaphore_t)w); }
#else
#include <semaphore.h>
static void *new_wake(void) {
    sem_t *w=malloc(sizeof(*w));
    if (w && sem_init(w,0,0)) { free(w); return NULL; }
    return w;
}
static void notify(void *w) { sem_post(w); }
static void wait_for(void *w) {
    struct timespec end;
    clock_gettime(CLOCK_REALTIME,&end);
    end.tv_nsec += 15000000;
    if (end.tv_nsec >= 1000000000) { ++end.tv_sec; end.tv_nsec -= 1000000000; }
    while (sem_timedwait(w,&end)<0 && errno==EINTR) {}
}
static void free_wake(void *w) { sem_destroy(w); free(w); }
#endif

Endpoint *audio_add(Endpoints *list, int input, int preferred) {
    if (list->count == list->capacity) {
        size_t n = list->count ? list->count*2 : 8;
        if (n > 8192) { list->failed = 1; return NULL; }
        Endpoint *p = realloc(list->items, n*sizeof(*p));
        if (!p) { list->failed = 1; return NULL; }
        list->items = p;
        list->capacity = n;
    }
    Endpoint *item = &list->items[list->count++];
    *item = (Endpoint){.input=input,.preferred=preferred};
    return item;
}

void orvia_audio_list_free(uint64_t ptr) {
    Endpoints *list = (Endpoints*)ptr;
    if (list) { free(list->items); free(list); }
}

uint64_t orvia_audio_list(const char *output, size_t len) {
    char id[1024];
    if (len >= sizeof(id) || (len && memchr(output,0,len))) return 0;
    if (len) memcpy(id,output,len);
    id[len]=0;
    Endpoints *list = calloc(1,sizeof(*list));
    if (!list) return 0;
    if (!audio_discover(list,id) || list->failed) {
        orvia_audio_list_free((uint64_t)list);
        return 0;
    }
    return (uint64_t)list;
}

uint32_t orvia_audio_item(uint64_t ptr, uint64_t index, char *id, size_t ni,
                          char *name, size_t nn, char *driver, size_t nd) {
    const Endpoints *list = (Endpoints*)ptr;
    if (!list || index >= list->count) return 0;
    const Endpoint *item = &list->items[index];
    if (ni < sizeof(item->id) || nn < sizeof(item->name) || nd < sizeof(item->driver)) return 0;
    memcpy(id, item->id, sizeof(item->id));
    memcpy(name, item->name, sizeof(item->name));
    memcpy(driver, item->driver, sizeof(item->driver));
    return 1 + 2*item->input + 4*item->preferred;
}

// Keep the device's native channels at the callback boundary. An interface
// can expose numbered inputs instead of speaker positions. Always take the
// first pair, and duplicate a mono source into both lanes.
static void read_frames(Frame *out, const void *src, size_t n, unsigned channels) {
    if (!src) memset(out,0,n*sizeof(Frame));
    else if (channels == 2) memcpy(out,src,n*sizeof(Frame));
    else {
        const float *in = src;
        for (size_t i=0; i<n; ++i, in+=channels)
            out[i] = (Frame){in[0], in[channels>1]};
    }
}

static size_t enqueue(Stream *s, const void *src, size_t count, unsigned channels, uint64_t now) {
    const uint64_t w = atomic_load_explicit(&s->written,memory_order_relaxed);
    const size_t free_count = s->capacity - (size_t)(w-atomic_load_explicit(&s->read,memory_order_acquire));
    const size_t n = count < free_count ? count : free_count;
    const size_t start = w%s->capacity;
    const size_t first = n < s->capacity-start ? n : s->capacity-start;
    read_frames(s->pcm+start,src,first,channels);
    if (n > first) {
        const void *tail = src ? (const char*)src+first*channels*sizeof(float) : NULL;
        read_frames(s->pcm,tail,n-first,channels);
    }
    if (s->times) {
        // Record the first complete block as it arrived at the device.
        // A delayed worker may already have several callbacks waiting.
        if (s->input && w<BLOCK && w+n>=BLOCK) s->initial_frames=w+n;
        for (size_t i=0; i<first; ++i) s->times[start+i]=now;
        for (size_t i=0; i<n-first; ++i) s->times[i]=now;
    }
    atomic_store_explicit(&s->written,w+n,memory_order_release);
    if (s->input && atomic_exchange_explicit(&s->waiting,false,memory_order_acq_rel)) notify(s->wake);
    if (n<count && (s->input || s->live))
        atomic_fetch_add_explicit(&s->dropped,count-n,memory_order_relaxed);
    return n;
}

void audio_capture(Stream *s, const void *in, size_t n, unsigned channels) {
    if (!n || !channels) return;
    const uint64_t now = audio_ticks();
    atomic_store_explicit(&s->last,now,memory_order_relaxed);
    if (s->monitor && !s->monitor->initial_frames) s->monitor->initial_frames=n;
    enqueue(s->monitor ? s->monitor : s,in,n,channels,now);
}

// Only the consumer advances r. The producer publishes timestamps with written.
static uint64_t discard_stale(Stream *s, uint64_t r, uint64_t w, uint64_t now, size_t age_ms) {
    uint64_t first = r;
    while (r < w && now > s->times[r%s->capacity]+age_ms) ++r;
    if (r != first) atomic_fetch_add_explicit(&s->dropped,r-first,memory_order_relaxed);
    return r;
}

// The destination is pre-silenced, including any channels after the pair.
static void write_frame(char *out, Frame sample, unsigned channels) {
    if (channels == 1) {
        float average = (sample.left+sample.right)*0.5f;
        memcpy(out,&average,sizeof(average));
    } else memcpy(out,&sample,sizeof(sample));
}

static void write_frames(char *out, const Frame *src, size_t n, unsigned channels) {
    if (channels == 2) memcpy(out,src,n*sizeof(Frame));
    else for (size_t i=0; i<n; ++i)
        write_frame(out+i*channels*sizeof(float),src[i],channels);
}

void audio_playback(Stream *s, void *out, size_t n, unsigned channels) {
    if (!n || !channels) return;
    const uint64_t now = audio_ticks();
    const uint64_t previous = atomic_load_explicit(&s->last,memory_order_relaxed);
    atomic_store_explicit(&s->last,now,memory_order_relaxed);
    uint64_t r = atomic_load_explicit(&s->read,memory_order_relaxed);
    const uint64_t w = atomic_load_explicit(&s->written,memory_order_acquire);
    char *dst = out;
    const size_t stride = channels*sizeof(float);
    memset(dst,0,n*stride);
    if (!s->live) {
        size_t take = n < w-r ? n : w-r;
        size_t first = s->capacity-r%s->capacity;
        if (first > take) first = take;
        write_frames(dst,s->pcm+r%s->capacity,first,channels);
        if (take>first) write_frames(dst+first*stride,s->pcm,take-first,channels);
        atomic_store_explicit(&s->read,r+take,memory_order_release);
        return;
    }
    // Keep at least three blocks for normal periods. An oversized pair of
    // periods may span more than 100 ms even when both clocks are on time.
    // Allow that delay only while *both* endpoints keep delivering callbacks.
    const size_t period = w>r ? s->initial_frames : 0;
    const size_t reserve = period>2*BLOCK ? period+BLOCK : 3*BLOCK;
    const size_t margin = 2*FRAMES_PER_MS;
    size_t goal = n+reserve+margin;
    // The worker holds up to BLOCK-1 frames until a new input completes
    // the block. Protect short writes on routes already over 100 ms.
    // Direct monitoring has no block boundary.
    if (period%BLOCK && n<=2*BLOCK && goal>INPUT_LIMIT && s->processed) goal+=BLOCK;
    // With long capture periods a single late burst can exhaust the
    // one-block margin. Add up to three blocks on first start. Allow
    // 40 ms of playback jitter plus one tick for timestamp rounding.
    const size_t slack = 4*BLOCK+FRAMES_PER_MS;
    const size_t restart = goal;
    if (period>3*BLOCK) {
        const size_t ceiling = goal<=INPUT_LIMIT ? INPUT_LIMIT-margin : OUTPUT_LIMIT-slack;
        const size_t extra = period-3*BLOCK;
        if (goal<ceiling) {
            goal += extra<3*BLOCK ? extra : 3*BLOCK;
            if (goal>ceiling) goal=ceiling;
        }
    }
    if (goal>OUTPUT_LIMIT-margin) goal=OUTPUT_LIMIT-margin;
    const size_t span = goal+slack;
    const size_t span_ms = (span < OUTPUT_LIMIT ? span : OUTPUT_LIMIT)/FRAMES_PER_MS;
    size_t age_ms = STALL_MS;
    if (span_ms>STALL_MS && now<=previous+STALL_MS && w>r &&
        now<=s->times[(w-1)%s->capacity]+STALL_MS) age_ms=span_ms;
    const uint64_t old = r;
    r = discard_stale(s,r,w,now,age_ms);
    if (old != r) {
        s->phase = 0;
        s->playing = 0;
    }
    const int long_period = n>2*BLOCK || period>2*BLOCK;
    const size_t minimum = n+3*BLOCK+1;
    size_t target = minimum;
#ifdef __APPLE__
    // Core Audio can keep both devices on time while the processing task
    // misses several wakes. Reserve up to 60 ms on short processed routes.
    // Leave room for one callback per device and round down to a whole
    // worker block so a normal start still fits in the 100 ms budget.
    if (period && !long_period && s->processed) {
        const size_t ceiling = (INPUT_LIMIT-period-n)/BLOCK*BLOCK;
        target = n+6*BLOCK+1;
        if (target>ceiling) target=ceiling;
    }
#endif
    const bool resuming = atomic_load(&s->started);
    size_t done = 0;
    int ready = w-r >= (resuming ? minimum : target);
    // A long capture period can deliver several processor blocks at once.
    // Waiting for another entire playback callback can then overflow the
    // queue. Start partway through the first callback, using its already
    // silent prefix to cover the rest of the required delay.
    if (!s->playing && w>r && long_period) {
        const uint64_t first = s->times[r%s->capacity];
        const uint64_t elapsed = period+(now>first ? now-first : 0)*FRAMES_PER_MS;
        // After a real interruption resume promptly. The clock correction
        // below can rebuild the extra reserve without a longer silent prefix.
        const size_t start = resuming && restart<goal ? restart : goal;
        done = elapsed<start ? start-elapsed : 0;
        ready = done<n && n-done<w-r;
        if (!ready) done=0;
        // Leading silence is free only on the very first start.
        if (done && resuming)
            atomic_fetch_add_explicit(&s->missing,done,memory_order_relaxed);
    }
    if (s->playing || ready) {
        s->playing = 1;
        atomic_store(&s->started,true);
        const double limit = 0.003;
        double drift = ((double)(w-r)-target)/(800.0*target);
#ifdef __APPLE__
        // When playback skips callbacks, the Mac reserve can approach
        // expiry even after both devices are back on time. Recover the
        // excess above a normal input burst if the oldest sample would
        // expire by the next callback. Stay within the usual rate limit.
        if (s->processed && !long_period && w-r>target+period) {
            const size_t ahead_ms = (n+FRAMES_PER_MS-1)/FRAMES_PER_MS;
            if (now+ahead_ms > s->times[r%s->capacity]+STALL_MS)
                drift = limit;
        }
#endif
        if (long_period && w>r) {
            // Include time since the most recent input burst. Otherwise the
            // variation within a period looks like independent clock drift.
            const uint64_t latest = s->times[(w-1)%s->capacity];
            const uint64_t ahead = w-r+(now>latest ? now-latest : 0)*FRAMES_PER_MS;
            drift = ((double)ahead-goal)/(800.0*4*BLOCK);
        }
        double step = 1.0+fmax(-limit,fmin(limit,drift));
        // If a late input leaves the block a few frames short, finish it
        // within the same clock correction limit. Keep the right neighbor
        // for interpolation. Larger shortages still count as missing audio.
        const size_t pending = n-done;
        if (pending && w-r>1 && s->phase+step*pending > (double)(w-r-1)) {
            const double fit = ((double)(w-r-1)-s->phase)/pending;
            if (fit>=1.0-limit) step=fit;
        }
        while (done<n && r+1<w) {
            Frame a=s->pcm[r%s->capacity], b=s->pcm[(r+1)%s->capacity];
            float f = (float)s->phase;
            Frame frame = {a.left+(b.left-a.left)*f,a.right+(b.right-a.right)*f};
            write_frame(dst+done*stride,frame,channels);
            ++done;
            s->phase += step;
            size_t consumed = (size_t)s->phase;
            s->phase -= consumed;
            r += consumed;
        }
    }
    if (done<n && atomic_load(&s->started)) {
        atomic_fetch_add_explicit(&s->missing,n-done,memory_order_relaxed);
        s->phase=0;
        s->playing=0;
    }
    atomic_store_explicit(&s->read,r,memory_order_release);
}

void orvia_audio_close(uint64_t ptr) {
    Stream *s = (Stream*)ptr;
    if (!s) return;
    if (s->backend) audio_stop(s);
    if (s->wake) free_wake(s->wake);
    free(s->times);
    free(s->pcm);
    free(s);
}

uint64_t orvia_audio_open(const char *id, size_t size, uint32_t input,
                          uint32_t live, uint64_t monitor) {
    if (!size || size>=1024 || memchr(id,0,size) || (monitor && !input)) return 0;
    char name[1024];
    memcpy(name,id,size);
    name[size]=0;
    Stream *s = calloc(1,sizeof(*s));
    if (!s) return 0;
    s->input=input;
    s->live=live;
    s->monitor=(Stream*)monitor;
    // A producer can publish a full callback before the consumer gets to
    // discard stale frames. Make room for that burst without extending the
    // lifetime of queued audio or dropping the newest frames first.
    s->capacity=monitor ? 1 : live ? (input ? INPUT_LIMIT : OUTPUT_LIMIT)+INPUT_LIMIT :
                input ? BLOCK*1000 : BLOCK*100;
    s->pcm=calloc(s->capacity,sizeof(Frame));
    if (live) s->times=calloc(s->capacity,sizeof(uint64_t));
    if (input && !monitor) s->wake=new_wake();
    atomic_store(&s->last,audio_ticks());
    if (!s->pcm || (live && !s->times) || (input && !monitor && !s->wake) || !audio_start(s,name)) {
        orvia_audio_close((uint64_t)s);
        return 0;
    }
    return (uint64_t)s;
}

uint64_t orvia_audio_pull(uint64_t ptr, void *buf, size_t len, uint32_t wait) {
    Stream *s = (Stream*)ptr;
    if (!s || !s->input || s->monitor || !len || len%2) return 0;
    size_t n = len/2;
    uint64_t r = atomic_load_explicit(&s->read,memory_order_relaxed);
    uint64_t w = atomic_load_explicit(&s->written,memory_order_acquire);
    if (wait && w-r<n) {
        // Pair with the producer's exchange. If a producer just missed us,
        // acquire its publication before deciding whether to sleep.
        atomic_exchange_explicit(&s->waiting,true,memory_order_acq_rel);
        if (atomic_load_explicit(&s->written,memory_order_acquire)-r<n) wait_for(s->wake);
        atomic_store_explicit(&s->waiting,false,memory_order_release);
        w = atomic_load_explicit(&s->written,memory_order_acquire);
    }
    if (s->times) r = discard_stale(s,r,w,audio_ticks(),STALL_MS);
    if (w-r<n) n=wait ? 0 : w-r;
    size_t first = s->capacity-r%s->capacity;
    if (first>n) first=n;
    memcpy(buf,s->pcm+r%s->capacity,first*sizeof(Frame));
    if (n>first) memcpy((char*)buf+first*sizeof(Frame),s->pcm,(n-first)*sizeof(Frame));
    atomic_store_explicit(&s->read,r+n,memory_order_release);
    return n;
}

uint64_t orvia_audio_push(uint64_t ptr, const void *buf, size_t len) {
    Stream *s = (Stream*)ptr;
    return s && !s->input && len && len%2==0 ? enqueue(s,buf,len/2,2,audio_ticks()) : 0;
}

uint64_t orvia_audio_forward(uint64_t input, uint64_t output, const void *buf, size_t len) {
    Stream *source=(Stream*)input, *dest=(Stream*)output;
    if (!source || !source->input || !source->initial_frames || !dest || dest->input || !dest->live) return 0;
    // The producer publishes this once, with the first release of written.
    // Include the tail that did not yet make a complete processor block.
    if (!dest->initial_frames) {
        dest->initial_frames=source->initial_frames;
        dest->processed=true;
    }
    return orvia_audio_push(output,buf,len);
}

uint64_t orvia_audio_counter(uint64_t ptr, uint32_t kind) {
    Stream *s = (Stream*)ptr;
    if (!s) return 0;
    switch (kind) {
    case 0: return !atomic_load(&s->failed) && audio_ticks() <= atomic_load(&s->last)+2000;
    case 1: return atomic_load(&s->missing);
    case 2: return atomic_load(&s->dropped);
    case 3: {
        uint64_t read=atomic_load(&s->read);
        return atomic_load(&s->written)-read;
    }
    default: return 0;
    }
}

#if defined(__APPLE__) || defined(ORVIA_TEST_TRACE)
#include <inttypes.h>
#include <stdio.h>

// The callback is the only writer of the timeline. One endpoint retains
// about 43 seconds of 512-frame callbacks. No samples or device names.
enum { TRACE_SLOTS = 4096 };
typedef struct {
    uint64_t at, progress, missing, dropped;
    uint32_t session, frames, queued, quiet;
} AudioPoint;

struct AudioTrace {
    atomic_uint recording;
    unsigned sessions, current;
    bool measured, deadline;
    uint64_t missing, dropped;
    uint64_t last, interval, late_at, quiet, longest, quiet_at, frames;
    uint64_t progress, advanced_at, stall, stall_at;
    uint32_t smallest, largest;
    bool audible;
    uint64_t count;
    AudioPoint events[TRACE_SLOTS];
};

AudioTrace *audio_trace_new(const char *setting) {
    return setting && !strcmp(setting,"1") ? calloc(1,sizeof(AudioTrace)) : NULL;
}

void audio_trace_worker(AudioTrace *t, const Stream *s, bool running, bool deadline) {
    if (!t) return;
    atomic_store(&t->recording,running ? ++t->sessions : 0);
    if (!running) {
        // Ignore starvation as the two devices shut down sequentially.
        t->measured=true;
        t->deadline=deadline;
        t->missing=atomic_load(&s->missing);
        t->dropped=atomic_load(&s->dropped);
    }
}

void audio_trace_callback(AudioTrace *t, const Stream *s, const float *samples,
                          uint32_t count, uint32_t channels) {
    unsigned session=atomic_load(&t->recording);
    if (!session) return;
    // Rebuilding a filter pauses measurement. Do not turn that gap into
    // a device stall or join quiet intervals across separate runs.
    if (t->current!=session) {
        t->current=session;
        t->last=t->advanced_at=t->quiet=0;
        t->audible=false;
    }
    uint64_t now=atomic_load(&s->last);
    uint64_t read=atomic_load_explicit(&s->read,memory_order_relaxed);
    uint64_t written=atomic_load_explicit(&s->written,memory_order_relaxed);
    uint64_t progress=s->input ? read : written;
    if (t->advanced_at && now-t->advanced_at>t->stall) {
        t->stall=now-t->advanced_at;
        t->stall_at=now;
    }
    if (!t->advanced_at || progress!=t->progress) {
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
    uint32_t quiet=0;
    for (uint32_t i=0; i<count; ++i) {
        if (samples && channels && (fabsf(samples[i*channels])>=.0001f ||
                                    fabsf(samples[i*channels+(channels>1)])>=.0001f)) {
            t->audible=true;
            t->quiet=0;
        } else {
            ++quiet;
            if (t->audible && ++t->quiet>t->longest) {
                t->longest=t->quiet;
                t->quiet_at=now;
            }
        }
    }
    t->events[t->count%TRACE_SLOTS]=(AudioPoint){
        .session=session, .at=now, .progress=progress, .frames=count,
        .queued=(uint32_t)(written-read), .quiet=quiet,
        .missing=atomic_load_explicit(&s->missing,memory_order_relaxed),
        .dropped=atomic_load_explicit(&s->dropped,memory_order_relaxed)
    };
    ++t->count;
}

static void trace_report(FILE *out, const AudioTrace *t, bool input) {
    const char *name=input ? "capture" : "playback";
    if (input) fprintf(out,"Engine worker deadline request: %s\n",t->deadline ? "accepted" : "fallback");
    fprintf(out, "Engine %s: %" PRIu64 " frames, callbacks %u..%u, longest interval %" PRIu64 " ms at %" PRIu64 ", "
            "worker progress interval %" PRIu64 " ms at %" PRIu64 ", longest near-silence after start %.2f ms at %" PRIu64 ", "
            "missing %" PRIu64 ", dropped %" PRIu64 "\n",
            name, t->frames, t->smallest, t->largest, t->interval, t->late_at, t->stall, t->stall_at,
            t->longest/48.0, t->quiet_at, t->missing, t->dropped);
    uint64_t first=t->count>TRACE_SLOTS ? t->count-TRACE_SLOTS : 0;
    fprintf(out,"Engine %s trace: %" PRIu64 " callbacks, %" PRIu64 " overwritten, "
            "session/ms/frames/queued/progress/missing/dropped/quiet\n",name,t->count,first);
    for (uint64_t i=first; i<t->count; ++i) {
        const AudioPoint *p=&t->events[i%TRACE_SLOTS];
        if ((i-first)%32==0) fprintf(out,"Engine %s #%" PRIu64,name,i);
        fprintf(out," %u/%" PRIu64 "/%u/%u/%" PRIu64 "/%" PRIu64 "/%" PRIu64 "/%u",
                p->session,p->at,p->frames,p->queued,p->progress,p->missing,p->dropped,p->quiet);
        if ((i-first)%32==31 || i+1==t->count) fputc('\n',out);
    }
}

// Called only after uninitializing the device has joined its callbacks.
void audio_trace_finish(AudioTrace *t, bool input) {
    if (t && t->measured) trace_report(stderr,t,input);
    free(t);
}
#endif
