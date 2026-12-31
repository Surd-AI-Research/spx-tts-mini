// ESP32-P4 PIE V2 backend for the tiled W8A8 engine.
#include "tv_kernels.h"

#include <stdio.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

void spx_p4_matvec16(const int8_t *x, const int8_t *weights, unsigned k, int32_t *out);
void spx_p4_dot_q48(const int8_t *q, const int8_t *keys, int rows, int32_t *out);
void spx_dot_rows_s8(const int8_t *input, unsigned stride, const int8_t *weights,
                      unsigned groups, unsigned rows, int32_t *out);

uint64_t tv_time_us(void) { return esp_timer_get_time(); }

void *tv_alloc(size_t n) {
    void *p = heap_caps_aligned_alloc(16, n + 64, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = heap_caps_aligned_alloc(16, n + 64, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!p) {
        printf("SPX_ERROR P4 buffer allocation %u bytes\n", (unsigned)n);
        abort();
    }
    return p;
}

void *tv_alloc_fast(size_t n) {
    void *p = NULL;
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 96 * 1024)
        p = heap_caps_aligned_alloc(16, n + 64, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return p ? p : tv_alloc(n);
}

void tv_free(void *p) { heap_caps_free(p); }

static SemaphoreHandle_t available, complete;
static void (*worker_fn)(void *);
static void *worker_arg;

static void worker(void *unused) {
    (void)unused;
    for (;;) {
        xSemaphoreTake(available, portMAX_DELAY);
        worker_fn(worker_arg);
        xSemaphoreGive(complete);
    }
}

void tv_kernels_init(void) {
    if (available) return;
    // The P4 stores 16 int32 lanes. Exercise sums above the S3's 20-bit rail and check lane order.
    int8_t x[64] __attribute__((aligned(16)));
    int8_t w[64 * 16] __attribute__((aligned(16)));
    int32_t accum[16] __attribute__((aligned(16)));
    for (int k = 0; k < 64; ++k) {
        x[k] = 126 - k % 3;
        for (int lane = 0; lane < 16; ++lane) w[k * 16 + lane] = 126 - lane * 8 - k % 7;
    }
    spx_p4_matvec16(x, w, 64, accum);
    for (int lane = 0; lane < 16; ++lane) {
        int expected = 0;
        for (int k = 0; k < 64; ++k) expected += x[k] * w[k * 16 + lane];
        if (accum[lane] != expected) {
            printf("SPX_ERROR QACC lane %d expected=%d actual=%ld\n", lane, expected, (long)accum[lane]);
            abort();
        }
    }
    printf("SPX_KERNEL p4_qacc16 selftest=ok\n");
    available = xSemaphoreCreateBinary();
    complete = xSemaphoreCreateBinary();
    if (!available || !complete ||
        xTaskCreatePinnedToCore(worker, "spx_pie", 8192, NULL, configMAX_PRIORITIES - 2, NULL, 1) != pdPASS)
        abort();
}

void tv_parallel2(void (*fn)(void *), void *a, void *b) {
    worker_fn = fn;
    worker_arg = b;
    xSemaphoreGive(available);
    fn(a);
    xSemaphoreTake(complete, portMAX_DELAY);
}

int tv_linear_prepare(tv_linear *L) {
    if (L->K % 32) return -1;
    float *scale = heap_caps_malloc((size_t)L->N * sizeof(*scale), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!scale) return -1;
    for (int n = 0; n < L->N; ++n) scale[n] = L->in_scale * L->ws[n];
    L->backend = scale;
    return 0;
}

void tv_linear_release(tv_linear *L) {
    heap_caps_free(L->backend);
    L->backend = NULL;
}

typedef struct {
    const tv_linear *linear;
    const int8_t *input;
    void *output;
    const tv_epilogue *epilogue;
    int rows, first, last;
} matmul_job;

static void matmul_run(void *data) {
    const matmul_job *job = data;
    const tv_linear *L = job->linear;
    const float *scale = L->backend;
    int32_t totals[16] __attribute__((aligned(16)));
    for (int block = job->first; block < job->last; ++block) {
        const int first = block * 16;
        const int count = L->N - first < 16 ? L->N - first : 16;
        const int8_t *weights = L->wq + (size_t)first * L->K;
        for (int t = 0; t < job->rows; ++t) {
            // S3's chunk centering preserves the same sum below saturation. P4's int32 lanes
            // can hold the original aggregate, so they take the whole input row.
            spx_p4_matvec16(job->input + (size_t)t * L->K, weights, L->K, totals);
            const size_t at = (size_t)t * L->N + first;
            for (int n = 0; n < count; ++n) {
                const float y = (float)totals[n] * scale[first + n] + L->bias[first + n];
                tv_epilogue_put(job->epilogue, job->output, at + n, y);
            }
        }
    }
}

long tv_linear_run(const tv_linear *L, const int8_t *x, int T, void *out, const tv_epilogue *epilogue) {
    const int blocks = (L->N + 15) / 16;
    matmul_job a = {L, x, out, epilogue, T, 0, blocks};
    if (blocks >= 2) {
        a.last = blocks / 2;
        matmul_job b = {L, x, out, epilogue, T, a.last, blocks};
        tv_parallel2(matmul_run, &a, &b);
    } else {
        matmul_run(&a);
    }
    return 0;
}

int32_t tv_attn_max48(const int8_t *q, const int8_t *keys, int n, int32_t maximum) {
    int32_t dots[128];
    spx_p4_dot_q48(q, keys, n, dots);
    for (int i = 0; i < n; ++i)
        if (dots[i] > maximum) maximum = dots[i];
    return maximum;
}

int32_t tv_attn_weights48(const int8_t *q, const int8_t *keys, int n, int32_t maximum,
                          const uint8_t *table, uint32_t limit, int8_t *weights) {
    int32_t dots[128], sum = 0;
    spx_p4_dot_q48(q, keys, n, dots);
    for (int i = 0; i < n; ++i) {
        const uint32_t gap = (uint32_t)(maximum - dots[i]);
        weights[i] = table[gap < limit ? gap : limit];
        sum += weights[i];
    }
    return sum;
}

void tv_attn_pv48(const int8_t *weights, const int8_t *values, int32_t *accum) {
    int32_t dots[TV_HEAD_DIM];
    spx_dot_rows_s8(values, 128, weights, 8, TV_HEAD_DIM, dots);
    for (int i = 0; i < TV_HEAD_DIM; ++i) accum[i] += dots[i];
}
