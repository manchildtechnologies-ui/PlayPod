// SPDX-License-Identifier: AGPL-3.0-or-later
// First-open splash video player for PlayPod (plays crisp 640x360 24fps MJPEG
// intro.mjp + 48 kHz stereo intro.pcm inside the PlayPod box before controls appear).
#pragma once

#include "overlay_ui.hpp"
#include "vintendo_music_relay.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_FAILURE_STRINGS
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC(sz) std::malloc(sz)
#define STBI_FREE(p) std::free(p)
static inline void* playpod_stbi_realloc_sized(void* p, std::size_t old_sz, std::size_t new_sz) {
    if (!new_sz) { std::free(p); return nullptr; }
    void* out = std::malloc(new_sz);
    if (!out) return nullptr;
    if (p) {
        std::memcpy(out, p, old_sz < new_sz ? old_sz : new_sz);
        std::free(p);
    }
    return out;
}
#define STBI_REALLOC_SIZED(p, oldsz, newsz) playpod_stbi_realloc_sized(p, oldsz, newsz)
#define STBI_REALLOC(p, newsz) playpod_stbi_realloc_sized(p, newsz, newsz)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#include "../../../third_party/radio/third_party/stb_image.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace vintendo::ui {

struct IntroPlayer {
    static constexpr const char* kVideoPath = "/user/data/vintendo-native-ui/music/assets/intro.mjp";
    static constexpr const char* kSeenPath  = "/user/data/vintendo-native-ui/intro-v2.seen";
    static constexpr std::uint32_t kMaxW = 960, kMaxH = 540, kMaxFrames = 400;
    static constexpr std::uint32_t kMaxFrameBytes = 512 * 1024;

    bool active = false;
    bool checked_seen = false;
    bool seen = false;
    int fd = -1;
    std::uint32_t width = 0, height = 0, fps = 24, frame_count = 0;
    std::uint32_t frame_offsets[kMaxFrames + 1]{};
    std::uint32_t last_frame = 0xffffffffu;
    std::uint64_t start_ms = 0;
    std::uint8_t* rgba = nullptr;
    std::uint8_t* raw = nullptr;
    std::size_t rgba_bytes = 0;
    void* widget = nullptr;

    static bool file_exists(const char* p) {
        struct stat st{};
        return ::stat(p, &st) == 0;
    }

    static bool read_full(int f, void* dst, std::size_t n) {
        auto* p = static_cast<std::uint8_t*>(dst);
        std::size_t got = 0;
        while (got < n) {
            const ssize_t r = ::read(f, p + got, n - got);
            if (r <= 0) return false;
            got += std::size_t(r);
        }
        return true;
    }

    bool load_frame(std::uint32_t idx) {
        if (fd < 0 || idx >= frame_count || !rgba || !raw) return false;
        const std::uint32_t off = frame_offsets[idx];
        const std::uint32_t sz = frame_offsets[idx + 1] - off;
        if (!sz || sz > kMaxFrameBytes) return false;
        if (::lseek(fd, static_cast<off_t>(off), SEEK_SET) != static_cast<off_t>(off)) return false;
        if (!read_full(fd, raw, sz)) return false;
        int w = 0, h = 0, comp = 0;
        stbi_uc* decoded = stbi_load_from_memory(raw, static_cast<int>(sz), &w, &h, &comp, 4);
        if (!decoded) return false;
        const bool ok = (static_cast<std::uint32_t>(w) == width && static_cast<std::uint32_t>(h) == height);
        if (ok) std::memcpy(rgba, decoded, rgba_bytes);
        stbi_image_free(decoded);
        return ok;
    }

    void mark_seen() {
        seen = true;
        checked_seen = true;
        const int f = ::open(kSeenPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (f >= 0) { (void)::write(f, "1\n", 2); ::close(f); }
    }

    void release_io() {
        vintendo::music::relay::intro_audio_active.store(false, std::memory_order_release);
        if (fd >= 0) { ::close(fd); fd = -1; }
        if (rgba) { std::free(rgba); rgba = nullptr; }
        if (raw) { std::free(raw); raw = nullptr; }
        rgba_bytes = 0;
        last_frame = 0xffffffffu;
    }

    bool should_play() {
        if (!checked_seen) {
            checked_seen = true;
            seen = file_exists(kSeenPath);
        }
        return !seen && file_exists(kVideoPath);
    }

    bool start(oui::Builder& b, const oui::Rect& card_bounds, std::uint64_t now_ms) {
        if (!should_play()) return false;
        fd = ::open(kVideoPath, O_RDONLY);
        if (fd < 0) return false;
        std::uint32_t hdr[5]{};
        if (!read_full(fd, hdr, sizeof hdr) || std::memcmp(&hdr[0], "PPMJ", 4) != 0) {
            release_io(); return false;
        }
        width = hdr[1]; height = hdr[2]; fps = hdr[3]; frame_count = hdr[4];
        if (!width || !height || width > kMaxW || height > kMaxH || !fps || fps > 60 ||
            !frame_count || frame_count > kMaxFrames) {
            release_io(); return false;
        }
        std::uint32_t sizes[kMaxFrames]{};
        if (!read_full(fd, sizes, std::size_t(frame_count) * sizeof(std::uint32_t))) {
            release_io(); return false;
        }
        std::uint32_t cur = std::uint32_t(sizeof hdr + std::size_t(frame_count) * sizeof(std::uint32_t));
        for (std::uint32_t i = 0; i < frame_count; ++i) {
            frame_offsets[i] = cur;
            if (sizes[i] > kMaxFrameBytes) { release_io(); return false; }
            cur += sizes[i];
        }
        frame_offsets[frame_count] = cur;
        rgba_bytes = std::size_t(width) * std::size_t(height) * 4u;
        rgba = static_cast<std::uint8_t*>(std::malloc(rgba_bytes));
        raw = static_cast<std::uint8_t*>(std::malloc(kMaxFrameBytes));
        if (!rgba || !raw || !load_frame(0)) { release_io(); return false; }

        const oui::Rect video_rect{card_bounds.x + 16.0f, card_bounds.y + 84.0f, card_bounds.w - 32.0f, 646.0f};
        if (!widget) widget = b.add_dynamic_texture(video_rect, width, height, rgba, rgba_bytes);
        else (void)b.update_dynamic_texture(widget, rgba, rgba_bytes, oui::TextureUpdateMode::DoubleBuffered);
        if (!widget) { release_io(); mark_seen(); return false; }

        b.set_visible(widget, true);
        active = true;
        last_frame = 0;
        start_ms = now_ms;
        vintendo::music::relay::intro_audio_active.store(true, std::memory_order_release);
        return true;
    }

    // Returns true while still playing, false once finished.
    bool step(oui::Builder& b, std::uint64_t now_ms) {
        if (!active) return false;
        const std::uint64_t elapsed = now_ms >= start_ms ? (now_ms - start_ms) : 0;
        const std::uint32_t target = static_cast<std::uint32_t>((elapsed * fps) / 1000u);
        if (target >= frame_count) {
            stop(b, true);
            return false;
        }
        if (target != last_frame) {
            if (load_frame(target)) {
                (void)b.update_dynamic_texture(widget, rgba, rgba_bytes, oui::TextureUpdateMode::DoubleBuffered);
                last_frame = target;
            }
        }
        return true;
    }

    void stop(oui::Builder& b, bool done) {
        if (widget) b.set_visible(widget, false);
        active = false;
        release_io();
        if (done) mark_seen();
    }
};

} // namespace vintendo::ui
