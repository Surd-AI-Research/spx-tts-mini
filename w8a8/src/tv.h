// Model layout and streaming inference API for SPX TTS Mini W8A8.
// Modified by SurdAI from tiny-voca-esp32s3. See LICENSE and UPSTREAM.md.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TV_C 192            // channels
#define TV_HEADS 4
#define TV_HEAD_DIM 48
#define TV_FF 640
#define TV_KERNEL 7
#define TV_PRED 128         // duration predictor channels
#define TV_HOP 256
#define TV_SAMPLE_RATE 24000
#define TV_QACC_MAX 524287  // QACC lanes are 20-bit signed and saturate

// ---------------------------------------------------------------- container (export.py)
typedef struct {
    char name[64];
    uint32_t dtype, ndim, shape[4], offset, nbytes;
} tv_entry;

typedef struct {
    const uint8_t *base;
    const tv_entry *entries;
    uint32_t count;
    uint16_t *slots;
} tv_file;

enum { TV_F32 = 0, TV_I8 = 1, TV_I32 = 2 };

int tv_file_open(tv_file *f, const void *data, size_t size);       // 0 on success
const tv_entry *tv_file_find(const tv_file *f, const char *name);
const void *tv_file_get(const tv_file *f, const char *name, uint32_t dtype, uint32_t nelem);  // NULL if missing/mismatch

// ---------------------------------------------------------------- model
typedef struct {
    const int8_t *wq;       // [Npad/16][K][16]
    const float *ws, *b;    // [N]
    const int32_t *pre;     // [chunks][N] centring preload, or NULL
    float *bias;            // [N] bias used by the epilogue (folded constants included)
    int N, K, chunks;
    float in_scale;         // scale of the int8 input
    void *backend;          // kernel-backend data (e.g. packed QACC preloads)
} tv_linear;

typedef struct {
    const float *norm1_w, *norm1_b, *norm2_w, *norm2_b, *dw_w, *dw_b;
    tv_linear qkv, out, expand, project;
    float s_ln1, s_q, s_k, s_v, s_attn, s_dw, s_pre, s_gelu;  // int8 scales (gelu: asymmetric step)
    int8_t gelu_lut[256];   // pre code (-127..127) + 128 -> gelu code (-128..127)
    uint8_t *softmax_lut;   // [gap] = round(127 * exp(-gap * score_scale)), gap = max dot - dot
    int softmax_n;          // table length; larger gaps give weight 0
} tv_block;

typedef struct {
    tv_block *blocks;
    int count;
    const float *norm_w, *norm_b;
} tv_stack;

typedef struct {
    tv_linear conv1, conv2;
    const float *norm1_w, *norm1_b, *norm2_w, *norm2_b, *out_w, *out_b;
} tv_duration;

typedef struct {
    tv_linear expand, project;
    int8_t *silu_lut;
} tv_residual;

typedef struct {
    tv_file file;
    const float *tokens, *stress, *voices, *frame_voices;   // embeddings
    const float *languages, *tone_curves;
    const int8_t *phone_kind;
    int vocab_count, stress_count, voice_count, zh_token, en_token, space_token, comma_token;
    float tone_retain;
    tv_stack encoder, prosody, acoustic;
    tv_block block_storage[11];
    // duration predictor
    tv_duration duration[2];
    tv_residual text_delta, prosody_delta, harmonic_delta, noise_delta;
    // frame-level
    const float *frame_pos_w, *frame_pos_b, *prosody_head_w, *prosody_head_b, *prosody_proj_w, *prosody_proj_b;
    // vocoder heads
    tv_linear harmonic, noise;
    float s_voc;
    char error[128];
} tv_model;

int tv_model_init(tv_model *m, const void *data, size_t size);   // 0 on success, else see m->error
void tv_model_free(tv_model *m);

// ---------------------------------------------------------------- inference
// Audio sink for streaming output: called with consecutive chunks of samples.
typedef void (*tv_audio_fn)(void *user, const float *samples, int n);

// Debug hook: called with intermediate tensors (names as in the golden dump).
typedef void (*tv_debug_fn)(void *user, const char *name, int dtype, const void *data, int rows, int cols);

typedef struct {
    // Voiced frames at the input of the pitch-conditioned acoustic model.
    unsigned count;
    float sum, sum2;
} tv_pitch_stats;

typedef struct {
    int mixed;  // original input contained ASCII letters or digits
    float speed;                    // 1.0
    const float *noise;             // NULL: engine's own Gaussian noise; else n_frames*TV_HOP values
    uint32_t seed;
    const int32_t *force_durations; // NULL: predicted
    int max_frames;                 // > 0: return TV_TOO_LONG instead of synthesizing more frames
    int initial_bos_max_frames; // 0 keeps predicted duration, only used at request start
    int word_boundary_max_frames, comma_min_frames, comma_max_frames, trailing_max_frames;
    // The acoustic stack is streamed into the vocoder. With a look-ahead > 0 a frame sees only that
    // many later frames, so sound starts before the whole stack is done; with past > 0 (only used with
    // a look-ahead) also only that many earlier ones, so its memory does not grow with the utterance.
    // A look-ahead without a past keeps whole-utterance keys and values for every block. 0: full
    // attention. Debug runs compute the same in one pass, with every tensor whole.
    int acoustic_lookahead;
    int acoustic_past;
    int stream_block_samples;       // 0: default vocoder block scheduling
    int stream_prefetch_frames;     // 0: default acoustic prefetch tile
    tv_audio_fn on_audio;           // set: audio is streamed here and tv_result.audio stays NULL
    void *audio_user;
    tv_debug_fn debug;
    void *debug_user;
    int *clause_frames;           // optional length for the speaker buffer
    int tempo_percent;         // 0 defaults to 100% of the selected voice's rate
    int pitch_semitones;       // transposition, independent of duration
    int intonation_percent;    // 0 defaults to 100% of the original log F0 range
    tv_pitch_stats *pitch_stats;
    int duration_only;              // stop after the encoder and report the predicted frame count
} tv_options;

typedef struct {
    float *audio;                   // n_samples (caller frees)
    int n_samples, n_frames;
    int32_t *durations;             // n_tokens (caller frees)
    long qacc_saturations;          // must be 0
} tv_result;

#define TV_TOO_LONG (-3)            // predicted frames exceed tv_options.max_frames; split the text
int tv_synthesize(const tv_model *m, const int32_t *ids, const int32_t *stress, int n_tokens, int voice,
                  const tv_options *opt, tv_result *out);

// Last stage alone: acoustic features [T][192] + prosody [T][3] -> audio [T*hop] (or opt->on_audio).
// Returns saturations.
long tv_vocode(const tv_model *m, const float *acoustic, const float *prosody, int T, const tv_options *opt, float *audio);

// ---------------------------------------------------------------- profiling (microseconds per op category)
enum { TV_P_MATMUL, TV_P_EPILOGUE, TV_P_ATTN_DOT, TV_P_SOFTMAX, TV_P_ATTN_PV, TV_P_NORM, TV_P_DW, TV_P_QUANT, TV_P_GELU, TV_P_ROPE,
       TV_P_VOC_CEP, TV_P_VOC_SHAPE, TV_P_VOC_PULSE, TV_P_COUNT };
extern uint64_t tv_prof[TV_P_COUNT];
uint64_t tv_time_us(void);          // provided by the kernel backend
void tv_profile_reset(void);
void tv_profile_report(void);       // printf, one line per category
#define TV_PROF(id, stmt) do { uint64_t tv_t0_ = tv_time_us(); stmt; tv_prof[id] += tv_time_us() - tv_t0_; } while (0)

// ---------------------------------------------------------------- internals shared with the DSP file
// Frame f of harmonic, noise_params and f0 is at f % ring (ring 0: T, whole arrays). need (may be
// NULL) is called before each block with the number of leading frames that must be final by then,
// so the caller can compute them as they are asked for.
typedef void (*tv_need_fn)(void *user, int frames);
void tv_vocoder_stream(const float *harmonic, const float *noise_params, const float *f0, const float *noise,
                       uint64_t seed, int T, int ring, tv_audio_fn sink, void *user, tv_need_fn need, void *need_user,
                       int block_samples);
void tv_vocoder(const float *harmonic /*[T][98]*/, const float *noise_params /*[T][36]*/, const float *f0 /*[T]*/,
                const float *noise /*[T*hop]*/, int T, float *audio /*[T*hop]*/);

#ifdef __cplusplus
}
#endif
