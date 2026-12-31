// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace vintendo::music::relay {
#define VINTENDO_MUSIC_RUNTIME_ROOT "/user/data/vintendo-native-ui"
#define VINTENDO_MUSIC_RELAY_DIR VINTENDO_MUSIC_RUNTIME_ROOT "/music-relay"
#define VINTENDO_MUSIC_RELAY_KEY_PATH VINTENDO_MUSIC_RELAY_DIR "/control.key"
inline constexpr std::uint16_t port = 9146;
inline constexpr std::size_t key_size = 64;
inline constexpr std::size_t hello_size = 2 + key_size;
inline constexpr std::uint8_t version = 2;
// Bit 7 marks natural EOF so the ShellUI worker drains pending PCM before
// closing AudioOut. A pause remains an immediate stop.
inline constexpr std::uint8_t control_play = 0x01;
inline constexpr std::uint8_t control_mic = 0x02;
inline constexpr std::uint8_t control_drain = 0x80;
// One-shot relay status. The player pauses and waits for explicit Play.
inline constexpr std::uint8_t status_speaker_lost = 0x08;
// Session preference shared by the card and audio thread, including while hidden.
inline std::atomic<bool> controller_only{false};
inline std::atomic<bool> speaker_blocked{false};
inline std::atomic<unsigned> haptic_level{0}; // Off, Light, Medium, Strong
inline std::atomic<bool> haptic_unavailable{false};
inline std::atomic<unsigned> light_mode{0}; // Off, Beats, Flow
inline std::atomic<bool> light_unavailable{false};
inline std::atomic<bool> intro_audio_active{false};
inline constexpr char key_path[] = VINTENDO_MUSIC_RELAY_KEY_PATH;

inline void make_hello(const char key[key_size], std::uint8_t out[hello_size]) {
    out[0] = '@';
    out[1] = version;
    std::memcpy(out + 2, key, key_size);
}

inline bool valid_hello(const std::uint8_t* hello, std::size_t size, const char key[key_size]) {
    if (!hello || size != hello_size || hello[0] != '@' || hello[1] != version) return false;
    unsigned diff = 0;
    for (std::size_t i = 0; i < key_size; ++i) diff |= unsigned(hello[i + 2] ^ std::uint8_t(key[i]));
    return diff == 0;
}

inline constexpr bool valid_ack(const char ack[2]) { return ack && ack[0] == 'O' && ack[1] == 'K'; }
} // namespace vintendo::music::relay
