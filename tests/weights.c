// Check portable decoding on all x86 hosts and the wide kernels where supported.
#include "../mix/kernels.c"
#include <assert.h>
#include <math.h>

#if defined(__x86_64__) || defined(_M_X64)
static void fill_series(float *data, size_t n, unsigned seed) {
    for (size_t i=0; i<n; ++i) {
        seed = 1664525u*seed+1013904223u;
        data[i] = (float)(seed >> 8) * 0x1p-23f - 1.0f;
    }
}

// Check both layouts against the scalar 3x3 convolution. As in the
// portable path, multiplication must round before addition.
static void features(int split) {
#pragma clang fp contract(off)
    float input[588], taps[576], bias[64], out[6144];
    int width = split ? 96 : 32;
    fill_series(input,588,11);
    fill_series(taps,576,12);
    fill_series(bias,64,13);
    assert(orvia_first(input,split ? 588 : 102,taps,576,bias,64,out,width*64));
    for (int f=0; f<width; ++f) {
        for (int c=0; c<64; ++c) {
            float sum = split ? 0 : bias[c];
            for (int t=0; t<3; ++t) {
                int row = split ? 2*t + c/32 : t;
                for (int k=0; k<3; ++k)
                    sum += input[row*(width+2)+f+k]*taps[(t*3+k)*64+c];
            }
            if (!split && sum<0) sum=0;
            assert(out[f*64+c] == sum);
        }
    }
}

static void groups(Matrix m, uint32_t stride, uint32_t relu) {
    float x[3072], out[1024]={0}, expected[1024]={0};
    fill_series(x,3072,21);
    orvia_project(&m,x,3072,out,1024,1,stride,relu);
    Matrix one=m;
    one.groups=1;
    for (size_t i=0; i<m.groups; ++i) {
        orvia_project(&one,x+i*m.inputs,m.inputs,expected+i*stride,16,1,16,relu);
        one.offset += m.inputs*16*(m.half ? 2 : 4);
    }
    assert(!memcmp(out,expected,sizeof(out)));
}

#endif

int main(void) {
#if defined(__x86_64__) || defined(_M_X64)
    if (supports_wide()) {
        features(0);
        features(1);
        groups((Matrix){.offset=91136,.inputs=96,.outputs=16,.groups=32},16,1);
        groups((Matrix){.offset=5200768,.inputs=32,.outputs=16,.groups=16,.half=1},19,0);
    }
    for (unsigned raw = 0; raw <= UINT16_MAX; ++raw) {
        if ((raw & 0x7c00) == 0x7c00) continue;
        uint16_t bits = (uint16_t)raw;
        int exp = (raw >> 10) & 31;
        int significand = (raw & 1023) + (exp ? 1024 : 0);
        float expected = ldexpf((float)significand, exp ? exp - 25 : -24);
        if (raw & 0x8000) expected = -expected;
        float result = expand_half(bits);
        assert(memcmp(&expected, &result, sizeof(result)) == 0);
    }
#endif
    return 0;
}
