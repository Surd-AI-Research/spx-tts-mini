#include "voice.h"
#include <emscripten.h>

EM_JS(void, send_pcm, (const int16_t *pcm, int samples), {
    const start = pcm >> 1;
    Module['onPCM'](HEAP16.slice(start, start + samples));
});

extern "C" void spx_pcm(const int16_t *pcm, int samples) {
    send_pcm(pcm, samples);
}
