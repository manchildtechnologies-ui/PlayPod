/* SPDX-License-Identifier: MIT
 * Code that runs inside SceShellUI in place of Hermes' evaluateJavaScript.
 * When a UI bundle containing the Control Center music card ("mc/homeCard") starts,
 * it evaluates PlayPod's script first and then tail-calls the previous evaluateJavaScript.
 *
 * Adapted from ps5-spotify-card / ps5-discord-ng (MIT).
 */
#include <stddef.h>
#include <stdint.h>

#include "cave_ctx.h"

typedef void *(*eval_fn)(void *sret, void *rt, const void *holder, const void *url);
typedef size_t (*size_fn)(const void *buf);
typedef const uint8_t *(*data_fn)(const void *buf);

__attribute__((section(".ctx"), used)) static volatile struct cave_ctx g_ctx;

__attribute__((visibility("default"))) void pp_buf_dtor(void *self) { (void)self; }
__attribute__((visibility("default"))) size_t pp_buf_size(const void *self) {
    return (size_t)((const struct jsi_buf *)self)->size;
}
__attribute__((visibility("default"))) const uint8_t *pp_buf_data(const void *self) {
    return (const uint8_t *)(uintptr_t)((const struct jsi_buf *)self)->data;
}

static int is_hbc(const uint8_t *p) {
    static const uint8_t magic[8] = {0xc6, 0x1f, 0xbc, 0x03, 0xc1, 0x03, 0x19, 0x1f};
    for (int i = 0; i < 8; i++)
        if (p[i] != magic[i]) return 0;
    return 1;
}

static int has_music_card(const uint8_t *p, size_t n) {
    static const char needle[] = "mc/homeCard";
    const size_t len = sizeof(needle) - 1;
    for (size_t i = 0; i + len <= n; i++) {
        if (p[i] != 'm' || p[i + 1] != 'c' || p[i + 2] != '/') continue;
        size_t k = 3;
        while (k < len && p[i + k] == (uint8_t)needle[k]) k++;
        if (k == len) return 1;
    }
    return 0;
}

__attribute__((visibility("default")))
void *pp_hook_eval(void *sret, void *rt, const void *holder, const void *url) {
    eval_fn orig = (eval_fn)g_ctx.orig_eval;
    const void *buf = holder ? *(const void *const *)holder : 0;
    g_ctx.seen++;
    if (buf && g_ctx.enabled) {
        const void *const *vt = *(const void *const *const *)buf;
        size_t n = ((size_fn)vt[2])(buf);
        if (n >= 0x100000u) {
            const uint8_t *p = ((data_fn)vt[3])(buf);
            if (p && is_hbc(p) && has_music_card(p, n)) {
                uint8_t ignored[64];
                g_ctx.injected++;
                orig(ignored, rt, (const void *)&g_ctx.script_holder, (const void *)&g_ctx.url);
            }
        }
    }
    __attribute__((musttail)) return orig(sret, rt, holder, url);
}
