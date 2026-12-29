// Packed model access and SIMD kernels. All offsets are byte offsets
// into read-only data, including the padding between groups of 16 neurons.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

static _Alignas(64) const unsigned char model[] = {
#embed "model/dfn3.bin"
};
static const unsigned char rnnoise[] = {
#embed "model/weights.rnn"
};
_Static_assert(sizeof(model) == 5260224 && sizeof(rnnoise) == 87521, "invalid weights");

// Match the platform's single-precision FFT table. Narrowing a double
// sine can move a bin across a quantile boundary many frames later.
void orvia_phases(float step, float *out, size_t count) {
    for (size_t i = 0; i < count / 2; ++i) {
        float angle = (float)i * step;
        out[2*i] = cosf(angle);
        out[2*i+1] = sinf(angle);
    }
}

void orvia_weights(uint64_t offset, float *out, size_t count) {
    if (offset > sizeof(model) || count > (sizeof(model)-offset)/4) abort();
    memcpy(out, model + offset, 4*count);
}

// Use the signed byte weights in place. Explicitly keep the two
// roundings of each recurrent update, including on FMA-capable targets.
static inline __attribute__((always_inline))
void accumulate(const signed char *weights, size_t stride,
                const float *x, size_t k, float *restrict y, size_t n) {
#pragma clang fp contract(off)
    for (size_t i = 0; i < k; ++i) {
        for (size_t j = 0; j < n; ++j) y[j] += x[i]*weights[i*stride+j];
    }
}

typedef struct {
    uint32_t offset, inputs, outputs, groups, bias, half;
} Matrix;

#if defined(__x86_64__) || defined(_M_X64)
// The decoder file contains finite IEEE binary16 weights. On x86 without
// F16C a scalar conversion may call a runtime helper for every weight.
// Form the exact binary32 representation with integer operations instead.
// Below 2^-14, each step is 2^-24, the spacing of binary32 at 0.5.
static inline float expand_half(uint16_t h) {
    uint32_t magnitude = h & 0x7fff;
    uint32_t sub = 0x3f000000u + magnitude;
    float value;
    memcpy(&value, &sub, 4);
    value -= 0.5f;
    memcpy(&sub, &value, 4);
    uint32_t bits = magnitude < 1024 ? sub : (magnitude << 13) + (112u << 23);
    bits |= (uint32_t)(h & 0x8000) << 16;
    memcpy(&value, &bits, 4);
    return value;
}
#endif

static void portable(const float *x, float *y, const unsigned char *matrix,
                     const float *bias, int k, int half, int relu,
                     size_t rows, size_t stride) {
    for (size_t r = 0; r < rows; ++r, x += k, y += stride) {
        float tile[16] = {0};
        for (int i = 0; i < k; ++i) {
            float weights[16];
            if (half) {
#if defined(__x86_64__) || defined(_M_X64)
                uint16_t h[16];
                memcpy(h, matrix + i*32, 32);
                for (int j = 0; j < 16; ++j) weights[j] = expand_half(h[j]);
#else
                _Float16 h[16];
                memcpy(h, matrix + i*32, 32);
                for (int j = 0; j < 16; ++j) weights[j] = (float)h[j];
#endif
            } else memcpy(weights, matrix + i*64, 64);
            for (int j = 0; j < 16; ++j) tile[j] += weights[j] * x[i];
        }
        for (int j = 0; j < 16; ++j) {
            const float v = tile[j] + (bias ? bias[j] : 0);
            y[j] = relu && v < 0 ? 0 : v;
        }
    }
}

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#ifdef _WIN32
#include <intrin.h>
#include <stdatomic.h>
#endif
#define WIDE __attribute__((target("avx2,fma,f16c")))

static int supports_wide(void) {
#ifdef _WIN32
    // The MSVC runtime does not supply clang's __cpu_model.
    static atomic_int cached;
    int state = atomic_load_explicit(&cached, memory_order_relaxed);
    if (!state) {
        int info[4];
        __cpuid(info, 1);
        const int flags = (1 << 12) | (1 << 27) | (1 << 28) | (1 << 29);
        int ok = (info[2] & flags) == flags && (_xgetbv(0) & 6) == 6;
        __cpuidex(info, 7, 0);
        state = ok && (info[1] & (1 << 5)) ? 1 : -1;
        atomic_store_explicit(&cached, state, memory_order_relaxed);
    }
    return state > 0;
#else
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") &&
           __builtin_cpu_supports("f16c");
#endif
}

// The non-linear noise estimator is sensitive to the rounding of its input.
// Keep the original lane order and fused operations on AVX2 machines without
// requiring AVX2 in the rest of the executable.
static WIDE void decimate(const float *x, const float *taps, float *y) {
    for (int j = 0; j < 320; ++j) {
        const float *t = taps + (j%2)*32, *p = x + (3*j+1)/2;
        __m256 sum = _mm256_setzero_ps();
        for (int k = 0; k < 32; k += 8)
            sum = _mm256_fmadd_ps(_mm256_loadu_ps(p+k), _mm256_loadu_ps(t+k), sum);
        __m128 four = _mm_add_ps(_mm256_castps256_ps128(sum), _mm256_extractf128_ps(sum,1));
        __m128 two = _mm_add_ps(four, _mm_movehl_ps(four,four));
        y[j] = _mm_cvtss_f32(_mm_add_ss(two, _mm_shuffle_ps(two,two,1)));
    }
}

// Reduce -x to an integral power of two and a small residual. Evaluate
// exp(residual) with the same polynomial and rounding as the packed model.
static WIDE inline __m256 logistic(__m256 x) {
    const __m256 one = _mm256_set1_ps(1);
    x = _mm256_sub_ps(_mm256_setzero_ps(), x);
    x = _mm256_max_ps(_mm256_set1_ps(-87), _mm256_min_ps(_mm256_set1_ps(88),x));
    __m256 n = _mm256_round_ps(_mm256_mul_ps(x, _mm256_set1_ps(1.44269504f)),
                               _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
    __m256 f = _mm256_fnmadd_ps(n,_mm256_set1_ps(0.6933594f),x);
    f = _mm256_fnmadd_ps(n,_mm256_set1_ps(-2.1219444e-4f),f);
    const float coef[] = {1.3981999e-3f,8.333452e-3f,4.1665796e-2f,1.6666665e-1f,0.5f};
    __m256 p = _mm256_set1_ps(1.9875691e-4f);
    for (int i = 0; i < 5; ++i) p = _mm256_fmadd_ps(p,f,_mm256_set1_ps(coef[i]));
    p = _mm256_fmadd_ps(p,_mm256_mul_ps(f,f),_mm256_add_ps(f,one));
    __m256i bits = _mm256_add_epi32(_mm256_cvtps_epi32(n),_mm256_set1_epi32(127));
    __m256 scale = _mm256_castsi256_ps(_mm256_slli_epi32(bits,23));
    return _mm256_div_ps(one,_mm256_add_ps(one,_mm256_mul_ps(p,scale)));
}

static WIDE inline __m256 activate(__m256 x) {
    return _mm256_fmsub_ps(_mm256_set1_ps(2),logistic(_mm256_add_ps(x,x)),_mm256_set1_ps(1));
}

static WIDE void gates(const float *a, const float *b, float *h) {
    for (int i = 0; i < 256; i += 8) {
        __m256 z = logistic(_mm256_add_ps(_mm256_loadu_ps(a+i),_mm256_loadu_ps(b+i)));
        __m256 r = logistic(_mm256_add_ps(_mm256_loadu_ps(a+i+256),_mm256_loadu_ps(b+i+256)));
        __m256 n = activate(_mm256_fmadd_ps(r,_mm256_loadu_ps(b+i+512),_mm256_loadu_ps(a+i+512)));
        __m256 delta = _mm256_sub_ps(_mm256_loadu_ps(h+i),n);
        _mm256_storeu_ps(h+i,_mm256_fmadd_ps(z,delta,n));
    }
}

static WIDE void activate_coefficients(float *x) {
    for (int i = 0; i < 960; i += 8) _mm256_storeu_ps(x+i,activate(_mm256_loadu_ps(x+i)));
}

// For a 3x3 feature patch, reuse each set of 32 weights across adjacent
// bins. Keep separate multiply and add to match the feature history exactly.
static WIDE inline __attribute__((always_inline))
void first_channels(const float *history, const float *taps, const float *bias, float *out, size_t width) {
#pragma clang fp contract(off)
    const size_t pitch = width + 2;
    const int split = width == 96;
    for (size_t ch = 0; ch < 64; ch += 32) {
        for (size_t f = 0; f < width; f += 2) {
            __m256 a[4], b[4];
            for (int j = 0; j < 4; ++j)
                a[j] = b[j] = split ? _mm256_setzero_ps() : _mm256_loadu_ps(bias+ch+8*j);
            for (size_t i = 0; i < 9; ++i) {
                size_t k = (split ? 2*(i/3)+ch/32 : i/3)*pitch + i%3 + f;
                __m256 x = _mm256_set1_ps(history[k]), y = _mm256_set1_ps(history[k+1]);
                for (int j = 0; j < 4; ++j) {
                    __m256 w = _mm256_loadu_ps(taps+64*i+ch+8*j);
                    a[j] = _mm256_add_ps(a[j],_mm256_mul_ps(x,w));
                    b[j] = _mm256_add_ps(b[j],_mm256_mul_ps(y,w));
                }
            }
            for (int j = 0; j < 4; ++j) {
                float *dst = out+f*64+ch+8*j;
                _mm256_storeu_ps(dst, split ? a[j] : _mm256_max_ps(a[j],_mm256_setzero_ps()));
                _mm256_storeu_ps(dst+64, split ? b[j] : _mm256_max_ps(b[j],_mm256_setzero_ps()));
            }
        }
    }
}

static WIDE void first(const float *history, const float *taps, const float *bias, float *out, size_t width) {
    if (width==96) first_channels(history,taps,bias,out,96);
    else first_channels(history,taps,bias,out,32);
}

static WIDE inline __m256 weights(const unsigned char *ptr, int half) {
    return half ? _mm256_cvtph_ps(_mm_loadu_si128((const __m128i*)ptr))
                : _mm256_loadu_ps((const float*)ptr);
}

// Compute up to four 16-column tiles together. When both channels use a
// decoder, share each weight load. For a single channel reuse each input
// across four tiles so a pending FMA doesn't serialize the whole row.
static WIDE inline __attribute__((always_inline))
void project_tiles(const float *x, float *y, const unsigned char *matrix,
                   const float *bias, size_t k, int half, int relu, size_t stride,
                   int rows, int tiles, int grouped) {
    const size_t width = half ? 16 : 32;
    const size_t pitch = grouped ? stride : 16;
    __m256 lo[4] = {0}, hi[4] = {0};
    for (size_t i = 0; i < k; ++i) {
        for (int t = 0; t < tiles; ++t) {
            const unsigned char *p = matrix + (t*k+i)*2*width;
            __m256 a = weights(p, half), b = weights(p+width, half);
            for (int r = 0; r < rows; ++r) {
                __m256 value = _mm256_set1_ps(x[(grouped ? t : r)*k+i]);
                int lane = t*rows+r;
                lo[lane] = _mm256_fmadd_ps(value, a, lo[lane]);
                hi[lane] = _mm256_fmadd_ps(value, b, hi[lane]);
            }
        }
    }
    for (int t = 0; t < tiles; ++t) {
        for (int r = 0; r < rows; ++r) {
            int lane = t*rows+r;
            __m256 a = lo[lane], b = hi[lane];
            if (bias) {
                a = _mm256_add_ps(a, _mm256_loadu_ps(bias+t*16));
                b = _mm256_add_ps(b, _mm256_loadu_ps(bias+t*16+8));
            }
            if (relu) {
                a = _mm256_max_ps(a, _mm256_setzero_ps());
                b = _mm256_max_ps(b, _mm256_setzero_ps());
            }
            _mm256_storeu_ps(y+r*stride+t*pitch, a);
            _mm256_storeu_ps(y+r*stride+t*pitch+8, b);
        }
    }
}

static WIDE void wide(const Matrix *m, const float *input, float *output, size_t rows,
                      size_t stride, int relu) {
    const size_t k = m->inputs, n = m->outputs;
    const size_t bytes = m->half ? 2 : 4;
    // Four independent 16-column groups provide eight FMA chains. With
    // one group at a time both accumulators stall on the previous input.
    if (n == 16 && m->groups%4 == 0 && !m->bias) {
        for (size_t g = 0; g < m->groups; g += 4) {
            const unsigned char *w = model + m->offset + g*16*k*bytes;
            project_tiles(input+g*k,output+g*stride,w,NULL,k,m->half,relu,stride,1,4,1);
        }
        return;
    }
    for (size_t g = 0; g < m->groups; ++g) {
        for (size_t col = 0; col < n; ) {
            const float *x = input + g*k;
            float *y = output + g*stride + col;
            const unsigned char *w = model + m->offset + (g*n+col)*k*bytes;
            const float *bias = m->bias ? (const float *)(model+m->bias)+col : NULL;
            if (rows == 1 && col+64 <= n) {
                project_tiles(x,y,w,bias,k,m->half,relu,stride,1,4,0);
                col += 64;
            } else if (rows <= 2 && col+32 <= n) {
                if (rows == 2) project_tiles(x,y,w,bias,k,m->half,relu,stride,2,2,0);
                else project_tiles(x,y,w,bias,k,m->half,relu,stride,1,2,0);
                col += 32;
            } else {
                if (rows == 1) project_tiles(x,y,w,bias,k,m->half,relu,stride,1,1,0);
                else if (rows == 2) project_tiles(x,y,w,bias,k,m->half,relu,stride,2,1,0);
                else for (size_t i = 0; i < rows; i += 4) {
                    project_tiles(x+i*k,y+i*stride,w,bias,k,m->half,relu,stride,4,1,0);
                }
                col += 16;
            }
        }
    }
}
#endif

#if defined(__x86_64__) || defined(_M_X64)
static WIDE void accumulate_wide(const signed char *w, size_t stride, const float *x,
                                 size_t k, float *y, size_t n) {
    accumulate(w,stride,x,k,y,n);
}
#endif

void orvia_project8(uint64_t offset, uint64_t stride, uint64_t bias, const float *x,
                    size_t k, float *y, size_t n) {
    if (k == 0 || k > 114 || n == 0 || n > stride || stride > 288 ||
        offset > sizeof(rnnoise) || (k-1)*stride+n > sizeof(rnnoise)-offset ||
        bias > sizeof(rnnoise)-n) abort();
    const signed char *data = (const signed char *)rnnoise;
    if (bias) {
        for (size_t j = 0; j < n; ++j) y[j] = data[bias+j];
    }
#if defined(__x86_64__) || defined(_M_X64)
    if (supports_wide()) {
        accumulate_wide(data+offset,stride,x,k,y,n);
        return;
    }
#endif
    accumulate(data+offset,stride,x,k,y,n);
}

uint32_t orvia_first(const float *history, size_t nh, const float *taps, size_t nt,
                     const float *bias, size_t nb, float *out, size_t n) {
    if (!((nh == 102 && n == 2048) || (nh == 588 && n == 6144)) || nt != 576 || nb != 64) abort();
#if defined(__x86_64__) || defined(_M_X64)
    if (supports_wide()) {
        first(history,taps,bias,out,n/64);
        return 1;
    }
#else
    (void)history; (void)taps; (void)bias; (void)out;
#endif
    return 0;
}

uint32_t orvia_gates(const float *a, size_t na, const float *b, size_t nb, float *h, size_t nh) {
    if (na != 768 || nb != 768 || nh != 256) abort();
#if defined(__x86_64__) || defined(_M_X64)
    if (supports_wide()) {
        gates(a,b,h);
        return 1;
    }
#else
    (void)a; (void)b; (void)h;
#endif
    return 0;
}

uint32_t orvia_activate(float *x, size_t n) {
    if (n != 960) abort();
#if defined(__x86_64__) || defined(_M_X64)
    if (supports_wide()) {
        activate_coefficients(x);
        return 1;
    }
#else
    (void)x;
#endif
    return 0;
}

uint32_t orvia_decimate(const float *x, size_t len, const float *taps, size_t count,
                        float *out, size_t frames) {
    if (len != 513 || count < 64 || frames != 320) abort();
#if defined(__x86_64__) || defined(_M_X64)
    if (supports_wide()) {
        decimate(x,taps,out);
        return 1;
    }
#else
    (void)x; (void)taps; (void)out;
#endif
    return 0;
}

void orvia_project(const Matrix *m, const float *input, size_t in_count,
                   float *output, size_t out_count, uint32_t rows, uint32_t stride,
                   uint32_t relu) {
    const size_t k = m->inputs, n = m->outputs, groups = m->groups;
    const size_t width = m->half ? 2 : 4;
    if (k == 0 || k > 1024 || n == 0 || n%16 || n > 1024 || !groups || groups > 64 ||
        !rows || rows > 96 || (rows != 1 && rows != 2 && rows%4) ||
        (groups != 1 && rows != 1) || stride > 1024 ||
        m->offset + groups*k*n*width > sizeof(model) ||
        (m->bias && m->bias + n*4 > sizeof(model)) ||
        groups*rows*k > in_count || (groups*rows-1)*stride+n > out_count) abort();
    const float *bias = m->bias ? (const float*)(model+m->bias) : NULL;
#if defined(__x86_64__) || defined(_M_X64)
    if (supports_wide()) {
        wide(m, input, output, rows, stride, relu);
        return;
    }
#endif
    for (size_t g = 0; g < groups; ++g) {
        for (size_t j = 0; j < n; j += 16) {
            const unsigned char *weights = model + m->offset + (g*n+j)*k*width;
            portable(input+g*k, output+g*stride+j, weights, bias ? bias+j : NULL,
                   (int)k, m->half, relu, rows, stride);
        }
    }
}
