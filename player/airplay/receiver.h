// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    char title[96];
    char artist[80];
    char album[80];
    char artwork_path[192];
    uint64_t position_ms;
    uint64_t duration_ms;
    uint64_t progress_at_ms;
    uint32_t seq;
    bool has_progress;
} air_meta_t;
// Called from the single player thread. Output is 48 kHz stereo s16.
bool air_start(const char *art_dir);
void air_stop(void);
bool air_read(int16_t *stereo, unsigned frames, bool discard, bool *flushed);
unsigned air_pin(void); // zero if idle, otherwise 10000 + four-digit PIN
void air_meta(air_meta_t *out);
#ifdef __cplusplus
}
#endif
