#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// One instance per worker. The caller owns the verified weights and must
// keep them in memory until the next load. Pass (NULL, 0) to unload.
int spx_load(const unsigned char *data, int size);

// Each request starts a fresh utterance. Zero means success.
int spx_speak(const int *ids, const int *stress, int count, double voice_speed,
              int tempo, int pitch, int intonation);

// The host must copy the 24 kHz mono PCM16 samples before returning.
void spx_pcm(const int16_t *pcm, int samples);

#ifdef __cplusplus
}
#endif
