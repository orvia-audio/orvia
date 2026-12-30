// Exercise the real queue without opening an OS endpoint. Compile this file
// on its own, including the implementation for deterministic time injection.
static unsigned long long simulated_ms;
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// Exercise registration, an unavailable service and a failed release
// without depending on the host's multimedia task configuration.
#include <avrt.h>
#include <assert.h>
static unsigned registrations, releases;
static HANDLE test_register(LPCWSTR name, LPDWORD index) {
    assert(!wcscmp(name,L"Audio") && !*index);
    *index=4;
    return ++registrations==1 ? NULL : (HANDLE)&registrations;
}
static BOOL test_revert(HANDLE task) {
    assert(task==(HANDLE)&registrations);
    return ++releases!=1;
}
#define AvSetMmThreadCharacteristicsW test_register
#define AvRevertMmThreadCharacteristics test_revert
// Exercise the actual Windows clock conversion in the period tests. A
// millisecond override in audio_ticks would hide a switch to a coarse clock.
static BOOL test_counter(LARGE_INTEGER *result) {
    if (!simulated_ms) return QueryPerformanceCounter(result);
    LARGE_INTEGER frequency;
    if (!QueryPerformanceFrequency(&frequency)) return FALSE;
    result->QuadPart = (simulated_ms * frequency.QuadPart + 999) / 1000;
    return TRUE;
}
#define QueryPerformanceCounter test_counter
#else
#define ORVIA_TEST_TIME simulated_ms
#endif
#define ORVIA_TEST_TRACE
#include "../platform/audio.c"
#ifdef _WIN32
#undef QueryPerformanceCounter
#undef AvSetMmThreadCharacteristicsW
#undef AvRevertMmThreadCharacteristics
#endif
#include <assert.h>
#include <stdio.h>
#ifndef _WIN32
#include <pthread.h>
#include <sched.h>
#endif

static int active;
int audio_discover(Endpoints *list, const char *required_output) {
    if (*required_output) {
        assert(!strcmp(required_output,"missing"));
        return 1;
    }
    Endpoint *item = audio_add(list, 1, 1);
    if (!item) return 0;
    memcpy(item->name,"Input",sizeof("Input"));
    memcpy(item->id,"in",sizeof("in"));
    return 1;
}
int audio_start(Stream *s, const char *id) {
    s->backend = s;
    ++active;
    return strcmp(id,"fail") != 0;
}
void audio_stop(Stream *s) {
    assert(s->backend == s);
    --active;
}

static Stream *open_stream(int input, int live, Stream *monitor) {
    uint64_t ptr = orvia_audio_open("id",2,input,live,(uint64_t)monitor);
    assert(ptr && orvia_audio_counter(ptr,0));
    return (Stream *)ptr;
}

static Frame sample(size_t index) {
    return (Frame){(float)index, -(float)index};
}

static void lifecycle(void) {
    uint64_t list = orvia_audio_list(NULL,0);
    char id[1024], label[1024], driver[512];
    assert(list);
    assert(orvia_audio_item(list,0,id,sizeof(id),label,sizeof(label),driver,sizeof(driver)) == 7);
    assert(!strcmp(id,"in") && !strcmp(label,"Input"));
    assert(!orvia_audio_item(list,1,id,sizeof(id),label,sizeof(label),driver,sizeof(driver)));
    orvia_audio_list_free(list);
    assert(!orvia_audio_list("bad\0name",8));
    list = orvia_audio_list("missing",7);
    assert(list && !orvia_audio_item(list,0,id,sizeof(id),label,sizeof(label),driver,sizeof(driver)));
    orvia_audio_list_free(list);
    assert(!orvia_audio_open("bad\0name",8,1,0,0));
    assert(!orvia_audio_open("fail",4,1,1,0));
    assert(!active);

    Stream *s = open_stream(1,0,NULL);
    uint64_t h = (uint64_t)s;
    Frame in[640], out[640];
    for (size_t i=0; i<640; ++i) in[i]=sample(i);
    // Wrap in the middle of a device period, then read a partial tail.
    atomic_store(&s->read,s->capacity-43);
    atomic_store(&s->written,s->capacity-43);
    audio_capture(s,in,174,2);
    audio_capture(s,in+174,466,2);
    assert(!orvia_audio_pull(h,out,479,0));
    assert(orvia_audio_pull(h,out,960,1)==480);
    assert(orvia_audio_pull(h,out+480,320,0)==160);
    assert(memcmp(in,out,sizeof(in))==0);
    audio_capture(s,NULL,640,2);
    assert(orvia_audio_pull(h,out,1280,0)==640);
    for (int i=0; i<640; ++i) assert(!out[i].left && !out[i].right);
    atomic_store(&s->failed,true);
    assert(!orvia_audio_counter(h,0));
    orvia_audio_close(h);
}

static void channel_layouts(void) {
    Stream *s = open_stream(1,0,NULL);
    Stream *out = open_stream(0,0,NULL);
    Frame pair[5];
    const unsigned layouts[] = {1, 2, 3, 4, 6, 8, 16, 32};
    for (size_t k=0; k<sizeof(layouts)/sizeof(layouts[0]); ++k) {
        const unsigned channels=layouts[k];
        float raw[5*32];
        for (unsigned i=0; i<5*channels; ++i) raw[i]=i+1;
        atomic_store(&s->read,s->capacity-2);
        atomic_store(&s->written,s->capacity-2);
        audio_capture(s,raw,5,channels);
        assert(orvia_audio_pull((uint64_t)s,pair,10,0)==5);
        for (unsigned i=0; i<5; ++i) {
            assert(pair[i].left==raw[i*channels]);
            assert(pair[i].right==raw[i*channels+(channels>1)]);
            pair[i]=(Frame){i+.25f,i+.75f};
        }
        atomic_store(&out->read,out->capacity-1);
        atomic_store(&out->written,out->capacity-1);
        assert(orvia_audio_push((uint64_t)out,pair,10)==5);
        audio_playback(out,raw,5,channels);
        for (unsigned i=0; i<5; ++i) {
            assert(raw[i*channels]==(channels==1 ? i+.5f : pair[i].left));
            if (channels>1) assert(raw[i*channels+1]==pair[i].right);
            for (unsigned c=2; c<channels; ++c) assert(!raw[i*channels+c]);
        }
    }
    orvia_audio_close((uint64_t)s);
    orvia_audio_close((uint64_t)out);
}

static void capture_deadline(void) {
    Stream *s = open_stream(1,1,NULL);
    const uint64_t first = s->capacity-12;
    atomic_store(&s->read,first);
    atomic_store(&s->written,first);
    assert(enqueue(s,NULL,20,2,899)==20);
    assert(enqueue(s,NULL,11,2,900)==11);
    assert(enqueue(s,NULL,15,2,901)==15);
    uint64_t next = discard_stale(s,first,atomic_load(&s->written),1000,STALL_MS);
    assert(next == first+20);
    assert(atomic_load(&s->dropped)==20);
    assert(discard_stale(s,next,atomic_load(&s->written),1001,STALL_MS)==first+31);
    orvia_audio_close((uint64_t)s);
}

static void live_route(void) {
    Stream *out = open_stream(0,1,NULL);
    uint64_t h = (uint64_t)out;
    Stream *mic = open_stream(1,1,out);
    enum { period=371, target=period+3*BLOCK+1 };
    Frame in[target], rendered[2400];
    for (size_t i=0; i<target; ++i) in[i]=sample(i);
    audio_capture(mic,in,2*BLOCK,2);
    audio_capture(mic,in+2*BLOCK,target-1-2*BLOCK,2);
    audio_playback(out,rendered,period,2);
    assert(!atomic_load(&out->started) && !orvia_audio_counter(h,1));
    for (int i=0; i<period; ++i) assert(!rendered[i].left && !rendered[i].right);
    audio_capture(mic,in+target-1,1,2);
    audio_playback(out,rendered,period,2);
    assert(out->playing && atomic_load(&out->started));
    for (int i=0; i<period; ++i)
        assert(rendered[i].left==in[i].left && rendered[i].right==in[i].right);
    assert(orvia_audio_counter(h,3)==target-period);
    // A stopped reader cannot play old audio when it comes back.
    for (size_t i=0; i<out->capacity; ++i) out->times[i]=0;
    assert(audio_ticks()>100);
    audio_playback(out,rendered,period,2);
    assert(orvia_audio_counter(h,2)==target-period && !out->playing);
    assert(orvia_audio_counter(h,1)==period && orvia_audio_counter(h,3)==0);
    audio_capture(mic,in,target,2);
    audio_playback(out,rendered,period,2);
    assert(out->playing && rendered[65].left==65.0f);
    audio_playback(out,rendered,2400,2);
    assert(!out->playing && !out->phase && orvia_audio_counter(h,1)>period);
    assert(rendered[2399].left==0 && rendered[2399].right==0);
    orvia_audio_close((uint64_t)mic);
    orvia_audio_close(h);
}

// Advance a virtual clock to the next capture or playback callback.
// The first output may have a silent prefix. Once started, every sample
// must arrive, even when the two devices have different periods.
static void run_periods(size_t a, size_t b, size_t phase, int monitor, int drift,
                        size_t capture_lag_ms, size_t playback_lag_ms) {
    Frame signal[4096], rendered[4096], block[BLOCK];
    for (size_t i=0; i<4096; ++i) signal[i]=(Frame){.25f,-.5f};
    simulated_ms=1000;
    Stream *out=open_stream(0,1,NULL), *in=open_stream(1,1,monitor ? out : NULL);
    uint64_t mic=(uint64_t)in, cable=(uint64_t)out;
    size_t capture=a, playback=phase ? phase : b;
    size_t nominal=playback;
    const size_t end=(drift ? 120 : 3)*48000;
    int audible=0;
    while (capture<=end || playback<=end) {
        // Delay just the first callback at or after one second. The device
        // clock keeps advancing, so the following callback is on schedule.
        size_t input=capture, output=playback;
        if (capture>=48000 && capture<48000+a) input+=capture_lag_ms*48;
        if (playback>=48000 && playback<48000+b) output+=playback_lag_ms*48;
        if (input<=output) {
            simulated_ms=1000+input/48;
            audio_capture(in,signal,a,2);
            while (!monitor && orvia_audio_counter(mic,3)>=BLOCK) {
                assert(orvia_audio_pull(mic,block,2*BLOCK,0)==BLOCK);
                assert(orvia_audio_forward(mic,cable,block,2*BLOCK)==BLOCK);
            }
            capture+=a;
        } else {
            simulated_ms=1000+output/48;
            audio_playback(out,rendered,b,2);
            size_t i=0;
            if (!audible) {
                while (i<b && !rendered[i].left && !rendered[i].right) ++i;
                if (i<b) {
                    assert(playback+i<=(a<=2048 && b<=2048 ? 4800 : 9600));
                    audible=1;
                }
            }
            assert(!memcmp(rendered+i,signal,(b-i)*sizeof(Frame)));
            nominal+=b;
            playback=nominal;
            if (drift>0) playback+=nominal/10000; // 100 ppm slower
            if (drift<0) playback-=nominal/10000;
        }
    }
    assert(audible && atomic_load(&out->started));
    assert(!orvia_audio_counter(cable,1) && !orvia_audio_counter(cable,2));
    assert(!orvia_audio_counter(mic,2));
    if (!monitor) assert(orvia_audio_counter(mic,3)==(capture-a)%BLOCK);
    orvia_audio_close(mic);
    orvia_audio_close(cable);
    simulated_ms=0;
}

static void device_periods(void) {
    simulated_ms=1000;
    for (; simulated_ms<1020; ++simulated_ms) assert(audio_ticks()==simulated_ms);
    simulated_ms=0;
    const size_t periods[] = {128, 371, 480, 512, 960, 1024, 1920, 2048, 2880, 3072, 3840, 4096};
    for (size_t i=0; i<sizeof(periods)/sizeof(periods[0]); ++i)
        for (size_t j=0; j<sizeof(periods)/sizeof(periods[0]); ++j)
            for (int monitor=0; monitor<2; ++monitor) {
                run_periods(periods[i],periods[j],0,monitor,0,0,0);
                run_periods(periods[i],periods[j],periods[j]/2,monitor,0,0,0);
            }
    for (int drift=-1; drift<=1; drift+=2) {
        run_periods(2048,512,170,0,drift,0,0);
        run_periods(512,4096,1365,0,drift,0,0);
        run_periods(4096,3968,1322,1,drift,0,0);
    }
    run_periods(4096,4096,204,0,0,5,0);
    run_periods(4096,384,192,0,0,5,0);
    run_periods(4096,480,420,0,0,5,0);
    run_periods(3840,3840,576,0,0,20,0);
    run_periods(1920,1920,384,0,0,0,25);
    // A single 40 ms delay on a 60 ms route is still inside the stall
    // deadline. Check every millisecond of relative callback phase.
    for (size_t phase=48; phase<=2880; phase+=48) {
        run_periods(2880,2880,phase,0,0,40,0);
        run_periods(2880,2880,phase,0,0,0,40);
    }
    run_periods(2880,2880,25*48,1,0,32,0);
}

// The worker can wake after a second capture callback. Keep the tail of
// the fresh burst even when it arrives before the consumer expires the old one.
static void pending_bursts(void) {
    enum { frames=2880 };
    Frame signal[frames], block[BLOCK];
    for (int i=0; i<frames; ++i) signal[i]=sample(i+1);
    for (int stale=0; stale<=1; ++stale) {
        simulated_ms=1000;
        Stream *in=open_stream(1,1,NULL);
        uint64_t mic=(uint64_t)in;
        audio_capture(in,NULL,frames,2);
        simulated_ms+=60;
        audio_capture(in,signal,frames,2);
        if (stale) simulated_ms+=41;
        else for (int i=0; i<frames; i+=BLOCK) {
            assert(orvia_audio_pull(mic,block,2*BLOCK,0)==BLOCK);
            for (int j=0; j<BLOCK; ++j) assert(!block[j].left && !block[j].right);
        }
        for (int i=0; i<frames; i+=BLOCK) {
            assert(orvia_audio_pull(mic,block,2*BLOCK,0)==BLOCK);
            assert(!memcmp(block,signal+i,sizeof(block)));
        }
        assert(orvia_audio_counter(mic,2)==(stale ? frames : 0));
        assert(!orvia_audio_counter(mic,3));
        orvia_audio_close(mic);
    }
    simulated_ms=0;
}

#ifdef __APPLE__
// Skip two alternate playback callbacks while capture keeps running.
// Once the callbacks are regular, a single 6 ms delay must not expire
// the end of a block. This cannot fill the skipped hardware callbacks.
static void late_playback(void) {
    enum { period=512, skip=2*48000/period, late=skip+3*48000/period };
    Frame signal[period], rendered[period], block[BLOCK];
    for (int i=0; i<period; ++i) signal[i]=(Frame){.25f,-.25f};
    for (size_t phase=0; phase<period; phase+=8) {
        simulated_ms=1000;
        Stream *in=open_stream(1,1,NULL), *out=open_stream(0,1,NULL);
        const uint64_t mic=(uint64_t)in, cable=(uint64_t)out;
        size_t capture=period;
        for (size_t i=1; i<=late+100; ++i) {
            if (i==skip || i==skip+2) continue;
            size_t playback=i*period+phase;
            if (i==late) playback+=6*48;
            while (capture<=playback) {
                simulated_ms=1000+capture/48;
                audio_capture(in,signal,period,2);
                while (orvia_audio_counter(mic,3)>=BLOCK) {
                    assert(orvia_audio_pull(mic,block,2*BLOCK,0)==BLOCK);
                    assert(orvia_audio_forward(mic,cable,block,2*BLOCK)==BLOCK);
                }
                capture+=period;
            }
            simulated_ms=1000+playback/48;
            audio_playback(out,rendered,period,2);
            if (atomic_load(&out->started)) assert(!memcmp(signal,rendered,sizeof(signal)));
            else assert(playback+period<=4800);
        }
        assert(!orvia_audio_counter(cable,1) && !orvia_audio_counter(cable,2));
        assert(!orvia_audio_counter(mic,2));
        orvia_audio_close(mic);
        orvia_audio_close(cable);
    }
    simulated_ms=0;
}

// Both devices keep delivering 512 frames while processing pauses for
// 50 ms. Test each relative phase in steps of eight frames.
static void delayed_worker(void) {
    enum { frames=512, pause_at=188*frames, resume=pause_at+50*48 };
    Frame signal[frames], rendered[frames], block[BLOCK];
    for (int i=0; i<frames; ++i) signal[i]=(Frame){.25f,-.25f};
    for (size_t phase=0; phase<frames; phase+=8) {
        simulated_ms=1000;
        Stream *in=open_stream(1,1,NULL), *out=open_stream(0,1,NULL);
        const uint64_t mic=(uint64_t)in, cable=(uint64_t)out;
        for (size_t now=frames; now<=3*48000; now+=frames) {
            simulated_ms=1000+now/48;
            audio_capture(in,signal,frames,2);
            if (now<pause_at || now+phase>=resume) {
                if (now<resume && now>=pause_at) simulated_ms=1000+resume/48;
                while (orvia_audio_counter(mic,3)>=BLOCK) {
                    assert(orvia_audio_pull(mic,block,2*BLOCK,1)==BLOCK);
                    assert(orvia_audio_forward(mic,cable,block,2*BLOCK)==BLOCK);
                }
            }
            simulated_ms=1000+(now+phase)/48;
            audio_playback(out,rendered,frames,2);
            if (atomic_load(&out->started)) assert(!memcmp(signal,rendered,sizeof(signal)));
            else assert(now+phase+frames<=4800);
        }
        assert(!orvia_audio_counter(cable,1) && !orvia_audio_counter(cable,2));
        assert(!orvia_audio_counter(mic,2));
        orvia_audio_close(mic);
        orvia_audio_close(cable);
    }
    simulated_ms=0;
}
#endif

static void resume_large_period(void) {
    enum { frames=1920 };
    Frame signal[frames], rendered[frames];
    for (size_t i=0; i<frames; ++i) signal[i]=(Frame){.5f,.5f};
    simulated_ms=1000;
    Stream *out=open_stream(0,1,NULL), *in=open_stream(1,1,out);
    const uint64_t h=(uint64_t)out;
    for (int pass=0; pass<2; ++pass) {
        uint64_t before=orvia_audio_counter(h,1);
        audio_capture(in,signal,frames,2);
        simulated_ms+=40;
        audio_playback(out,rendered,frames,2);
        size_t prefix=0;
        while (prefix<frames && !rendered[prefix].left) ++prefix;
        assert(prefix && prefix<frames);
        assert(!memcmp(rendered+prefix,signal,(frames-prefix)*sizeof(Frame)));
        assert(orvia_audio_counter(h,1)-before==(pass ? prefix : 0));
        simulated_ms+=120;
        audio_playback(out,rendered,frames,2);
        assert(!out->playing && !orvia_audio_counter(h,3));
    }
    orvia_audio_close((uint64_t)in);
    orvia_audio_close(h);
    simulated_ms=0;
}

static void interpolation_limit(void) {
    // A shortage of nine frames in 4,096 is within 0.3% even with a
    // fractional cursor and the extra neighbor. Thirteen is outside it.
    enum { n=4096 };
    Frame ramp[n], rendered[n];
    for (size_t i=0; i<n; ++i) ramp[i]=sample(i);
    for (size_t shortage=9; shortage<=13; shortage+=4) {
        simulated_ms=1000;
        Stream *out=open_stream(0,1,NULL);
        out->playing=1;
        out->phase=0.5;
        assert(enqueue(out,ramp,n-shortage,2,simulated_ms)==n-shortage);
        audio_playback(out,rendered,n,2);
        if (shortage==9) {
            const double step=(n-shortage-1.5)/n;
            assert(!atomic_load(&out->missing) && !atomic_load(&out->dropped));
            for (size_t i=0; i<n; ++i) {
                assert(fabs(rendered[i].left-(0.5+i*step))<0.001);
                assert(rendered[i].right == -rendered[i].left);
            }
        } else {
            assert(atomic_load(&out->missing)>0 && !out->playing);
            assert(!rendered[n-1].left && !rendered[n-1].right);
        }
        orvia_audio_close((uint64_t)out);
        simulated_ms=0;
    }
}

static void stalled_large_period(int stalled_input) {
    enum { frames=4096 };
    Frame signal[frames], rendered[frames];
    for (size_t i=0; i<frames; ++i) signal[i]=(Frame){.25f,.25f};
    simulated_ms=1000;
    Stream *out=open_stream(0,1,NULL), *in=open_stream(1,1,out);
    const uint64_t h=(uint64_t)out;
    audio_capture(in,signal,frames,2);
    if (stalled_input) {
        simulated_ms+=85;
        audio_playback(out,rendered,frames,2);
        assert(out->playing);
        simulated_ms+=85;
    } else {
        simulated_ms+=120;
        audio_capture(in,NULL,frames,2); // Fresh input must not keep older samples alive.
    }
    size_t old=orvia_audio_counter(h,3)-(stalled_input ? 0 : frames);
    assert(old);
    audio_playback(out,rendered,frames,2);
    assert(orvia_audio_counter(h,2)==old);
    for (size_t i=0; i<frames; ++i) assert(!rendered[i].left && !rendered[i].right);
    orvia_audio_close((uint64_t)in);
    orvia_audio_close(h);
    simulated_ms=0;
}

static void replay(void) {
    Stream *out = open_stream(0,0,NULL);
    uint64_t h = (uint64_t)out;
    Frame *data=malloc((out->capacity+1)*sizeof(Frame)), tail[127];
    assert(data);
    for (size_t i=0; i<=out->capacity; ++i) data[i]=sample(i);
    assert(orvia_audio_push(h,data,2*(out->capacity+1))==out->capacity);
    assert(!orvia_audio_counter(h,2));
    // Playback writers retry unsent frames. A short read is zero-padded
    // without consuming audio that has yet to arrive.
    size_t read=0;
    while (out->capacity-read>=127) {
        audio_playback(out,tail,127,2);
        assert(!memcmp(data+read,tail,sizeof(tail)));
        read+=127;
    }
    assert(orvia_audio_push(h,data+out->capacity,2)==1);
    audio_playback(out,tail,127,2);
    size_t left=out->capacity-read+1;
    assert(!memcmp(data+read,tail,left*sizeof(Frame)));
    for (size_t i=left; i<127; ++i) assert(!tail[i].left && !tail[i].right);
    assert(!orvia_audio_counter(h,3));
    free(data);
    orvia_audio_close(h);
}

enum { blocks = 4000 };
#ifdef _WIN32
static DWORD WINAPI producer(void *context) {
#else
static void *producer(void *context) {
#endif
    Stream *s=context;
    size_t index=0;
    while (index<blocks*BLOCK) {
        Frame buffer[229];
        size_t count=blocks*BLOCK-index;
        if (count>229) count=229;
        for (size_t i=0; i<count; ++i) buffer[i]=sample(index+i);
        if (atomic_load(&s->written)-atomic_load(&s->read)+count<=s->capacity) {
            audio_capture(s,buffer,count,2);
            index+=count;
        } else {
#ifdef _WIN32
            SwitchToThread();
#else
            sched_yield();
#endif
        }
    }
    return 0;
}

static void simultaneous_transfer(void) {
    Stream *s=open_stream(1,0,NULL);
#ifdef _WIN32
    HANDLE worker=CreateThread(NULL,0,producer,s,0,NULL);
    assert(worker);
#else
    pthread_t worker;
    assert(pthread_create(&worker,NULL,producer,s)==0);
#endif
    const uint64_t timeout=audio_ticks()+15000;
    size_t index=0;
    while (index<blocks*BLOCK && audio_ticks()<timeout) {
        Frame out[BLOCK];
        size_t count=orvia_audio_pull((uint64_t)s,out,2*BLOCK,1);
        assert(count==0 || count==BLOCK);
        for (size_t j=0; j<count; ++j) {
            Frame want=sample(index++);
            assert(!memcmp(out+j,&want,sizeof(Frame)));
        }
    }
    assert(index==blocks*BLOCK && !atomic_load(&s->dropped));
#ifdef _WIN32
    assert(WaitForSingleObject(worker,5000)==WAIT_OBJECT_0);
    assert(CloseHandle(worker));
#else
    assert(pthread_join(worker,NULL)==0);
#endif
    orvia_audio_close((uint64_t)s);
}

#ifdef _WIN32
static void worker_scope(void) {
    orvia_audio_worker(0,0,1);
    orvia_audio_worker(0,0,0);
    assert(registrations==1 && !releases && !audio_task);
    orvia_audio_worker(0,0,1);
    orvia_audio_worker(0,0,1);
    assert(registrations==2 && audio_task);
    orvia_audio_worker(0,0,0);
    orvia_audio_worker(0,0,1);
    assert(registrations==2 && releases==1 && audio_task);
    orvia_audio_worker(0,0,0);
    orvia_audio_worker(0,0,0);
    assert(releases==2 && !audio_task);
}
#endif

static void callback_trace(void) {
    assert(!audio_trace_new(NULL) && !audio_trace_new("0") && !audio_trace_new("10"));
    AudioTrace *t=audio_trace_new("1");
    assert(t);
    Stream *s=open_stream(1,1,NULL);
    float x[512*2]={0};
    x[1]=.2f;
    simulated_ms=1000;
    audio_capture(s,x,512,2);
    audio_trace_callback(t,s,x,512,2);
    assert(!t->count);
    audio_trace_worker(t,s,true,true);
    audio_trace_callback(t,s,x,512,2);
    assert(t->events[0].queued==512 && t->events[0].quiet==511 && !t->events[0].progress);
    Frame block[BLOCK];
    assert(orvia_audio_pull((uint64_t)s,block,BLOCK*2,0)==BLOCK);
    simulated_ms+=32;
    audio_capture(s,NULL,256,1);
    audio_trace_callback(t,s,NULL,256,1);
    assert(t->interval==32 && t->longest==767 && t->events[1].queued==288);
    assert(t->events[1].progress==480 && t->events[1].at==1032 && t->events[1].quiet==256);
    simulated_ms+=101;
    assert(!orvia_audio_pull((uint64_t)s,block,BLOCK*2,0));
    audio_capture(s,x,1,2);
    audio_trace_callback(t,s,x,1,2);
    audio_trace_worker(t,s,false,true);
    assert(t->dropped==288 && t->events[2].dropped==288);
    audio_trace_callback(t,s,x,512,2);
    assert(t->count==3 && t->deadline);
    audio_trace_worker(t,s,true,false);
    simulated_ms+=500;
    audio_capture(s,NULL,2,1);
    audio_trace_callback(t,s,NULL,2,1);
    audio_trace_worker(t,s,false,false);
    assert(t->events[3].session==2 && t->interval==101 && !t->deadline);
    assert(t->longest==767 && t->events[3].quiet==2);
    orvia_audio_close((uint64_t)s);
    free(t);

    t=audio_trace_new("1");
    assert(t);
    s=open_stream(0,1,NULL);
    audio_trace_worker(t,s,true,false);
    for (unsigned i=0; i<TRACE_SLOTS+3; ++i) {
        atomic_store(&s->last,2000+i);
        atomic_store(&s->written,2*i+1);
        atomic_store(&s->read,2*i);
        atomic_store(&s->missing,i);
        audio_trace_callback(t,s,x,1,2);
    }
    audio_trace_worker(t,s,false,false);
    assert(t->count==TRACE_SLOTS+3 && t->events[3].at==2003 && t->missing==TRACE_SLOTS+2);
    assert(t->events[2].progress==2*(TRACE_SLOTS+2)+1 && t->events[2].missing==TRACE_SLOTS+2);
    assert(t->events[2].queued==1 && !t->events[2].quiet);
    orvia_audio_close((uint64_t)s);
    free(t);
    simulated_ms=0;
}

int main(void) {
#ifdef _WIN32
    worker_scope();
#endif
    callback_trace();
    lifecycle();
    channel_layouts();
    capture_deadline();
    live_route();
    device_periods();
    pending_bursts();
#ifdef __APPLE__
    delayed_worker();
    late_playback();
#endif
    resume_large_period();
    interpolation_limit();
    stalled_large_period(0);
    stalled_large_period(1);
    replay();
    simultaneous_transfer();
    assert(active==0);
    puts("Audio queue checks passed");
}
