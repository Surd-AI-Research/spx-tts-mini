// Host emulation of the ESP32-S3 20-bit saturating dot product.
// Modified by SurdAI from tiny-voca-esp32s3. See ../src/LICENSE and ../src/UPSTREAM.md.
#include "tv_kernels.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

uint64_t tv_time_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + ts.tv_nsec / 1000;
}

void *tv_alloc(size_t n) {
    void *p = NULL;
    if (posix_memalign(&p, 16, n + 64)) {
        fprintf(stderr, "tv: out of memory (%zu bytes)\n", n);
        abort();
    }
    return p;
}

void tv_free(void *p) { free(p); }

void *tv_alloc_fast(size_t n) { return tv_alloc(n); }

void tv_kernels_init(void) {}

int tv_linear_prepare(tv_linear *layer) { (void)layer; return 0; }
void tv_linear_release(tv_linear *layer) { (void)layer; }

// All 16 output weights are present even in the last, partly filled block.
// The optional preload applies only to active channels.
static int dot16_scalar(const int8_t *xt, const int8_t *w, int count,
                        const int32_t *pre, int width, int32_t *sum) {
    int saturated = 0;
    int32_t acc[16] = {0};
    if (pre)
        for (int i = 0; i < width; ++i) acc[i] = pre[i];
    int32_t clipped[16] = {0};
    for (int k = 0; k < count; ++k) {
        for (int i = 0; i < 16; ++i) {
            int32_t a = acc[i] + xt[k] * w[k * 16 + i];
            int32_t b = a > TV_QACC_MAX ? TV_QACC_MAX : a;
            acc[i] = b < -TV_QACC_MAX - 1 ? -TV_QACC_MAX - 1 : b;
            clipped[i] += acc[i] != a;
        }
    }
    for (int i = 0; i < width; ++i) {
        sum[i] += acc[i] - (pre ? pre[i] : 0);
        saturated += clipped[i];
    }
    return saturated;
}

#if !defined(SPX_DISABLE_AVX2) && (defined(__x86_64__) || defined(__i386__)) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#define SPX_DISPATCH_AVX2 1

// Compile only this function for AVX2. No global ISA flags are needed.
// Sign-extend weights before multiplying and clamp each partial sum
// to the S3 accumulator range, including the first and last products.
__attribute__((target("avx2"), noinline))
static int dot16_avx2(const int8_t *xt, const int8_t *w, int count,
                      const int32_t *pre, int width, int32_t *sum) {
    const __m256i hi = _mm256_set1_epi32(TV_QACC_MAX);
    const __m256i lo = _mm256_set1_epi32(-TV_QACC_MAX - 1);
    int32_t initial[16] = {0};
    if (pre)
        for (int i = 0; i < width; ++i) initial[i] = pre[i];
    const __m256i p0 = _mm256_loadu_si256((const __m256i *)initial);
    const __m256i p1 = _mm256_loadu_si256((const __m256i *)(initial + 8));
    __m256i a0 = p0, a1 = p1;
    __m256i clips0 = _mm256_set1_epi32(count), clips1 = clips0;
    for (int k = 0; k < count; ++k) {
        const __m256i value = _mm256_set1_epi32(xt[k]);
        const __m256i w0 = _mm256_cvtepi8_epi32(_mm_loadl_epi64((const __m128i *)(w + k * 16)));
        const __m256i w1 = _mm256_cvtepi8_epi32(_mm_loadl_epi64((const __m128i *)(w + k * 16 + 8)));
        const __m256i d0 = _mm256_mullo_epi32(w0, value);
        const __m256i d1 = _mm256_mullo_epi32(w1, value);
        const __m256i s0 = _mm256_add_epi32(a0, d0);
        const __m256i s1 = _mm256_add_epi32(a1, d1);
        a0 = _mm256_min_epi32(hi, _mm256_max_epi32(lo, s0));
        a1 = _mm256_min_epi32(hi, _mm256_max_epi32(lo, s1));
        // A true comparison supplies -1. Subtract each unclipped step.
        clips0 = _mm256_add_epi32(clips0, _mm256_cmpeq_epi32(a0, s0));
        clips1 = _mm256_add_epi32(clips1, _mm256_cmpeq_epi32(a1, s1));
    }
    int32_t delta[16], clips[16];
    _mm256_storeu_si256((__m256i *)delta, _mm256_sub_epi32(a0, p0));
    _mm256_storeu_si256((__m256i *)(delta + 8), _mm256_sub_epi32(a1, p1));
    _mm256_storeu_si256((__m256i *)clips, clips0);
    _mm256_storeu_si256((__m256i *)(clips + 8), clips1);
    int saturated = 0;
    for (int i = 0; i < width; ++i) {
        sum[i] += delta[i];
        saturated += clips[i];
    }
    return saturated;
}
#endif

typedef int (*dot16_fn)(const int8_t *, const int8_t *, int, const int32_t *, int, int32_t *);

long tv_linear_run(const tv_linear *layer, const int8_t *x, int rows, void *out, const tv_epilogue *ep) {
    dot16_fn dot16 = dot16_scalar;
#ifdef SPX_DISPATCH_AVX2
    if (__builtin_cpu_supports("avx2")) dot16 = dot16_avx2;
#endif
    const int K = layer->K, N = layer->N, chunk = K / layer->chunks;
    long saturated = 0;
    for (int n = 0; n < N; n += 16) {
        const int width = N - n < 16 ? N - n : 16;
        const int8_t *weight = layer->wq + (size_t)n * K;
        float scale[16];
        for (int i = 0; i < width; ++i) scale[i] = layer->in_scale * layer->ws[n + i];
        for (int t = 0; t < rows; ++t) {
            const int8_t *xt = x + (size_t)t * K;
            int32_t sum[16] = {0};
            for (int c = 0; c < layer->chunks; ++c) {
                const int32_t *pre = layer->pre ? layer->pre + c * N + n : NULL;
                const int offset = c * chunk;
                saturated += dot16(xt + offset, weight + offset * 16, chunk, pre, width, sum);
            }
            float y[16];
            for (int i = 0; i < width; ++i)
                y[i] = (float)sum[i] * scale[i] + layer->bias[n + i];
            if (ep->mode == TV_EPI_QKV) {
                tv_qkv_write16((const tv_emit_qkv *)ep, t, n, y);
            } else {
                for (int i = 0; i < width; ++i)
                    tv_epilogue_put(ep, out, (size_t)t * N + n + i, y[i]);
            }
        }
    }
    return saturated;
}

void tv_parallel2(void (*fn)(void *), void *a, void *b) { fn(a); fn(b); }

static int32_t dot48(const int8_t *q, const int8_t *k) {
    int32_t s = 0;
    for (int i = 0; i < 48; i++) s += q[i] * k[i];
    return s;
}

int32_t tv_attn_max48(const int8_t *q, const int8_t *K, int n, int32_t m) {
    for (int t = 0; t < n; t++) {
        int32_t d = dot48(q, K + (size_t)t * 48);
        if (d > m) m = d;
    }
    return m;
}

int32_t tv_attn_weights48(const int8_t *q, const int8_t *K, int n, int32_t m, const uint8_t *lut, uint32_t lim, int8_t *w) {
    int32_t total = 0;
    for (int t = 0; t < n; t++) {
        uint32_t gap = (uint32_t)(m - dot48(q, K + (size_t)t * 48));
        w[t] = (int8_t)lut[gap < lim ? gap : lim];
        total += (uint8_t)w[t];
    }
    return total;
}

void tv_attn_pv48(const int8_t *w, const int8_t *v, int32_t *acc) {
    for (int d = 0; d < 48; d++) {
        int32_t s = 0;
        for (int t = 0; t < 128; t++) s += w[t] * v[d * 128 + t];
        acc[d] += s;
    }
}
