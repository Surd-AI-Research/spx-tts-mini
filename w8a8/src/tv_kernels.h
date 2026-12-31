// Shared interfaces for the host reference and ESP32-S3 PIE kernels.
// Modified by SurdAI from tiny-voca-esp32s3. See LICENSE and UPSTREAM.md.
#pragma once
#include "tv.h"
#include <math.h>
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

// 16-byte aligned, with at least 64 bytes of readable slack after n (kernels over-read).
void *tv_alloc(size_t n);
// The same, in faster memory when there is room (small buffers the kernels read a lot).
void *tv_alloc_fast(size_t n);
void tv_free(void *p);

void tv_kernels_init(void);
// Per-linear preparation after loading (e.g. packing QACC preloads). Returns 0 on success.
int tv_linear_prepare(tv_linear *L);
void tv_linear_release(tv_linear *L);

// What happens to each output y = acc * (L->in_scale * L->ws[n]) + L->bias[n]:
enum { TV_EPI_STORE,        // out (float*)[t][n] = y
       TV_EPI_ADD,          // out (float*)[t][n] += y            (residual stream)
       TV_EPI_Q8 };         // out (int8_t*)[t][n] = lut[q + 128] or q, q = round(y * inv) clamped to +-127
typedef struct {
    int mode;
    float inv;
    const int8_t *lut;
} tv_epilogue;

#define TV_EPI_QKV 3
typedef struct {
    tv_epilogue base;
    int first,span;
    const float *cos_t,*sin_t;
    int8_t *q,*k,*v;
    float invq,invk,invv;
} tv_emit_qkv;

// acc = sum_k x[t][k] * w[n][k] with QACC semantics (per-chunk preload, 20-bit lanes), then the
// epilogue. x: [T][K] rows, K % 32 == 0. Returns the number of saturated lanes seen (must be 0).
long tv_linear_run(const tv_linear *L, const int8_t *x, int T, void *out, const tv_epilogue *e);

// The engine's float -> int8 rounding (half to even), shared by both backends.
static inline int8_t tv_quant(float x, float inv) {
#if CONFIG_IDF_TARGET_ESP32S3
    int n;
    __asm__("round.s %0, %1, 0" : "=a"(n) : "f"(x * inv));
    return (int8_t)(n > 127 ? 127 : n < -127 ? -127 : n);
#else
    float q = x * inv;
    q = q > 127.0f ? 127.0f : q < -127.0f ? -127.0f : q;
    return (int8_t)((int32_t)(q + 12582912.0f) - 12582912);
#endif
}

#define TV_EPI_SILU 4
#define SILU_BINS 4096
static inline int8_t silu_code(float x, float inv, const int8_t *lut) {
    // The mantissa carries the nearest bin index for |x| < 8.
    union { float f; uint32_t u; } bin={ .f=x*256.0f+12582912.0f };
    uint32_t i=bin.u-(0x4b400000u-SILU_BINS/2);
    if(i<SILU_BINS && lut) {
        int8_t v=lut[i];
        if (v!=INT8_MIN) return v;
    }
    return tv_quant(x/(1.0f+expf(-x)),inv);
}

// Consume the register tile as soon as its last dot is available. Avoid the
// 144 KiB external float workspace and a round trip through PSRAM per block.
static inline void tv_qkv_write16(const tv_emit_qkv *e, int r, int oc, const float *y) {
    const int dim=TV_HEAD_DIM, pos=r+e->first;
    const int at=pos<e->span ? pos : pos%e->span;
    const int channel=oc%TV_C, head=channel/TV_HEAD_DIM, d=channel%TV_HEAD_DIM;
    if(oc>=2*TV_C) {
        int8_t *v=e->v + head*e->span*dim + (at/128)*(128*TV_HEAD_DIM) + d*128 + at%128;
        for(int j=0;j<16;j++) v[j*128]=tv_quant(y[j],e->invv);
        return;
    }
    int8_t *dst=oc<TV_C ? e->q+at*TV_C+channel : e->k+(head*e->span+at)*dim+d;
    const int ix=pos*(TV_HEAD_DIM/2)+d/2;
    const float *cs=e->cos_t+ix,*sn=e->sin_t+ix;
    float inv=oc<TV_C ? e->invq : e->invk;
    for(int j=0;j<8;j++){
        float a=y[2*j],b=y[2*j+1];
        dst[2*j]=tv_quant(a*cs[j]-b*sn[j],inv);
        dst[2*j+1]=tv_quant(a*sn[j]+b*cs[j],inv);
    }
}

static inline void tv_epilogue_put(const tv_epilogue *e, void *out, size_t at, float y) {
    if (e->mode == TV_EPI_STORE) ((float *)out)[at] = y;
    else if (e->mode == TV_EPI_ADD) ((float *)out)[at] += y;
    else if (e->mode == TV_EPI_SILU) ((int8_t *)out)[at] = silu_code(y, e->inv, e->lut);
    else {
        int8_t q = tv_quant(y, e->inv);
        ((int8_t *)out)[at] = e->lut ? e->lut[q + 128] : q;
    }
}

// Runs fn(a) and fn(b), on the two cores where there are two. fn must not call tv_linear_run.
void tv_parallel2(void (*fn)(void *), void *a, void *b);

// Attention over one head (dimension 48), dots d[t] = q . K[t*48 : t*48+48] for t < n:
// max(m, d[0..n)).
int32_t tv_attn_max48(const int8_t *q, const int8_t *K, int n, int32_t m);
// w[t] = lut[min(m - d[t], lim)] for t < n (lut[lim] must be 0); returns the sum of the w[t].
int32_t tv_attn_weights48(const int8_t *q, const int8_t *K, int n, int32_t m, const uint8_t *lut, uint32_t lim, int8_t *w);
// acc[d] += sum_t w[t] * v[d*128 + t] for d < 48, t < 128 (one key chunk of transposed values).
void tv_attn_pv48(const int8_t *w, const int8_t *v, int32_t *acc);

#ifdef __cplusplus
}
#endif
