/* SPDX-License-Identifier: MIT
 * Data shared by the Hermes cave and vintendo-cc-card.elf.
 * Adapted from ps5-spotify-card / ps5-discord-ng (MIT).
 */
#ifndef PLAYPOD_CAVE_CTX_H
#define PLAYPOD_CAVE_CTX_H
#include <stdint.h>

struct jsi_buf { uint64_t vtable, size, data; };
struct shared_ctrl { uint64_t vtable, strong, weak; };
struct shared_holder { uint64_t ptr, ctrl; };

/* A std::string that says "ppcard" in both libc++ layouts found in libhermes:
 *  13.60: text or pointer at 0, size at 16, capacity at 24
 *   9.60: text or pointer at 8, size at 24, capacity at 32
 */
struct both_string { char text[8]; uint64_t ptr, size, cap_or_size, cap; };

struct cave_ctx {
    uint64_t magic;      /* "PPCARD01" */
    uint64_t orig_eval;  /* previous vtable slot (chains cleanly with other payloads) */
    uint64_t enabled;
    uint64_t seen, injected;
    uint64_t buf_vtable[4];
    struct shared_ctrl ctrl;
    struct jsi_buf script;
    struct shared_holder script_holder;
    struct both_string url;
};
#endif
