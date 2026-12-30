// Exercise the same IOProc and window checks without opening any device.
#define main probe_main
#include "tone.c"
#undef main
#include <assert.h>

static void replay(unsigned channels, int gap, int jump, bool separate) {
    enum { frames = 512 };
    float samples[16 * frames] = {0}, written[16 * frames];
    AudioBufferList input = {1, {{channels, frames*channels*sizeof(float), samples}}};
    AudioBufferList output = {1, {{channels, frames*channels*sizeof(float), written}}};
    AudioTimeStamp stamp = {.mFlags=kAudioTimeStampSampleTimeValid};
    // With two clients the sender supplies the entire tone. The
    // observing client must write silence, including on the extra lanes.
    Loop loop = {.device=1, .channels=channels}, peer = {.device=1, .channels=channels};
    Loop *sender = separate ? &peer : &loop;
    atomic_store(&sender->generate, true);
    atomic_store(&loop.recording, true);
    for (int i=0; i<total; i+=frames) {
        if (i == 128*frames && jump) stamp.mSampleTime += frames;
        if (i == 128*frames && gap) memset(samples,0,sizeof(samples));
        if (separate) {
            assert(callback(1,&stamp,&input,&stamp,&output,&stamp,&loop)==noErr);
            for (unsigned j=0; j<frames*channels; ++j) assert(!written[j]);
        }
        assert(callback(1,&stamp,&input,&stamp,&output,&stamp,sender)==noErr);
        for (int j=0; j<frames; ++j)
            for (unsigned c=0; c<channels; ++c)
                assert(written[j*channels+c] == (c<2 ? tone[(i+j)%cycle] : 0));
        memcpy(samples,written,output.mBuffers[0].mDataByteSize);
        stamp.mSampleTime += frames;
    }
    Trace *t = &loop.trace;
    assert(atomic_load(&sender->active) && atomic_load(&loop.active));
    assert(!atomic_load(&loop.recording) && !atomic_load(&loop.failed));
    assert(t->frames == total && t->jumps == (unsigned)jump);
    assert(has_gap(t) == gap);
    assert((analyze("Test",t->left,.25) == 0) == gap);
    atomic_store(&sender->generate, false);
    assert(callback(1,&stamp,&input,&stamp,&output,&stamp,sender)==noErr);
    for (unsigned j=0; j<frames*channels; ++j) assert(!written[j]);
}

int main(void) {
    for (int i=0; i<cycle; ++i) tone[i] = .25*sin(i*440*(2*M_PI/rate));
    for (unsigned channels=2; channels<=16; channels+=14)
        for (int gap=0; gap<=1; ++gap)
            for (int jump=0; jump<=1; ++jump) {
                replay(channels,gap,jump,false);
                replay(channels,gap,jump,true);
            }

    // A single channel loses exactly 1 ms across the window boundary.
    Trace t = {0};
    for (int i=0; i<total; ++i) {
        Frame frame = {tone[i%cycle], tone[i%cycle]};
        if (i>=rate+span-24 && i<rate+span+24) frame.right=0;
        add_sample(&t,frame);
    }
    assert(has_gap(&t));
    assert(analyze("Left",t.left,.25) > .249);
    assert(analyze("Right",t.right,.25) == 0);
    Trace clean = {0};
    assert(classify(&clean,&clean,100,1) == pass);
    assert(classify(&clean,&clean,50,0) == bad_signal);
    assert(classify(&clean,&t,100,0) == bad_signal);
    assert(classify(&clean,&t,50,1) == bad_signal);
    assert(classify(&clean,&t,0,0) == interrupted_capture);
    assert(classify(&t,&clean,50,0) == interrupted_capture);
    t.jumps = 1;
    assert(classify(&clean,&t,100,0) == interrupted_capture);
    t = (Trace){.jumps=1};
    assert(classify(&clean,&t,50,1) == interrupted_capture);
    assert(classify(&t,&clean,100,1) == interrupted_capture);
    puts("Core Audio probe checks passed");
}
