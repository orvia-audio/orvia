// Exercise the real queue without opening an OS endpoint. Compile this file
// on its own, including the implementation for deterministic time injection.
#include "../platform/audio.c"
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
    uint64_t next = discard_stale(s,first,atomic_load(&s->written),1000);
    assert(next == first+20);
    assert(atomic_load(&s->dropped)==20);
    assert(discard_stale(s,next,atomic_load(&s->written),1001)==first+31);
    orvia_audio_close((uint64_t)s);
}

static void live_route(void) {
    Stream *out = open_stream(0,1,NULL);
    uint64_t h = (uint64_t)out;
    Stream *mic = open_stream(1,1,out);
    enum { period=371, target=period+3*BLOCK+1 };
    Frame in[target], rendered[2400];
    for (size_t i=0; i<target; ++i) in[i]=sample(i);
    audio_capture(mic,in,target-1,2);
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

// Devices deliver their own periods. The worker consumes only complete
// 10 ms blocks, even when neither end of a callback aligns with a block.
static void device_periods(void) {
    const size_t periods[] = {128, 371, 480, 512, 960, 1024, 1920, 2048};
    Frame signal[2048], rendered[2048], block[BLOCK];
    for (size_t i=0; i<2048; ++i) signal[i]=(Frame){.25f,-.5f};
    for (size_t k=0; k<sizeof(periods)/sizeof(periods[0]); ++k) {
        size_t n=periods[k];
        Stream *in=open_stream(1,1,NULL), *out=open_stream(0,1,NULL);
        uint64_t mic=(uint64_t)in, cable=(uint64_t)out;
        for (size_t i=0; i<200; ++i) {
            audio_capture(in,signal,n,2);
            while (orvia_audio_counter(mic,3)>=BLOCK) {
                assert(orvia_audio_pull(mic,block,2*BLOCK,0)==BLOCK);
                assert(orvia_audio_push(cable,block,2*BLOCK)==BLOCK);
            }
            audio_playback(out,rendered,n,2);
            if (atomic_load(&out->started))
                assert(!memcmp(signal,rendered,n*sizeof(Frame)));
        }
        assert(atomic_load(&out->started));
        assert(!orvia_audio_counter(cable,1) && !orvia_audio_counter(cable,2));
        assert(!orvia_audio_counter(mic,2) && orvia_audio_counter(mic,3)==200*n%BLOCK);
        orvia_audio_close(mic);
        orvia_audio_close(cable);
    }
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

int main(void) {
    lifecycle();
    channel_layouts();
    capture_deadline();
    live_route();
    device_periods();
    replay();
    simultaneous_transfer();
    assert(active==0);
    puts("Audio queue checks passed");
}
