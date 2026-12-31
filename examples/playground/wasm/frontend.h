#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// The directory contains model.bin, lexicon.bin and the speech/ assets.
int spx_front_init(const char *assets_dir);

// Returns the number of paired entries (including BOS and EOS), or
// -1 for unreadable text, -2 for a full buffer or -3 for invalid arguments.
int spx_phones(const char *utf8, int *ids, int *stress, int cap);

#ifdef __cplusplus
}
#endif
