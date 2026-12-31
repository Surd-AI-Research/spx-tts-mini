#pragma once
#ifdef __cplusplus
extern "C" {
#endif

// One model per worker. Loading nullptr with size zero unloads the model.
int spx_float_load(const unsigned char *data, int size, int int8);
int spx_float_speak(const int *ids, const int *stress, int count, double voice_speed,
                    int tempo, int pitch, int intonation);

#ifdef __cplusplus
}
#endif
