// SPX TTS Mini W8A8 model loader and streaming inference.
// Modified by SurdAI from tiny-voca-esp32s3. See LICENSE and UPSTREAM.md.
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include "tv.h"
#include "tv_kernels.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GELU_MIN (-0.16997124f)
#define VOCAB_BOS 1
#define VOCAB_UNK 4
#define FIRST_PHONE 17
#define FIRST_VOWEL 43

// ---------------------------------------------------------------- container
int tv_file_open(tv_file *f, const void *data, size_t size) {
    const uint8_t *p = data;
    if (size < 16 || memcmp(p, "TVQ1", 4)) return -1;
    uint32_t version, count;
    memcpy(&version, p + 4, 4);
    memcpy(&count, p + 8, 4);
    if (version != 1 || count > (size - 16) / sizeof(tv_entry)) return -1;
    f->slots = NULL;
    f->base = p;
    f->entries = (const tv_entry *)(p + 16);
    f->count = count;
    for (uint32_t i = 0; i < count; i++) {
        const tv_entry *e = &f->entries[i];
        if (e->offset > size || e->nbytes > size - e->offset || e->offset % 16) return -1;
    }
    return 0;
}

// An optional, bounded index avoids repeatedly walking the flash directory
// when changing voice. Tensor names are checked on every collision.
#define SLOT_COUNT 1024u
static unsigned tensor_slot(const char *s) {
    unsigned slot = 0;
    for (int i = 0; i < 64 && s[i]; ++i) slot = 31u * slot + (unsigned char)s[i];
    return slot % SLOT_COUNT;
}
const tv_entry *tv_file_find(const tv_file *f, const char *name) {
    if (f->slots) {
        unsigned slot = tensor_slot(name);
        while (f->slots[slot]) {
            const tv_entry *e = &f->entries[f->slots[slot] - 1];
            if (!strncmp(e->name, name, 64)) return e;
            slot = (slot + 1) % SLOT_COUNT;
        }
        return NULL;
    }
    for (uint32_t i = 0; i < f->count; i++)
        if (!strncmp(f->entries[i].name, name, 64)) return &f->entries[i];
    return NULL;
}

const void *tv_file_get(const tv_file *f, const char *name, uint32_t dtype, uint32_t nelem) {
    const tv_entry *e = tv_file_find(f, name);
    static const uint32_t size[] = {4, 1, 4};
    if (!e || e->dtype != dtype || e->nbytes != nelem * size[dtype]) return NULL;
    return f->base + e->offset;
}

// ---------------------------------------------------------------- model loading
typedef struct {
    tv_model *m;
    int failed;
} loader;

static const void *get(loader *L, const char *name, uint32_t dtype, uint32_t nelem) {
    const void *p = tv_file_get(&L->m->file, name, dtype, nelem);
    if (!p && !L->failed) {
        snprintf(L->m->error, sizeof L->m->error, "missing or malformed tensor %.74s (%u elements)", name, (unsigned)nelem);
        L->failed = 1;
    }
    return p;
}

static const float *getf(loader *L, const char *fmt, const char *prefix, uint32_t nelem) {
    char name[96];
    snprintf(name, sizeof name, fmt, prefix);
    return get(L, name, TV_F32, nelem);
}

static float scale_of(loader *L, const char *prefix, const char *point) {
    char name[96];
    snprintf(name, sizeof name, "%s.%s.max", prefix, point);
    const float *v = get(L, name, TV_F32, 1);
    return v ? (float)((double)*v / 127.0) : 1.0f;
}

static void load_linear(loader *L, tv_linear *lin, const char *base, int N, int K, float in_scale, int chunks) {
    char name[96];
    int npad = (N + 15) / 16 * 16;
    lin->N = N, lin->K = K, lin->in_scale = in_scale, lin->chunks = 1, lin->pre = NULL;
    snprintf(name, sizeof name, "%s.wq", base); lin->wq = get(L, name, TV_I8, npad * K);
    snprintf(name, sizeof name, "%s.ws", base); lin->ws = get(L, name, TV_F32, N);
    snprintf(name, sizeof name, "%s.b", base); lin->b = get(L, name, TV_F32, N);
    if (chunks > 1) {
        snprintf(name, sizeof name, "%s.pre", base);
        lin->pre = get(L, name, TV_I32, chunks * N);
        lin->chunks = chunks;
    }
    lin->bias = calloc(N, sizeof(float));
    if (lin->b) memcpy(lin->bias, lin->b, N * sizeof(float));
    if (!L->failed && tv_linear_prepare(lin)) {
        snprintf(L->m->error, sizeof L->m->error, "kernel preparation failed for %s", base);
        L->failed = 1;
    }
}

static float gelu(float x) { return 0.5f * x * (1.0f + erff(x * (float)M_SQRT1_2)); }

static void load_block(loader *L, tv_block *b, const char *prefix) {
    char base[96];
    b->norm1_w = getf(L, "%s.norm1.weight", prefix, TV_C);
    b->norm1_b = getf(L, "%s.norm1.bias", prefix, TV_C);
    b->norm2_w = getf(L, "%s.norm2.weight", prefix, TV_C);
    b->norm2_b = getf(L, "%s.norm2.bias", prefix, TV_C);
    b->dw_w = getf(L, "%s.depthwise.weight", prefix, TV_C * TV_KERNEL);
    b->dw_b = getf(L, "%s.depthwise.bias", prefix, TV_C);
    b->s_ln1 = scale_of(L, prefix, "ln1");
    b->s_q = scale_of(L, prefix, "q");
    b->s_k = scale_of(L, prefix, "k");
    b->s_v = scale_of(L, prefix, "v");
    b->s_attn = scale_of(L, prefix, "attn");
    b->s_dw = scale_of(L, prefix, "dw");
    b->s_pre = scale_of(L, prefix, "pre");
    float gmax = scale_of(L, prefix, "gelu") * 127.0f;     // undo the /127: the stored max
    char name[96];
    snprintf(name, sizeof name, "%s.gelu.max", prefix);
    const float *gm = tv_file_get(&L->m->file, name, TV_F32, 1);
    if (gm) gmax = *gm;
    b->s_gelu = (float)(((double)gmax - (double)GELU_MIN) / 255.0);
    snprintf(base, sizeof base, "%s.attention.qkv", prefix); load_linear(L, &b->qkv, base, 3 * TV_C, TV_C, b->s_ln1, 1);
    snprintf(base, sizeof base, "%s.attention.out", prefix); load_linear(L, &b->out, base, TV_C, TV_C, b->s_attn, 1);
    snprintf(base, sizeof base, "%s.expand", prefix); load_linear(L, &b->expand, base, TV_FF, TV_C, b->s_dw, 1);
    snprintf(base, sizeof base, "%s.project", prefix); load_linear(L, &b->project, base, TV_C, TV_FF, b->s_gelu, 2);
    if (L->failed) return;
    // GELU table: pre code c -> asymmetric gelu code, exactly as the golden model rounds.
    for (int c = -128; c <= 127; c++) {
        float g = gelu((float)(c < -127 ? -127 : c) * b->s_pre);
        float code = rintf((g - GELU_MIN) / b->s_gelu);
        code = code < 0 ? 0 : code > 255 ? 255 : code;
        b->gelu_lut[c + 128] = (int8_t)(code - 128);
    }
    // Attention weights depend only on the integer gap to the row's max dot product.
    double score_scale = (double)b->s_q * b->s_k / sqrt((double)TV_HEAD_DIM);
    b->softmax_n = (int)ceil(log(254.0) / score_scale) + 1;      // 127 * exp(-gap * s) < 0.5 beyond
    b->softmax_lut = malloc(b->softmax_n + 1);
    // Fill each rounded softmax bin once. Both installed voices have
    // exactly the same thresholds as the per-gap double recurrence.
    int g = 0;
    for (int value = 127; value > 0; --value) {
        int stop = (int)ceil(log(127.0 / (value - 0.5)) / score_scale);
        if (stop > b->softmax_n) stop = b->softmax_n;
        memset(b->softmax_lut + g, value, stop - g);
        g = stop;
    }
    memset(b->softmax_lut + g, 0, b->softmax_n + 1 - g);
    // project reads codes q standing for (q + 128) * s_gelu + GELU_MIN: fold the constant part.
    tv_linear *p = &b->project;
    for (int nb = 0; nb < p->N; nb += 16) {
        int sum[16] = {0};
        const int8_t *w = p->wq + nb * p->K;
        for (int k = 0; k < p->K; ++k, w += 16)
            for (int j = 0; j < 16; ++j) sum[j] += w[j];
        for (int j = 0; j < 16 && nb+j < p->N; ++j) {
            int n = nb+j;
            p->bias[n] = p->b[n] + p->ws[n] * (128.0f * b->s_gelu + GELU_MIN) * (float)sum[j];
        }
    }
}

static void load_stack(loader *L, tv_stack *s, tv_block *storage, const char *name, int count) {
    char prefix[96];
    s->blocks = storage;
    s->count = count;
    for (int i = 0; i < count; i++) {
        snprintf(prefix, sizeof prefix, "%s.blocks.%d", name, i);
        load_block(L, &storage[i], prefix);
    }
    s->norm_w = getf(L, "%s.norm.weight", name, TV_C);
    s->norm_b = getf(L, "%s.norm.bias", name, TV_C);
}

// For each 1/256-wide input bin, use its quantized SiLU code only when
// the entire bin maps to that code. |SiLU'| < 1.1, so the radius in SiLU
// space is below 1.1/512. The excess margin covers expf and float roundoff.
// Ambiguous bins and outliers use the original scalar expression.
static void prepare_silu(tv_residual *r) {
    float inv=1.0f/r->project.in_scale;
    r->silu_lut=malloc(SILU_BINS);
    if (!r->silu_lut) return;
    for(int i=0;i<SILU_BINS;i++){
        float x=(i-SILU_BINS/2)*(1.0f/256.0f);
        float y=x/(1.0f+expf(-x));
        int8_t lo=tv_quant(y-0.00220f,inv), hi=tv_quant(y+0.00220f,inv);
        r->silu_lut[i]=lo==hi ? lo : INT8_MIN;
    }
}
static void load_residual(loader *L, tv_residual *r, const char *base, int width, int outputs) {
    char key[64];
    snprintf(key, sizeof key, "%s.expand", base);
    load_linear(L, &r->expand, key, width, TV_C, scale_of(L, base, "in"), 1);
    snprintf(key, sizeof key, "%s.project", base);
    load_linear(L, &r->project, key, outputs, width, scale_of(L, base, "silu"), 1);
    if (!L->failed) prepare_silu(r);
}

// A single stationary rotary basis is shared across the three stacks.
// No utterance data is stored here.
#define ROPE_CAP 420
static float *rope_base;
static void rotary_rows(int t0, int rows, float *cos_t, float *sin_t);
int tv_model_init(tv_model *m, const void *data, size_t size) {
    memset(m, 0, sizeof *m);
    tv_kernels_init();
    if (!rope_base) {
        rope_base=malloc(ROPE_CAP*TV_HEAD_DIM*sizeof(float));
        if(rope_base) rotary_rows(0,ROPE_CAP,rope_base,rope_base+ROPE_CAP*TV_HEAD_DIM/2);
    }
    if (tv_file_open(&m->file, data, size)) {
        snprintf(m->error, sizeof m->error, "not a TVQ1 file");
        return -1;
    }
    tv_file *file = &m->file;
    if (file->count < SLOT_COUNT) file->slots = calloc(SLOT_COUNT, sizeof(uint16_t));
    if (file->slots) {
        for (unsigned i = 0; i < file->count; ++i) {
            unsigned slot = tensor_slot(file->entries[i].name);
            while (file->slots[slot]) slot = (slot + 1) % SLOT_COUNT;
            file->slots[slot] = i + 1;
        }
    }
    loader L = {m, 0};
    const int32_t *meta = tv_file_get(&m->file, "spx.meta", TV_I32, 7);
    if (!meta) {
        snprintf(m->error, sizeof m->error, "missing SPX W8A8 metadata");
        return -1;
    }
    m->vocab_count = meta[0];
    m->stress_count = meta[1];
    m->voice_count = meta[2];
    if (m->vocab_count <= 0 || m->vocab_count > 4096 || m->stress_count != 8 || m->voice_count != 1) {
        snprintf(m->error, sizeof m->error, "invalid SPX model dimensions");
        return -1;
    }
    for (int i = 3; i < 7; i++) if (meta[i] <= 0 || meta[i] >= m->vocab_count) {
        snprintf(m->error, sizeof m->error, "invalid SPX token metadata");
        return -1;
    }
    m->zh_token = meta[3];
    m->en_token = meta[4];
    m->space_token = meta[5];
    m->comma_token = meta[6];
    m->languages = get(&L, "languages.weight", TV_F32, 3 * TV_C);
    m->phone_kind = get(&L, "spx.phone_kind", TV_I8, m->vocab_count);
    if (tv_file_find(&m->file, "tone.curves")) {
        m->tone_curves = get(&L, "tone.curves", TV_F32, 25);
        const float *retain = get(&L, "tone.retain", TV_F32, 1);
        if (retain) m->tone_retain = *retain;
    }
    if (L.failed) return -1;
    m->tokens = get(&L, "tokens.weight", TV_F32, m->vocab_count * TV_C);
    m->stress = get(&L, "stress.weight", TV_F32, m->stress_count * TV_C);
    m->voices = get(&L, "voices.weight", TV_F32, m->voice_count * TV_C);
    m->frame_voices = get(&L, "frame_voices.weight", TV_F32, m->voice_count * TV_C);
    load_stack(&L, &m->encoder, m->block_storage, "encoder", 4);
    load_stack(&L, &m->prosody, m->block_storage + 4, "prosody_stack", 2);
    load_stack(&L, &m->acoustic, m->block_storage + 6, "acoustic_stack", 5);
    for (int i = 0; i < 1; ++i) {
        tv_duration *head = &m->duration[i];
        const char *name = "duration";
        load_linear(&L, &head->conv1, "duration.conv1", TV_PRED, 3 * TV_C, scale_of(&L, "dur", "in"), 1);
        load_linear(&L, &head->conv2, "duration.conv2", TV_PRED, 3 * TV_PRED, scale_of(&L, "dur", "h1"), 1);
        head->norm1_w = getf(&L, "%s.norm1.weight", name, TV_PRED);
        head->norm1_b = getf(&L, "%s.norm1.bias", name, TV_PRED);
        head->norm2_w = getf(&L, "%s.norm2.weight", name, TV_PRED);
        head->norm2_b = getf(&L, "%s.norm2.bias", name, TV_PRED);
        head->out_w = getf(&L, "%s.out.weight", name, 2 * TV_PRED);
        head->out_b = getf(&L, "%s.out.bias", name, 2);
    }
    load_residual(&L, &m->text_delta, "text_residual", 384, TV_C);
    load_residual(&L, &m->prosody_delta, "prosody_residual", 256, TV_C);
    load_residual(&L, &m->harmonic_delta, "vocoder.harmonic_residual", 384, 98);
    load_residual(&L, &m->noise_delta, "vocoder.noise_residual", 160, 36);
    m->frame_pos_w = get(&L, "frame_position.weight", TV_F32, TV_C * 3);
    m->frame_pos_b = get(&L, "frame_position.bias", TV_F32, TV_C);
    m->prosody_head_w = get(&L, "prosody_head.weight", TV_F32, 3 * TV_C);
    m->prosody_head_b = get(&L, "prosody_head.bias", TV_F32, 3);
    m->prosody_proj_w = get(&L, "prosody_projection.weight", TV_F32, TV_C * 3);
    m->prosody_proj_b = get(&L, "prosody_projection.bias", TV_F32, TV_C);
    m->s_voc = scale_of(&L, "voc", "in");
    load_linear(&L, &m->harmonic, "vocoder.harmonic", 98, TV_C, m->s_voc, 1);
    load_linear(&L, &m->noise, "vocoder.noise", 36, TV_C, m->s_voc, 1);
    free(file->slots); file->slots = NULL;
    return L.failed ? -1 : 0;
}

static void free_linear(tv_linear *l) { tv_linear_release(l); free(l->bias); l->bias = NULL; }

void tv_model_free(tv_model *m) {
    free(m->file.slots); m->file.slots = NULL;
    for (int i = 0; i < 11; i++) {
        tv_block *b = &m->block_storage[i];
        free_linear(&b->qkv); free_linear(&b->out); free_linear(&b->expand); free_linear(&b->project);
        free(b->softmax_lut); b->softmax_lut = NULL;
    }
    for (int i = 0; i < 2; ++i) {
        free_linear(&m->duration[i].conv1);
        free_linear(&m->duration[i].conv2);
    }
    tv_residual *branches[] = {&m->text_delta, &m->prosody_delta, &m->harmonic_delta, &m->noise_delta};
    for (int i = 0; i < 4; ++i) {
        free_linear(&branches[i]->expand);
        free_linear(&branches[i]->project);
        free(branches[i]->silu_lut); branches[i]->silu_lut=NULL;
    }
    free_linear(&m->harmonic); free_linear(&m->noise);
}

// ---------------------------------------------------------------- profiling
uint64_t tv_prof[TV_P_COUNT];
static const char *const prof_names[TV_P_COUNT] = {"matmul (int8)", "matmul epilogue", "attention pass 1 (cpu)",
    "softmax", "attention pass 2 (cpu)",
    "layernorm", "depthwise conv", "quantize", "gelu table", "rotary + q/k/v codes", "vocoder cepstrum", "vocoder stft filter",
    "vocoder pulses"};
void tv_profile_reset(void) { memset(tv_prof, 0, sizeof tv_prof); }
void tv_profile_report(void) {
    uint64_t total = 0;
    for (int i = 0; i < TV_P_COUNT; i++) total += tv_prof[i];
    for (int i = 0; i < TV_P_COUNT; i++)
        printf("  %-22s %9.1f ms  %5.1f%%\n", prof_names[i], tv_prof[i] / 1000.0, total ? 100.0 * tv_prof[i] / total : 0.0);
    printf("  %-22s %9.1f ms\n", "(sum of the above)", total / 1000.0);
}

// ---------------------------------------------------------------- ops
typedef struct {
    const tv_options *opt;
    long saturations;
    int8_t *x_tmp, *expanded;
} ctx;
static void dbg(ctx *c, const char *name, int dtype, const void *data, int rows, int cols) {
    if (c->opt->debug) c->opt->debug(c->opt->debug_user, name, dtype, data, rows, cols);
}

#define xmalloc tv_alloc


static void quantize(const float *x, int n, float scale, int8_t *q) {
    uint64_t t0 = tv_time_us();
    const float inv = 1.0f / scale;
    for (int i = 0; i < n; i++) q[i] = tv_quant(x[i], inv);
    tv_prof[TV_P_QUANT] += tv_time_us() - t0;
}

// y = dequantized matmul + bias (float output).
static void linear_f(ctx *c, const tv_linear *L, const int8_t *x, int T, float *y) {
    tv_epilogue e = {TV_EPI_STORE, 0, NULL};
    TV_PROF(TV_P_MATMUL, c->saturations += tv_linear_run(L, x, T, y, &e));
}

// residual[t][n] += linear output
static void linear_add(ctx *c, const tv_linear *L, const int8_t *x, int T, float *residual) {
    tv_epilogue e = {TV_EPI_ADD, 0, NULL};
    TV_PROF(TV_P_MATMUL, c->saturations += tv_linear_run(L, x, T, residual, &e));
}

// out = lut[quantized linear output] (int8)
static void linear_q8(ctx *c, const tv_linear *L, const int8_t *x, int T, int8_t *out, float scale, const int8_t *lut) {
    tv_epilogue e = {TV_EPI_Q8, 1.0f / scale, lut};
    TV_PROF(TV_P_MATMUL, c->saturations += tv_linear_run(L, x, T, out, &e));
}

// LayerNorm straight to int8 codes (same arithmetic as layer_norm followed by quantize).
static void layer_norm_q8_rows(const float *x, int t_begin, int T, int C, const float *w, const float *b, float scale, int8_t *q) {
    const float qinv = 1.0f / scale;
    for (int t = t_begin; t < T; t++) {
        const float *xt = x + (size_t)t * C;
        int8_t *qt = q + (size_t)t * C;
        float mean = 0, var = 0;
        for (int i = 0; i < C; i++) mean += xt[i];
        mean /= C;
        for (int i = 0; i < C; i++) var += (xt[i] - mean) * (xt[i] - mean);
        float inv = 1.0f / sqrtf(var / C + 1e-5f);
        for (int i = 0; i < C; i++) {
            float y = (xt[i] - mean) * inv * w[i] + b[i];
            qt[i] = tv_quant(y, qinv);
        }
    }
}

static void layer_norm_rows(const float *x, int t_begin, int T, int C, const float *w, const float *b, float *y) {
    for (int t = t_begin; t < T; t++) {
        const float *xt = x + (size_t)t * C;
        float *yt = y + (size_t)t * C;
        float mean = 0, var = 0;
        for (int i = 0; i < C; i++) mean += xt[i];
        mean /= C;
        for (int i = 0; i < C; i++) var += (xt[i] - mean) * (xt[i] - mean);
        float inv = 1.0f / sqrtf(var / C + 1e-5f);
        for (int i = 0; i < C; i++) yt[i] = (xt[i] - mean) * inv * w[i] + b[i];
    }
}

static void layer_norm(const float *x, int T, int C, const float *w, const float *b, float *y) {
    TV_PROF(TV_P_NORM, layer_norm_rows(x, 0, T, C, w, b, y));
}

// Quantize each input row only once, then replicate codes for adjacent windows.
static void quant_windows3(const float *x,int T,int C,float scale,int8_t *y) {
    const float inv=1.0f/scale;
    memset(y,0,C);
    memset(y+(size_t)(T*3-1)*C,0,C);
    for(int t=0;t<T;t++){
        int8_t *dst=y+(size_t)(3*t+1)*C;
        for(int i=0;i<C;i++)dst[i]=tv_quant(x[t*C+i],inv);
        if(t)memcpy(dst-2*C,dst,C);
        if(t+1<T)memcpy(dst+2*C,dst,C);
    }
}

// Rotary tables for positions t0 .. t0+rows-1.
static void rotary_rows(int t0, int rows, float *cos_t, float *sin_t) {
    const int half = TV_HEAD_DIM / 2;
    for (int i = 0; i < half; i++) {
        float inv = 1.0f / powf(10000.0f, (float)(2 * i) / (float)TV_HEAD_DIM);
        for (int t = 0; t < rows; t++) {
            float a = (float)(t0 + t) * inv;
            cos_t[t * half + i] = cosf(a);
            sin_t[t * half + i] = sinf(a);
        }
    }
}

// ---------------------------------------------------------------- tiled transformer stack
// Each block runs over row tiles of TV_TILE positions. Only the residual stream (the caller's
// buffer) and the int8 queries, keys (per head) and values (per head, transposed) span the whole
// utterance: about 0.6 KB per position here plus the residual, instead of ~10 KB untiled.
#define TV_TILE 64
#define TV_KCH 128                  // keys per chunk: 6 KB of keys and 6 KB of values stay in cache

typedef struct {                    // a debug tensor assembled from tiles (debug runs only)
    uint8_t *data;
} dbg_buf;

static void dbg_tile(ctx *c, dbg_buf *d, const char *name, int dtype, const void *tile, int row0, int rows, int cols, int T) {
    if (!c->opt->debug) return;
    int es = dtype == TV_I8 ? 1 : 4;
    if (!d->data) d->data = xmalloc((size_t)T * cols * es);
    memcpy(d->data + (size_t)row0 * cols * es, tile, (size_t)rows * cols * es);
    if (row0 + rows == T) {
        dbg(c, name, dtype, d->data, T, cols);
        tv_free(d->data);
        d->data = NULL;
    }
}

typedef struct {
    int T, nchunks;                 // nchunks = ceil(T / TV_KCH)
    int lookahead;                  // > 0: queries see keys up to their own position + lookahead
    int past;                       // > 0: and from their own position - past
    // Queries, keys and values are kept for the last `ring` key chunks (nchunks: the whole
    // utterance); position t is at t mod (ring * TV_KCH), so a chunk stays contiguous.
    int ring;
    int8_t *q8;                     // [ring * TV_KCH][192]
    int8_t *kh;                     // [heads][ring * TV_KCH][48]
    int8_t *vt;                     // [heads][ring][48][TV_KCH] values, transposed per key chunk
    int32_t *vacc[2];               // [TV_TILE][48] per core: weighted value sums of one head
    int32_t *cmax[2];               // [TV_TILE][nchunks] per core: max dot product per key chunk
    int8_t *w8[2];                  // [TV_TILE][TV_KCH] per core: attention weights of one key chunk
    float *cos_t, *sin_t;           // [T][24] rotary tables (whole utterance)
    float *h, *qkv, *ln2;           // tile buffers (h: debug runs only)
    int8_t *i8, *g8;                // tile int8 buffers (matmul input / expand output)
    dbg_buf d_ln1, d_attn, d_dw, d_pre, d_gelu;
} scratch;

// Key/value storage per block: allocated separately when every block keeps its own.
static size_t kv_rows(const scratch *s) { return (size_t)s->ring * TV_KCH; }
static void kv_alloc(const scratch *s, int8_t **kh, int8_t **vt) {
    size_t vsize = (size_t)TV_HEADS * kv_rows(s) * TV_HEAD_DIM;
    *kh = xmalloc(vsize);
    *vt = xmalloc(vsize + 64);                                          // tv_attn_pv48 reads past a chunk
    memset(*vt, 0, vsize);                                              // keys past T stay 0
}

static void scratch_alloc(scratch *s, int T, int debug, int ring) {
    memset(s, 0, sizeof *s);
    s->T = T;
    s->nchunks = (T + TV_KCH - 1) / TV_KCH;
    s->ring = ring > 0 && ring < s->nchunks ? ring : s->nchunks;
    s->q8 = xmalloc(kv_rows(s) * TV_C);
    kv_alloc(s, &s->kh, &s->vt);
    // The synchronized attention jobs finish before FF expansion. Their
    // per-core scratch lives in the FF tile, with no overlapping users.
    _Static_assert(TV_FF >= 2 * (TV_KCH + TV_HEAD_DIM * sizeof(int32_t)), "attention tile size");
    s->g8 = tv_alloc_fast((size_t)TV_TILE * TV_FF);
    for (int i = 0; i < 2; i++) {
        int8_t *tile = s->g8 + i * (TV_TILE * TV_FF / 2);
        s->vacc[i] = (int32_t *)tile;
        s->w8[i] = tile + TV_TILE * TV_HEAD_DIM * sizeof(int32_t);
        s->cmax[i] = xmalloc((size_t)TV_TILE * s->nchunks * sizeof(int32_t));
    }
    if (debug) s->h = xmalloc((size_t)TV_TILE * TV_FF * sizeof(float));     // unfused expand only
#if !CONFIG_IDF_TARGET_ESP32S3 && !defined(TV_FUSED_QKV)
    s->qkv = xmalloc((size_t)TV_TILE * 3 * TV_C * sizeof(float));
#endif
    s->ln2 = xmalloc((size_t)(TV_TILE + 6) * TV_C * sizeof(float));
    if (rope_base && T<=ROPE_CAP) {
        s->cos_t=rope_base;
        s->sin_t=rope_base+ROPE_CAP*TV_HEAD_DIM/2;
    } else {
        s->cos_t = xmalloc((size_t)T * TV_HEAD_DIM / 2 * sizeof(float));
        s->sin_t = xmalloc((size_t)T * TV_HEAD_DIM / 2 * sizeof(float));
        TV_PROF(TV_P_ROPE, rotary_rows(0, T, s->cos_t, s->sin_t));
    }
    s->i8 = tv_alloc_fast((size_t)TV_TILE * TV_C);                     // matmul inputs

}

static void scratch_free(scratch *s) {
    tv_free(s->q8); tv_free(s->kh); tv_free(s->vt);
    for (int i = 0; i < 2; i++) tv_free(s->cmax[i]);
    tv_free(s->h); tv_free(s->qkv); tv_free(s->ln2); if (s->cos_t!=rope_base) { tv_free(s->cos_t); tv_free(s->sin_t); }
    tv_free(s->i8); tv_free(s->g8);
}

static inline int8_t *q_row(const scratch *s, int t) { return s->q8 + (size_t)t % kv_rows(s) * TV_C; }
static inline int8_t *k_row(const scratch *s, int h, int t) {
    return s->kh + ((size_t)h * kv_rows(s) + (size_t)t % kv_rows(s)) * TV_HEAD_DIM;
}
static inline int8_t *v_chunk(const scratch *s, int h, int c) {
    return s->vt + ((size_t)h * s->ring + (size_t)c % s->ring) * TV_HEAD_DIM * TV_KCH;
}
static inline size_t vt_index(const scratch *s, int h, int t, int d) {
    return (size_t)(v_chunk(s, h, t / TV_KCH) - s->vt) + (size_t)d * TV_KCH + t % TV_KCH;
}

// Debug views of q/k/v in the golden layout [head][t][dim].
static void dbg_qkv(ctx *c, const char *prefix, const scratch *s) {
    if (!c->opt->debug) return;
    const int T = s->T;
    char name[96];
    int8_t *tmp = xmalloc((size_t)T * TV_C);
    for (int h = 0; h < TV_HEADS; h++)
        for (int t = 0; t < T; t++)
            memcpy(tmp + ((size_t)h * T + t) * TV_HEAD_DIM, q_row(s, t) + h * TV_HEAD_DIM, TV_HEAD_DIM);
    snprintf(name, sizeof name, "%s.q", prefix); dbg(c, name, TV_I8, tmp, TV_HEADS * T, TV_HEAD_DIM);
    for (int h = 0; h < TV_HEADS; h++)
        for (int t = 0; t < T; t++) memcpy(tmp + ((size_t)h * T + t) * TV_HEAD_DIM, k_row(s, h, t), TV_HEAD_DIM);
    snprintf(name, sizeof name, "%s.k", prefix); dbg(c, name, TV_I8, tmp, TV_HEADS * T, TV_HEAD_DIM);
    for (int h = 0; h < TV_HEADS; h++)
        for (int t = 0; t < T; t++)
            for (int d = 0; d < TV_HEAD_DIM; d++)
                tmp[((size_t)h * T + t) * TV_HEAD_DIM + d] = s->vt[vt_index(s, h, t, d)];
    snprintf(name, sizeof name, "%s.v", prefix); dbg(c, name, TV_I8, tmp, TV_HEADS * T, TV_HEAD_DIM);
    tv_free(tmp);
}

// Attention for queries [q0, q0+qn) and heads [h0, h1), writing y rows (q - t0). Two passes over
// key chunks, so no score matrix is stored: pass 1 finds each query's max dot product, pass 2
// recomputes the dots, turns them into int8 weights and accumulates weights . values per chunk.
// Integer sums, so the result equals the one-pass computation exactly.
typedef struct {
    const tv_block *b;
    scratch *s;
    int q0, qn, t0, h0, h1, set;
    uint64_t t_qk, t_soft, t_pv;    // time per phase on this job's core
} attn_job;

// Keys [k0 + *lo, k0 + hi) of the chunk [k0, k0 + kn) that query position q may see; returns hi.
static inline int visible(const scratch *s, int q, int k0, int kn, int *lo) {
    *lo = 0;
    if (s->lookahead <= 0) return kn;
    int hi = q + s->lookahead + 1 - k0;
    hi = hi < 0 ? 0 : hi > kn ? kn : hi;
    if (s->past > 0 && q - s->past > k0) *lo = q - s->past - k0 < hi ? q - s->past - k0 : hi;
    return hi;
}

#if CONFIG_IDF_TARGET_ESP32S3
// Matmul and attention never overlap. Reuse the private 10 KiB per worker to keep
// PIE vector operands away from external memory during each attention pass.
extern int8_t inner_w[2][640*16+64];
#endif
static void attn_run(void *arg) {
    attn_job *j = arg;
    const int query_count=j->qn;
    if(query_count < 0 || query_count > TV_TILE) abort();
    scratch *s = j->s;
    const tv_block *b = j->b;
    const int T = s->T;
    int32_t *acc = s->vacc[j->set], *cmax = s->cmax[j->set];
    const int nch = s->nchunks;
    int32_t mx[TV_TILE], sum[TV_TILE];
    uint8_t skip[TV_TILE + 4];
    int8_t *w8 = s->w8[j->set];
    const uint8_t *lut = b->softmax_lut;
    const uint32_t lim = (uint32_t)b->softmax_n;
    for (int h = j->h0; h < j->h1; h++) {
        uint64_t t0 = tv_time_us();
#if CONFIG_IDF_TARGET_ESP32S3
        int8_t *kk=inner_w[j->set], *qq=kk+TV_KCH*TV_HEAD_DIM;
        for (int r=0;r<query_count;r++) memcpy(qq+r*TV_HEAD_DIM,q_row(s,j->q0+r)+h*TV_HEAD_DIM,TV_HEAD_DIM);
#endif
        for (int r = 0; r < query_count; r++) mx[r] = INT32_MIN;
        for (int c = 0; c < s->nchunks; c++) {
            int k0 = c * TV_KCH, kn = T - k0 < TV_KCH ? T - k0 : TV_KCH;
#if CONFIG_IDF_TARGET_ESP32S3
            if (s->past && k0+kn<=j->q0-s->past) continue;
            if (s->lookahead && k0>=j->q0+query_count+s->lookahead) continue;
            memcpy(kk,k_row(s,h,k0),kn*TV_HEAD_DIM);
#endif
            for (int r = 0; r < query_count; r++) {
                int lo, hi = visible(s, j->q0 + r, k0, kn, &lo);
#if CONFIG_IDF_TARGET_ESP32S3
                const int8_t *qry=qq+r*TV_HEAD_DIM,*keys=kk+lo*TV_HEAD_DIM;
#else
                const int8_t *qry=q_row(s, j->q0 + r)+h*TV_HEAD_DIM,*keys=k_row(s,h,k0+lo);
#endif
                int32_t cm = hi > lo ? tv_attn_max48(qry, keys, hi - lo, INT32_MIN)
                                     : INT32_MIN;
                cmax[r * nch + c] = cm;
                if (cm > mx[r]) mx[r] = cm;
            }
        }
        uint64_t t1 = tv_time_us();
        memset(acc, 0, (size_t)query_count * TV_HEAD_DIM * sizeof(int32_t));
        memset(sum, 0, sizeof sum);
        for (int c = 0; c < s->nchunks; c++) {
            int k0 = c * TV_KCH, kn = T - k0 < TV_KCH ? T - k0 : TV_KCH;
#if CONFIG_IDF_TARGET_ESP32S3
            if (s->past && k0+kn<=j->q0-s->past) continue;
            if (s->lookahead && k0>=j->q0+query_count+s->lookahead) continue;
            memcpy(kk,k_row(s,h,k0),kn*TV_HEAD_DIM);
#endif
            const int8_t *vc = v_chunk(s, h, c);
            // All weights of the chunk first, then all weights . values: each step streams one
            // chunk (keys, then values) instead of alternating between the two.
            for (int r = 0; r < query_count; r++) {
                int lo, hi = visible(s, j->q0 + r, k0, kn, &lo);
#if CONFIG_IDF_TARGET_ESP32S3
                const int8_t *qry=qq+r*TV_HEAD_DIM,*keys=kk+lo*TV_HEAD_DIM;
#else
                const int8_t *qry=q_row(s, j->q0 + r)+h*TV_HEAD_DIM,*keys=k_row(s,h,k0+lo);
#endif
                skip[r] = hi <= lo || (uint32_t)(mx[r] - cmax[r * nch + c]) >= lim;   // every weight of the chunk is 0
                if (skip[r]) continue;
                int8_t *w = w8 + (size_t)r * TV_KCH;
                if (lo) memset(w, 0, lo);
                if (hi < TV_KCH) memset(w + hi, 0, TV_KCH - hi);
                // Row-max scaled int8 weights (largest = 127), normalized by their own sum.
                sum[r] += tv_attn_weights48(qry, keys, hi - lo, mx[r], lut, lim, w + lo);
            }
#if CONFIG_IDF_TARGET_ESP32S3
            memcpy(kk,vc,TV_KCH*TV_HEAD_DIM);
            vc=kk;
#endif
            for (int r = 0; r < query_count; r++)
                if (!skip[r]) tv_attn_pv48(w8 + (size_t)r * TV_KCH, vc, acc + (size_t)r * TV_HEAD_DIM);
        }
        const float inv_attn = 1.0f / b->s_attn;
        for (int r = 0; r < query_count; r++) {           // attention output, straight to the int8 codes of `out`
            const int32_t *ar = acc + (size_t)r * TV_HEAD_DIM;
            int8_t *yr = s->i8 + (size_t)(j->q0 - j->t0 + r) * TV_C + h * TV_HEAD_DIM;
            const float sv = b->s_v / (float)sum[r];
            for (int d = 0; d < TV_HEAD_DIM; d++) yr[d] = tv_quant((float)ar[d] * sv, inv_attn);
        }
        j->t_qk += t1 - t0; j->t_pv += tv_time_us() - t1;
    }
}

// Row-wise tile work. Every row is computed exactly as before; the rows are just split over the
// two cores.
enum { TILE_LN1, TILE_QKV, TILE_LN2, TILE_DW };
typedef struct {
    int op, r0, r1;                 // rows [r0, r1) of the tile
    const tv_block *b;
    scratch *s;
    const float *x;                 // residual rows of the tile
    int t0, T;
} tile_job;

static void tile_rows(void *arg) {
    const tile_job *j = arg;
    const tv_block *b = j->b;
    scratch *s = j->s;
    const int half = TV_HEAD_DIM / 2, t0 = j->t0, T = j->T;
    switch (j->op) {
    case TILE_LN1:
        layer_norm_q8_rows(j->x, j->r0, j->r1, TV_C, b->norm1_w, b->norm1_b, b->s_ln1, s->i8);
        break;
    case TILE_QKV: {                // rotary on q and k, then int8 q, k (per head) and v (transposed)
        int8_t kq[TV_C], vq[TV_C];
        const float iq = 1.0f / b->s_q, ik = 1.0f / b->s_k, iv = 1.0f / b->s_v;
        const float *cos_t = s->cos_t + (size_t)t0 * half, *sin_t = s->sin_t + (size_t)t0 * half;
        for (int r = j->r0; r < j->r1; r++) {
            const float *row = s->qkv + (size_t)r * 3 * TV_C, *cs = cos_t + r * half, *sn = sin_t + r * half;
            int t = t0 + r;
            int8_t *q = q_row(s, t);
            for (int part = 0; part < 2; part++) {
                const float *z = row + part * TV_C;
                int8_t *o = part ? kq : q;
                const float inv = part ? ik : iq;
                for (int h = 0; h < TV_HEADS; h++, z += TV_HEAD_DIM, o += TV_HEAD_DIM)
                    for (int i = 0; i < half; i++) {
                        float a = z[2 * i], bb = z[2 * i + 1];
                        o[2 * i] = tv_quant(a * cs[i] - bb * sn[i], inv);
                        o[2 * i + 1] = tv_quant(a * sn[i] + bb * cs[i], inv);
                    }
            }
            for (int i = 0; i < TV_C; i++) vq[i] = tv_quant(row[2 * TV_C + i], iv);
            for (int h = 0; h < TV_HEADS; h++) {
                memcpy(k_row(s, h, t), kq + h * TV_HEAD_DIM, TV_HEAD_DIM);
                for (int d = 0; d < TV_HEAD_DIM; d++) s->vt[vt_index(s, h, t, d)] = vq[h * TV_HEAD_DIM + d];
            }
        }
        break;
    }
    case TILE_LN2:                  // ln2 row r + 3 is position t0 + r
        layer_norm_rows(j->x, j->r0, j->r1, TV_C, b->norm2_w, b->norm2_b, s->ln2 + 3 * TV_C);
        break;
    case TILE_DW: {
        const float dw_inv = 1.0f / b->s_dw;
        for (int r = j->r0; r < j->r1; r++) {
            if (t0 + r >= TV_KERNEL / 2 && t0 + r + TV_KERNEL / 2 < T) {
                // All taps inside: no bounds checks, and 4 channels at a time so their sums
                // overlap (each still adds its taps in order).
                const float *x0 = s->ln2 + (size_t)r * TV_C;       // ln2 row r + k is tap k
                int8_t *o = s->i8 + (size_t)r * TV_C;
                for (int ch = 0; ch < TV_C; ch += 4) {
                    const float *w = b->dw_w + ch * TV_KERNEL, *x = x0 + ch;
                    float v0 = b->dw_b[ch], v1 = b->dw_b[ch + 1], v2 = b->dw_b[ch + 2], v3 = b->dw_b[ch + 3];
                    for (int k = 0; k < TV_KERNEL; k++, x += TV_C) {
                        v0 += w[k] * x[0];
                        v1 += w[TV_KERNEL + k] * x[1];
                        v2 += w[2 * TV_KERNEL + k] * x[2];
                        v3 += w[3 * TV_KERNEL + k] * x[3];
                    }
                    o[ch] = tv_quant(v0, dw_inv); o[ch + 1] = tv_quant(v1, dw_inv);
                    o[ch + 2] = tv_quant(v2, dw_inv); o[ch + 3] = tv_quant(v3, dw_inv);
                }
                continue;
            }
            for (int ch = 0; ch < TV_C; ch++) {
                float v = b->dw_b[ch];
                for (int k = 0; k < TV_KERNEL; k++) {
                    int src = t0 + r + k - TV_KERNEL / 2;
                    if (src >= 0 && src < T) v += b->dw_w[ch * TV_KERNEL + k] * s->ln2[(size_t)(src - t0 + 3) * TV_C + ch];
                }
                s->i8[(size_t)r * TV_C + ch] = tv_quant(v, dw_inv);
            }
        }
        break;
    }
    }
}

static void tile_parallel(int prof, int op, int rows, const tv_block *b, scratch *s, const float *x, int t0, int T) {
    uint64_t start = tv_time_us();
    tile_job ja = {op, 0, rows / 2, b, s, x, t0, T}, jb = {op, rows / 2, rows, b, s, x, t0, T};
    tv_parallel2(tile_rows, &ja, &jb);
    tv_prof[prof] += tv_time_us() - start;
}

// How far one block got: rows [0, p1) have Q/K/V, [0, p2) attention, [0, p3) the depthwise conv and
// FF (the block's output). carry is LayerNorm2 of rows p3-3 .. p3-1 from before their FF update.
typedef struct {
    int p1, p2, p3;
    float carry[3 * TV_C];
} block_pos;

// Advances block b over the residual x so that rows [0, target) are final, given that its input
// rows [0, avail) are final. Rows are independent of how they are grouped into tiles, so any
// sequence of calls gives the same result as one call with target = avail = T.
static void block_advance(ctx *c, const tv_block *b, const char *prefix, float *x, int T, scratch *s,
                          block_pos *pos, int avail, int target) {
    char name[96];
    const int L = s->lookahead;
    // ---- pass 1: queries, keys and values of the input rows that are final (with a look-ahead, only
    // as far as the queries below need: in a ring, keys written early would replace ones still seen)
    int n1 = L > 0 && target + 3 + L < avail ? target + 3 + L : avail, had = pos->p1;
    while (pos->p1 < n1) {
        int t0 = pos->p1, rows = n1 - t0 < TV_TILE ? n1 - t0 : TV_TILE;
        tile_parallel(TV_P_NORM, TILE_LN1, rows, b, s, x + (size_t)t0 * TV_C, t0, T);
        snprintf(name, sizeof name, "%s.ln1", prefix); dbg_tile(c, &s->d_ln1, name, TV_I8, s->i8, t0, rows, TV_C, T);
#if CONFIG_IDF_TARGET_ESP32S3 || defined(TV_FUSED_QKV)
        tv_emit_qkv qkv={{TV_EPI_QKV,0,NULL}, t0,(int)kv_rows(s),s->cos_t,s->sin_t,
                         s->q8,s->kh,s->vt,1.0f/b->s_q,1.0f/b->s_k,1.0f/b->s_v};
        TV_PROF(TV_P_MATMUL,c->saturations+=tv_linear_run(&b->qkv,s->i8,rows,NULL,&qkv.base));
#else
        linear_f(c, &b->qkv, s->i8, rows, s->qkv);
        tile_parallel(TV_P_ROPE, TILE_QKV, rows, b, s, NULL, t0, T);
#endif
        pos->p1 += rows;
    }
    if (had < T && pos->p1 == T) dbg_qkv(c, prefix, s);
    // ---- pass 2: attention for queries whose keys are all there (heads split over the cores)
    int n2 = pos->p1 == T ? T : L > 0 && pos->p1 > L ? pos->p1 - L : 0;
    if (n2 > target + 3) n2 = target + 3 < T ? target + 3 : T;        // the conv needs 3 rows more
    while (pos->p2 < n2) {
        int t0 = pos->p2, rows = n2 - t0 < TV_TILE ? n2 - t0 : TV_TILE;
        int oldest = s->past > 0 && t0 > s->past ? t0 - s->past : 0;        // the oldest key these queries see
        if ((pos->p1 - 1) / TV_KCH - oldest / TV_KCH >= s->ring) { fprintf(stderr, "tv: key ring too small\n"); abort(); }
        attn_job ja = {b, s, t0, rows, t0, 0, TV_HEADS / 2, 0, 0, 0, 0}, jb = {b, s, t0, rows, t0, TV_HEADS / 2, TV_HEADS, 1, 0, 0, 0};
        tv_parallel2(attn_run, &ja, &jb);
        tv_prof[TV_P_ATTN_DOT] += ja.t_qk + jb.t_qk;     // pass 1
        tv_prof[TV_P_ATTN_PV] += ja.t_pv + jb.t_pv;      // pass 2: dots again, weights, weights . values, codes
        snprintf(name, sizeof name, "%s.attn", prefix); dbg_tile(c, &s->d_attn, name, TV_I8, s->i8, t0, rows, TV_C, T);
        linear_add(c, &b->out, s->i8, rows, x + (size_t)t0 * TV_C);
        pos->p2 += rows;
    }
    // ---- pass 3: depthwise conv over LayerNorm2 (3 rows of context), expand, GELU, project
    int n3 = pos->p2 == T ? T : pos->p2 > 3 ? pos->p2 - 3 : 0;
    if (n3 > target) n3 = target;
    while (pos->p3 < n3) {
        int t0 = pos->p3, rows = n3 - t0 < TV_TILE ? n3 - t0 : TV_TILE;
        int last = t0 + rows + 3 < T ? t0 + rows + 3 : T;            // LayerNorm rows [t0, last) are fresh
        // ln2 row r stands for position t0 - 3 + r
        if (t0 > 0) memcpy(s->ln2, pos->carry, sizeof pos->carry);
        tile_parallel(TV_P_NORM, TILE_LN2, last - t0, b, s, x + (size_t)t0 * TV_C, t0, T);
        if (t0 + rows < T) memcpy(pos->carry, s->ln2 + (size_t)rows * TV_C, sizeof pos->carry);  // positions t0+rows-3 ..
        tile_parallel(TV_P_DW, TILE_DW, rows, b, s, NULL, t0, T);
        snprintf(name, sizeof name, "%s.dw", prefix); dbg_tile(c, &s->d_dw, name, TV_I8, s->i8, t0, rows, TV_C, T);
        int8_t *g = s->g8;
        if (c->opt->debug) {        // unfused, so the pre-activation codes can be checked too
            linear_f(c, &b->expand, s->i8, rows, s->h);
            quantize(s->h, rows * TV_FF, b->s_pre, g);
            snprintf(name, sizeof name, "%s.pre", prefix); dbg_tile(c, &s->d_pre, name, TV_I8, g, t0, rows, TV_FF, T);
            TV_PROF(TV_P_GELU, for (int i = 0; i < rows * TV_FF; i++) g[i] = b->gelu_lut[g[i] + 128]);
        } else {
            linear_q8(c, &b->expand, s->i8, rows, g, b->s_pre, b->gelu_lut);
        }
        snprintf(name, sizeof name, "%s.gelu", prefix); dbg_tile(c, &s->d_gelu, name, TV_I8, g, t0, rows, TV_FF, T);
        linear_add(c, &b->project, g, rows, x + (size_t)t0 * TV_C);
        pos->p3 += rows;
    }
}

// x [T][C] is the residual input (overwritten); out receives the final LayerNorm (may alias x).
// lookahead/past: the attention mask (0: full), see tv_options.acoustic_lookahead.
static void stack_forward(ctx *c, const tv_stack *st, const char *name, float *x, int T, float *out, int lookahead, int past) {
    scratch s;
    scratch_alloc(&s, T, c->opt->debug != NULL, 0);
    s.lookahead = lookahead;
    s.past = past;
    char buf[96];
    for (int i = 0; i < st->count; i++) {
        snprintf(buf, sizeof buf, "%s.blocks.%d", name, i);
        block_pos pos = {0};
        block_advance(c, &st->blocks[i], buf, x, T, &s, &pos, T, T);
        snprintf(buf, sizeof buf, "%s.%d.out", name, i);
        dbg(c, buf, TV_F32, x, T, TV_C);
    }
    scratch_free(&s);
    layer_norm(x, T, TV_C, st->norm_w, st->norm_b, out);
    snprintf(buf, sizeof buf, "%s.final", name);
    dbg(c, buf, TV_F32, out, T, TV_C);
}

static float gelu_f(float x) { return gelu(x); }

static int token_kind(const tv_model *m, int id) {
    return m->phone_kind ? m->phone_kind[id] : id >= FIRST_VOWEL ? 2 : id == VOCAB_UNK || id >= FIRST_PHONE;
}

// Fused S3 SiLU projection. Borrow the acoustic tile only after all
// attention and feed-forward jobs have joined on both cores.
static void add_residual(ctx *c, const tv_residual *r, const float *in, float *out, int rows) {
    const int tile = rows < TV_TILE ? rows : TV_TILE;
    int8_t *input = c->x_tmp ? c->x_tmp : tv_alloc_fast((size_t)tile * TV_C);
    int8_t *expanded = c->expanded ? c->expanded : tv_alloc_fast((size_t)tile * r->expand.N);
    tv_epilogue e = {TV_EPI_SILU, 1.f / r->project.in_scale, r->silu_lut};
    for (int i = 0; i < rows; i += tile) {
        const int n = rows - i < tile ? rows - i : tile;
        quantize(in + i * TV_C, n * TV_C, r->expand.in_scale, input);
        TV_PROF(TV_P_MATMUL, c->saturations += tv_linear_run(&r->expand, input, n, expanded, &e));
        linear_add(c, &r->project, expanded, n, out + i * r->project.N);
    }
    if (!c->expanded) tv_free(expanded);
    if (!c->x_tmp) tv_free(input);
}

typedef struct { float *x,*y; const float *w,*b; int lo,hi; } dur_job;
static void duration_rows(void *opaque) {
    const dur_job *j=opaque;
    for(int i=j->lo*TV_PRED;i<j->hi*TV_PRED;++i)j->x[i]=gelu_f(j->x[i]);
    layer_norm_rows(j->x,j->lo,j->hi,TV_PRED,j->w,j->b,j->y);
}
static void dur_norm(float *x,int n,const float *w,const float *b,float *y){
    dur_job a={x,y,w,b,0,n/2}, z={x,y,w,b,n/2,n};
    tv_parallel2(duration_rows,&a,&z);
}
static void predict_durations(ctx *c, const tv_model *m, const float *hidden, const int32_t *ids, int N, float speed,
                              int32_t *dur) {
    const tv_duration *head = &m->duration[0];
    // Keep duration convolutions on the original staged-input path.
    // A one-frame difference here propagates through every following block.
    float *h1 = xmalloc((size_t)N * TV_PRED * sizeof(float)), *h2 = xmalloc((size_t)N * TV_PRED * sizeof(float));
    int8_t *q = xmalloc((size_t)N * 3 * TV_C);
    float *out = xmalloc((size_t)N * 2 * sizeof(float));
    quant_windows3(hidden, N, TV_C, head->conv1.in_scale, q);
    dbg(c, "dur.in", TV_I8, q, N, 3 * TV_C);
    linear_f(c, &head->conv1, q, N, h1);
    dur_norm(h1, N, head->norm1_w, head->norm1_b, h2);
    quant_windows3(h2, N, TV_PRED, head->conv2.in_scale, q);
    dbg(c, "dur.h1", TV_I8, q, N, 3 * TV_PRED);
    linear_f(c, &head->conv2, q, N, h1);
    dur_norm(h1, N, head->norm2_w, head->norm2_b, h2);
    const float limit = log1pf(400.0f);
    int trailing = N, remaining_pause = c->opt->trailing_max_frames;
    if (remaining_pause)
        while (trailing && !token_kind(m, ids[trailing - 1])) trailing--;
    for (int t = 0; t < N; t++) {
        for (int o = 0; o < 2; o++) {
            float v = head->out_b[o];
            for (int i = 0; i < TV_PRED; i++) v += head->out_w[o * TV_PRED + i] * h2[(size_t)t * TV_PRED + i];
            out[t * 2 + o] = v;
        }
        float lf = out[t * 2] < 0 ? 0 : out[t * 2] > limit ? limit : out[t * 2];
        const int token = ids[t];
        int32_t frames = m->phone_kind ? lroundf(expm1f(lf) / speed) : (int32_t)rintf(expm1f(lf) / speed);
        if (frames < 1) frames = 1;
        const int comma = m->phone_kind && token == m->comma_token && c->opt->comma_max_frames;
        if ((m->languages && (token == m->zh_token || token == m->en_token)) ||
            (!token_kind(m, token) && out[t * 2 + 1] <= 0 && !(comma && t < trailing))) {
            dur[t] = 0;
            continue;
        }
        if (m->phone_kind && token == m->space_token && c->opt->word_boundary_max_frames &&
            frames > c->opt->word_boundary_max_frames)
            frames = c->opt->word_boundary_max_frames;
        if (comma) {
            if (frames > c->opt->comma_max_frames) frames = c->opt->comma_max_frames;
            if (t < trailing && frames < c->opt->comma_min_frames) frames = c->opt->comma_min_frames;
        }
        if (t >= trailing) {
            if (frames > remaining_pause) frames = remaining_pause;
            remaining_pause -= frames;
        }
        dur[t] = frames;
    }
    dbg(c, "dur.out", TV_F32, out, N, 2);
    tv_free(h1); tv_free(h2); tv_free(q); tv_free(out);
}

static void collect_audio(void *user, const float *x, int n) {
    float **cursor = user;
    memcpy(*cursor, x, n * sizeof(float));
    *cursor += n;
}

// Vocoder inputs of `rows` frames from the final acoustic LayerNorm and the prosody: the head input
// codes q, the harmonic and noise parameters and f0 in Hz.
static void vocoder_inputs(ctx *c, const tv_model *m, const float *ac, const float *pros, int rows, int8_t *q,
                           float *harm, float *nz, float *f0) {
    quantize(ac, rows * TV_C, m->s_voc, q);
    linear_f(c, &m->harmonic, q, rows, harm);
    linear_f(c, &m->noise, q, rows, nz);
    add_residual(c, &m->harmonic_delta, ac, harm, rows);
    add_residual(c, &m->noise_delta, ac, nz, rows);
    for (int f = 0; f < rows; f++) {
        float hz = 200.0f * expf(pros[f * 3]);
        f0[f] = hz < 50.0f ? 50.0f : hz > 600.0f ? 600.0f : hz;
    }
}

long tv_vocode(const tv_model *m, const float *ac, const float *pros, int T, const tv_options *opt, float *audio) {
    ctx c = {.opt = opt};
    int8_t *q = xmalloc((size_t)T * TV_C);
    float *harm = xmalloc((size_t)T * 98 * sizeof(float)), *nz = xmalloc((size_t)T * 36 * sizeof(float));
    float *f0 = xmalloc((size_t)T * sizeof(float));
    vocoder_inputs(&c, m, ac, pros, T, q, harm, nz, f0);
    dbg(&c, "voc.in", TV_I8, q, T, TV_C);
    int S = T * TV_HOP;
    if (opt->on_audio) {
        tv_vocoder_stream(harm, nz, f0, opt->noise, opt->seed, T, 0, opt->on_audio, opt->audio_user, NULL, NULL, opt->stream_block_samples);
    } else {
        float *cursor = audio;
        tv_vocoder_stream(harm, nz, f0, opt->noise, opt->seed, T, 0, collect_audio, &cursor, NULL, NULL, opt->stream_block_samples);
        dbg(&c, "audio", TV_F32, audio, 1, S);
    }
    tv_free(q); tv_free(harm); tv_free(nz); tv_free(f0);
    return c.saturations;
}

// ---------------------------------------------------------------- streaming acoustic stack
// The acoustic stack runs a little ahead of the vocoder: before each vocoder block, every block
// advances just far enough. With a look-ahead L, output row t of a block needs its input rows up
// to t + L + 3 (the conv's 3 rows), and with a past window it attends to the last `past` rows
// only, so keys, values, queries and the vocoder inputs live in rings that do not grow with the
// utterance. Look-ahead 0 means full attention: every block runs over the whole utterance first,
// exactly as without streaming. The rows are computed exactly as in one pass over the utterance.
// At most 63 frames ahead plus the protected 48-frame history.
#define VOC_RING 128                // frames of vocoder input kept (it reads within ~110 of its position)
typedef struct {
    ctx *c;
    const tv_model *m;
    int T, D;                       // D: input rows a block needs beyond its output rows
    float *x;                       // residual [T][C] (overwritten)
    const float *pros;
    scratch s;                      // shared tile buffers and queries; kh/vt point at the current block's
    int8_t **kh, **vt;              // per block
    block_pos *pos;                 // per block
    int vring;                      // rows of harm, nz and f0 (a ring of VOC_RING, or T)
    float *harm, *nz, *f0;          // vocoder inputs [vring][98], [vring][36], [vring]
    float *ac_t, *harm_t, *nz_t, *f0_t;     // one step (at most TV_TILE rows) before it goes into the rings
    int8_t *q_t;
    int done;                       // rows of the vocoder inputs that are final
    int prefetch;
} acoustic_stream;

// Makes stack output rows [done, e) final (at most TV_TILE of them) and turns them into vocoder inputs.
static void acoustic_step(acoustic_stream *a, int e) {
    const tv_stack *st = &a->m->acoustic;
    const int T = a->T, n = st->count;
    char name[96];
    if (a->s.ring < a->s.nchunks) {     // block 0 writes queries up to here; no block may still need the old ones
        long newest = e + (long)(n - 1) * a->D + a->s.lookahead + TV_KERNEL / 2;
        int oldest = a->pos[n - 1].p2;
        for (int l = 0; l < n; l++) if (a->pos[l].p2 < oldest) oldest = a->pos[l].p2;
        if ((newest < T ? newest : T) - oldest > (long)kv_rows(&a->s)) { fprintf(stderr, "tv: query ring too small\n"); abort(); }
    }
    for (int l = 0; l < n; l++) {
        long target = e + (long)(n - 1 - l) * a->D;
        a->s.kh = a->kh[l]; a->s.vt = a->vt[l];
        snprintf(name, sizeof name, "acoustic_stack.blocks.%d", l);
        block_advance(a->c, &st->blocks[l], name, a->x, T, &a->s, &a->pos[l], l ? a->pos[l - 1].p3 : T,
                      target < T ? (int)target : T);
    }
    if (a->pos[n - 1].p3 < e) { fprintf(stderr, "tv: acoustic stream stalled at %d of %d\n", a->pos[n - 1].p3, e); abort(); }
    // final LayerNorm and vocoder inputs of the new rows, copied into the rings
    const int r0 = a->done, rows = e - r0;
    TV_PROF(TV_P_NORM, layer_norm_rows(a->x + (size_t)r0 * TV_C, 0, rows, TV_C, st->norm_w, st->norm_b, a->ac_t));
    vocoder_inputs(a->c, a->m, a->ac_t, a->pros + (size_t)r0 * 3, rows, a->q_t, a->harm_t, a->nz_t, a->f0_t);
    for (int r = 0; r < rows; r++) {
        int slot = (r0 + r) % a->vring;
        memcpy(a->harm + (size_t)slot * 98, a->harm_t + (size_t)r * 98, 98 * sizeof(float));
        memcpy(a->nz + (size_t)slot * 36, a->nz_t + (size_t)r * 36, 36 * sizeof(float));
        a->f0[slot] = a->f0_t[r];
    }
    a->done = e;
}

static void acoustic_advance(void *user, int frames) {
    acoustic_stream *a = user;
    if (frames <= a->done) return;
    // Prefetch a full tile normally, or a smaller tile when feeding a live speaker.
    int E = a->done && frames < a->done + a->prefetch ? a->done + a->prefetch : frames;
#if CONFIG_IDF_TARGET_ESP32S3 || defined(TV_FUSED_QKV)
    // First two refills avoid holding up the next clause while a full tile is evaluated.
    if (a->done && a->done < 32) {
        const int step = a->done <= 16 ? 16 : 32;
        if (E > a->done + step && a->done+step >= frames) E=a->done+step;
    }
#endif
    if (E > a->T) E = a->T;
    // the vocoder still reads frames from about frames - 48 on: they must not be overwritten
    if (a->vring < a->T && E - (frames - 48) > a->vring) { fprintf(stderr, "tv: vocoder ring too small\n"); abort(); }
    while (a->done < E) acoustic_step(a, E - a->done > TV_TILE ? a->done + TV_TILE : E);
}

static void acoustic_stream_run(ctx *c, const tv_model *m, float *x, const float *pros, int T, int L, int P,
                                const tv_options *opt, float *audio) {
    acoustic_stream a = {.c = c, .m = m, .T = T, .D = L ? L + TV_KERNEL / 2 : T, .x = x, .pros = pros};
    a.prefetch = opt->stream_prefetch_frames > 0 && opt->stream_prefetch_frames <= TV_TILE ?
                 opt->stream_prefetch_frames : TV_TILE;
    const int n = m->acoustic.count;
    // Rows the rings must hold: a block's keys from its oldest query - P to its newest + L + 3 plus
    // one step, and the queries of all blocks at once (block 0 runs (n-1) * D rows ahead of the last).
    long keys = (long)P + L + TV_KERNEL / 2 + TV_TILE, queries = (long)(n - 1) * a.D + L + TV_KERNEL / 2 + 2 * TV_TILE;
    long rows = keys > queries ? keys : queries;
    int ring = P > 0 && rows < T ? (int)((rows + TV_KCH - 1) / TV_KCH) + 1 : 0;
    scratch_alloc(&a.s, T, 0, ring);
    a.s.lookahead = L;
    a.s.past = P;
    a.kh = xmalloc(n * sizeof *a.kh);
    a.vt = xmalloc(n * sizeof *a.vt);
    a.pos = xmalloc(n * sizeof *a.pos);
    memset(a.pos, 0, n * sizeof *a.pos);
    for (int l = 0; l < n; l++) {         // without a look-ahead the blocks run one after the other: one set
        if (l && L) kv_alloc(&a.s, &a.kh[l], &a.vt[l]);
        else { a.kh[l] = a.s.kh; a.vt[l] = a.s.vt; }
    }
    a.vring = L && T > VOC_RING ? VOC_RING : T;
    a.harm = xmalloc((size_t)a.vring * 98 * sizeof(float));
    a.nz = xmalloc((size_t)a.vring * 36 * sizeof(float));
    a.f0 = xmalloc((size_t)a.vring * sizeof(float));
    a.ac_t = xmalloc((size_t)TV_TILE * TV_C * sizeof(float));
    a.harm_t = xmalloc((size_t)TV_TILE * 98 * sizeof(float));
    a.nz_t = xmalloc((size_t)TV_TILE * 36 * sizeof(float));
    a.f0_t = xmalloc((size_t)TV_TILE * sizeof(float));
    a.q_t = a.s.i8;
    c->x_tmp = a.s.i8;
    c->expanded = a.s.g8;
    float *cursor = audio;
    tv_vocoder_stream(a.harm, a.nz, a.f0, opt->noise, opt->seed, T, a.vring, opt->on_audio ? opt->on_audio : collect_audio,
                      opt->on_audio ? opt->audio_user : (void *)&cursor, acoustic_advance, &a, opt->stream_block_samples);
    for (int l = 1; l < n && L; l++) { tv_free(a.kh[l]); tv_free(a.vt[l]); }
    a.s.kh = a.kh[0]; a.s.vt = a.vt[0];
    scratch_free(&a.s);
    tv_free(a.kh); tv_free(a.vt); tv_free(a.pos);
    tv_free(a.harm); tv_free(a.nz); tv_free(a.f0);
    tv_free(a.ac_t); tv_free(a.harm_t); tv_free(a.nz_t); tv_free(a.f0_t); c->x_tmp = c->expanded = NULL;
}

static void apply_tone(const tv_model *m, const int32_t *stress, const int32_t *dur, int n, float *pros) {
    int start = 0;
    for (int t = 0; t < n; start += dur[t], t++) {
        if (stress[t] < 3 || stress[t] > 7 || !dur[t]) continue;
        float mean = 0;
        for (int i = 0; i < dur[t]; i++) mean += pros[3 * (start + i)];
        mean /= dur[t];
        const float *curve = m->tone_curves + 5 * (stress[t] - 3);
        for (int i = 0; i < dur[t]; i++) {
            const float tick = 4.f * (i + 0.5f) / dur[t];
            const int lo = (int)tick < 3 ? (int)tick : 3;
            const float edge = fminf(1.f, fminf(i + 0.5f, dur[t] - i - 0.5f));
            float *pitch = pros + 3 * (start + i);
            *pitch += (1.f - m->tone_retain) * (mean - *pitch) * edge +
                (curve[lo] + (curve[lo + 1] - curve[lo]) * (tick - lo)) * (0.69314718056f / 12.f) * edge;
        }
    }
}

int tv_synthesize(const tv_model *m, const int32_t *ids, const int32_t *stress, int N, int voice,
                  const tv_options *opt, tv_result *res) {
    ctx c = {.opt = opt};
    memset(res, 0, sizeof *res);
    if (N < 1 || N > 512 || voice < 0 || voice >= m->voice_count || (opt->debug && opt->on_audio)) return -1;
    for (int t = 0; t < N; t++)
        if (ids[t] < 0 || ids[t] >= m->vocab_count || stress[t] < 0 || stress[t] >= m->stress_count)
            return -1;
    // ---- text encoder
    float *x = xmalloc((size_t)N * TV_C * sizeof(float)), *hidden = xmalloc((size_t)N * TV_C * sizeof(float));
    int language = 0;
    for (int t = 0; t < N; t++) {
        if (m->languages && ids[t] == m->zh_token) language = 1;
        else if (m->languages && ids[t] == m->en_token) language = 2;
        for (int i = 0; i < TV_C; i++) {
            const float base = m->tokens[ids[t] * TV_C + i] + m->stress[stress[t] * TV_C + i] +
                m->voices[voice * TV_C + i];
            x[t * TV_C + i] = m->languages ? base + m->languages[language * TV_C + i] : base;
        }
    }
    stack_forward(&c, &m->encoder, "encoder", x, N, hidden, 0, 0);
    add_residual(&c, &m->text_delta, hidden, hidden, N);
    // ---- durations
    int32_t *dur = xmalloc((size_t)N * sizeof(int32_t));
    // Keep the trained voice's pitch calibration independent of speaking rate.
    float rate = opt->speed > 0.f ? opt->speed : 1.f;
    if (opt->tempo_percent && opt->tempo_percent != 100)
        rate *= (float)opt->tempo_percent / 100.f;
    predict_durations(&c, m, hidden, ids, N, rate, dur);
    // Only shorten the non-speech start marker. Keep all phone durations,
    // clause pauses and caller-supplied alignments intact.
    if (N > 0 && opt->initial_bos_max_frames > 0 && ids[0] == VOCAB_BOS &&
        !token_kind(m, ids[0]) && dur[0] > opt->initial_bos_max_frames)
        dur[0] = opt->initial_bos_max_frames;
    if (opt->force_durations) memcpy(dur, opt->force_durations, N * sizeof(int32_t));
    dbg(&c, "durations", TV_I32, dur, 1, N);
    int T = 0;
    for (int t = 0; t < N; t++) {
        if (dur[t] < 0 || dur[t] > 3000 - T) {
            tv_free(x); tv_free(hidden); tv_free(dur);
            return TV_TOO_LONG;
        }
        T += dur[t];
    }
    if (T < 1) { tv_free(x); tv_free(hidden); tv_free(dur); return -2; }
    if (opt->max_frames > 0 && T > opt->max_frames) {
        res->n_frames = T;
        tv_free(x); tv_free(hidden); tv_free(dur);
        return TV_TOO_LONG;
    }
    if (opt->clause_frames) *opt->clause_frames = T;
    if (opt->duration_only) {
        res->n_frames = T;
        tv_free(x); tv_free(hidden); tv_free(dur);
        return 0;
    }
    tv_free(x);
    // ---- repeat token states by duration, add position-in-token and voice
    float *frames = xmalloc((size_t)T * TV_C * sizeof(float));
    uint8_t *vowel = xmalloc(T);
    for (int t = 0, f = 0; t < N; t++) {
        int owned = dur[t] < 1 ? 1 : dur[t];
        float feat[3] = {0, 0, log1pf((float)owned) / 4.0f};
        for (int o = 0; o < dur[t]; o++, f++) {
            feat[0] = ((float)o + 0.5f) / (float)owned;
            feat[1] = 1.0f - feat[0];
            vowel[f] = token_kind(m, ids[t]) == 2;
            for (int i = 0; i < TV_C; i++) {
                const float *w = m->frame_pos_w + i * 3;
                frames[(size_t)f * TV_C + i] = hidden[t * TV_C + i] +
                    (w[0] * feat[0] + w[1] * feat[1] + w[2] * feat[2] + m->frame_pos_b[i]) + m->frame_voices[voice * TV_C + i];
            }
        }
    }
    tv_free(hidden);
    // ---- prosody (its output replaces the frames; each row is read whole before it is overwritten)
    stack_forward(&c, &m->prosody, "prosody_stack", frames, T, frames, 0, 0);
    add_residual(&c, &m->prosody_delta, frames, frames, T);
    float *pros = xmalloc((size_t)T * 3 * sizeof(float));
    float *ac_in = frames;
    for (int f = 0; f < T; f++) {
        const float *row = frames + (size_t)f * TV_C;
        for (int o = 0; o < 3; o++) {
            float v = m->prosody_head_b[o];
            for (int i = 0; i < TV_C; i++) v += m->prosody_head_w[o * TV_C + i] * row[i];
            pros[f * 3 + o] = v;
        }
        if (vowel[f] && pros[f * 3 + 1] < 2.0f) pros[f * 3 + 1] = 2.0f;
    }
    if (opt->speed > .9f) {
        float voiced=0.f; int count=0;
        for (int f=0; f<T; ++f) if(pros[3*f+1]>0.f){voiced+=pros[3*f];count++;}
        if(count){voiced/=count; for (int f=0; f<T; ++f)pros[3*f]=voiced+.95f*(pros[3*f]-voiced);}
    }
    if (m->tone_curves) apply_tone(m, stress, dur, N, pros);
    // The model predicts log(F0 / 200 Hz). Scale deviations around the
    // voiced mean *after* tone correction, then transpose the whole curve.
    // Keep the neutral path bit-identical, including unvoiced decisions.
    const int range = opt->intonation_percent ? opt->intonation_percent : 100;
    if (opt->pitch_semitones || range != 100) {
        int nvoiced = 0;
        float mean = 0.f;
        for (int f = 0; f < T; ++f) if (pros[3*f+1] > 0.f) {
            mean += pros[3*f];
            ++nvoiced;
        }
        if (nvoiced) {
            mean /= nvoiced;
            const float shift = opt->pitch_semitones * (0.69314718056f / 12.f);
            const float scale = (float)range / 100.f;
            for (int f = 0; f < T; ++f) {
                float p = pros[3*f];
                if (range != 100) p = mean + (p - mean) * scale;
                // Same physical limits as vocoder_inputs, expressed in log Hz.
                pros[3*f] = fmaxf(-1.38629436f, fminf(1.09861229f, p + shift));
            }
        }
    }
    if (opt->pitch_stats) {
        tv_pitch_stats *stats = opt->pitch_stats;
        for (int f = 0; f < T; ++f) if (pros[3*f+1] > 0.f) {
            const float p = fmaxf(-1.38629436f, fminf(1.09861229f, pros[3*f]));
            stats->sum += p;
            stats->sum2 += p * p;
            ++stats->count;
        }
    }
    for (int f = 0; f < T; f++) {
        const float *row = frames + (size_t)f * TV_C;
        float p0 = pros[f * 3], p2 = pros[f * 3 + 2];
        float cond[3] = {p0 < -2.0f ? -2.0f : p0 > 1.5f ? 1.5f : p0, pros[f * 3 + 1] > 0 ? 1.0f : 0.0f,
                         p2 < -4.5f ? -4.5f : p2 > 3.0f ? 3.0f : p2};
        for (int i = 0; i < TV_C; i++) {
            const float *w = m->prosody_proj_w + i * 3;
            ac_in[(size_t)f * TV_C + i] = row[i] + (w[0] * cond[0] + w[1] * cond[1] + w[2] * cond[2] + m->prosody_proj_b[i]);
        }
    }
    dbg(&c, "prosody", TV_F32, pros, T, 3);
    // ---- acoustic stack, vocoder heads (int8) and source-filter synthesis (float)
    int S = T * TV_HOP;
    res->audio = opt->on_audio ? NULL : xmalloc((size_t)S * sizeof(float));
    const int L = opt->acoustic_lookahead > 0 ? opt->acoustic_lookahead : 0, P = L ? opt->acoustic_past : 0;
    if (!opt->debug) {
        acoustic_stream_run(&c, m, ac_in, pros, T, L, P, opt, res->audio);     // computed as the vocoder needs it
    } else {        // reference: one pass with the same mask, every tensor whole for the debug dumps
        stack_forward(&c, &m->acoustic, "acoustic_stack", ac_in, T, ac_in, L, P);  // the final LN replaces ac_in
        dbg(&c, "acoustic", TV_F32, ac_in, T, TV_C);
        c.saturations += tv_vocode(m, ac_in, pros, T, opt, res->audio);
    }
    res->n_samples = S;
    res->n_frames = T;
    res->durations = dur;
    res->qacc_saturations = c.saturations;
    tv_free(frames); tv_free(vowel); tv_free(pros);
    return 0;
}
