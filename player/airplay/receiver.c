// SPDX-License-Identifier: AGPL-3.0-or-later
// PlayPod audio-only receiver. UxPlay handles discovery, pairing and transport.
// No mirroring, video casting, external renderer, or secondary PCM server.
#include "receiver.h"
#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <openssl/rand.h>
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
#include "raop.h"

static dnssd_t *discovery;
static raop_t *server;
static bool initialized, advertised;
static atomic_uint pairing;
static char registered[128];
static char art_root[160];
static air_meta_t current_meta;
static unsigned art_seq;
static AVCodecContext *decoder;
static AVPacket *packet;
static AVFrame *frame;
static SwrContext *resampler;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
enum { capacity = 48000 * 3, prebuffer = 4800 };
static int16_t ring[capacity][2];
static unsigned head, queued;
static bool primed, reset;
static float gain;

static uint64_t mono_ms_air(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void clear_art_locked(void) {
    if (current_meta.artwork_path[0]) {
        (void)unlink(current_meta.artwork_path);
        current_meta.artwork_path[0] = 0;
    }
}

static void clear_meta_locked(void) {
    clear_art_locked();
    current_meta.title[0] = 0;
    current_meta.artist[0] = 0;
    current_meta.album[0] = 0;
    current_meta.position_ms = 0;
    current_meta.duration_ms = 0;
    current_meta.progress_at_ms = 0;
    current_meta.has_progress = false;
    ++current_meta.seq;
}

static void flush(void *unused) {
    pthread_mutex_lock(&lock);
    if (decoder) avcodec_flush_buffers(decoder);
    swr_free(&resampler);
    queued = head = 0;
    primed = false;
    reset = true;
    pthread_mutex_unlock(&lock);
}

static void disconnect_connection(void *unused) {
    pthread_mutex_lock(&lock);
    if (decoder) avcodec_flush_buffers(decoder);
    swr_free(&resampler);
    queued = head = 0;
    primed = false;
    reset = true;
    clear_meta_locked();
    pthread_mutex_unlock(&lock);
}

static void enqueue(const int16_t *samples, unsigned n) {
    // Drop old audio on a slow output. Never block the network on the controller.
    if (queued + n > capacity) {
        head = (head + queued - prebuffer) % capacity;
        queued = prebuffer;
        reset = true;
    }
    for (unsigned i = 0; i < n; ++i) {
        int16_t *dest = ring[(head + queued++) % capacity];
        dest[0] = samples[2*i];
        dest[1] = samples[2*i+1];
    }
}

bool air_read(int16_t *stereo, unsigned frames, bool discard, bool *flushed) {
    pthread_mutex_lock(&lock);
    *flushed = reset;
    reset = false;
    if (discard) queued = 0;
    if (queued >= prebuffer) primed = true;
    if (queued < frames) primed = false;
    if (primed) {
        for (unsigned i = 0; i < frames; ++i) {
            stereo[2*i] = (int16_t)(ring[head][0] * gain);
            stereo[2*i+1] = (int16_t)(ring[head][1] * gain);
            head = (head + 1) % capacity;
        }
        queued -= frames;
    }
    bool ready = primed;
    pthread_mutex_unlock(&lock);
    return ready;
}

void air_meta(air_meta_t *out) {
    if (!out) return;
    pthread_mutex_lock(&lock);
    *out = current_meta;
    pthread_mutex_unlock(&lock);
}

static void copy_dmap_str(char *dst, size_t cap, const unsigned char *src, uint32_t len) {
    if (!cap) return;
    size_t n = len < cap - 1 ? (size_t)len : cap - 1;
    size_t out = 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = src[i];
        if (c == 0) break;
        if (c < 0x20 || c == 0x7f) dst[out++] = ' ';
        else dst[out++] = (char)c;
    }
    // Trim trailing spaces and avoid splitting a multi-byte UTF-8 sequence.
    while (out > 0 && (dst[out - 1] & 0xc0) == 0x80) --out;
    if (out > 0 && (unsigned char)dst[out - 1] >= 0xc0) --out;
    while (out > 0 && dst[out - 1] == ' ') --out;
    dst[out] = 0;
}

static uint32_t read_be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void set_metadata(void *unused, const void *buffer, int buflen) {
    if (!buffer || buflen < 8) return;
    const unsigned char *p = (const unsigned char *)buffer;
    uint32_t total = read_be32(p + 4);
    if (memcmp(p, "mlit", 4) != 0 || total > (uint32_t)(buflen - 8)) return;
    p += 8;
    uint32_t rem = total;

    char title[sizeof current_meta.title] = {0};
    char artist[sizeof current_meta.artist] = {0};
    char album[sizeof current_meta.album] = {0};
    bool got_title = false, got_artist = false, got_album = false;

    while (rem >= 8) {
        const unsigned char *tag = p;
        uint32_t len = read_be32(p + 4);
        p += 8;
        rem -= 8;
        if (len > rem) break;
        if (memcmp(tag, "minm", 4) == 0) {
            copy_dmap_str(title, sizeof title, p, len);
            got_title = true;
        } else if (memcmp(tag, "asar", 4) == 0) {
            copy_dmap_str(artist, sizeof artist, p, len);
            got_artist = true;
        } else if (memcmp(tag, "asal", 4) == 0) {
            copy_dmap_str(album, sizeof album, p, len);
            got_album = true;
        }
        p += len;
        rem -= len;
    }
    if (!got_title && !got_artist && !got_album) return;
    pthread_mutex_lock(&lock);
    if (got_title) snprintf(current_meta.title, sizeof current_meta.title, "%s", title);
    if (got_artist) snprintf(current_meta.artist, sizeof current_meta.artist, "%s", artist);
    else if (got_title) current_meta.artist[0] = 0;
    if (got_album) snprintf(current_meta.album, sizeof current_meta.album, "%s", album);
    else if (got_title) current_meta.album[0] = 0;
    ++current_meta.seq;
    pthread_mutex_unlock(&lock);
}

static void set_coverart(void *unused, const void *buffer, int buflen) {
    if (!buffer || buflen <= 0) {
        pthread_mutex_lock(&lock);
        clear_art_locked();
        ++current_meta.seq;
        pthread_mutex_unlock(&lock);
        return;
    }
    if (buflen > 4 * 1024 * 1024) return;
    const unsigned char *b = (const unsigned char *)buffer;
    const char *ext = NULL;
    if (buflen >= 3 && b[0] == 0xff && b[1] == 0xd8 && b[2] == 0xff) ext = "jpg";
    else if (buflen >= 8 && memcmp(b, "\x89PNG\r\n\x1a\n", 8) == 0) ext = "png";
    if (!ext) return;

    char dir[sizeof art_root];
    unsigned next_id = 0;
    pthread_mutex_lock(&lock);
    snprintf(dir, sizeof dir, "%s", art_root);
    next_id = ++art_seq;
    pthread_mutex_unlock(&lock);
    if (!dir[0]) return;

    (void)mkdir(dir, 0755);
    char final_path[sizeof current_meta.artwork_path];
    char tmp_path[sizeof current_meta.artwork_path + 8];
    if (snprintf(final_path, sizeof final_path, "%s/airplay-%u.%s", dir, next_id, ext) >= (int)sizeof final_path) return;
    if (snprintf(tmp_path, sizeof tmp_path, "%s.tmp", final_path) >= (int)sizeof tmp_path) return;

    FILE *f = fopen(tmp_path, "wb");
    if (!f) return;
    bool ok = fwrite(b, 1, (size_t)buflen, f) == (size_t)buflen;
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(tmp_path, final_path) != 0) {
        (void)unlink(tmp_path);
        return;
    }

    pthread_mutex_lock(&lock);
    if (current_meta.artwork_path[0] && strcmp(current_meta.artwork_path, final_path) != 0)
        (void)unlink(current_meta.artwork_path);
    snprintf(current_meta.artwork_path, sizeof current_meta.artwork_path, "%s", final_path);
    ++current_meta.seq;
    pthread_mutex_unlock(&lock);
}

static void stop_coverart(void *unused) {
    pthread_mutex_lock(&lock);
    clear_art_locked();
    ++current_meta.seq;
    pthread_mutex_unlock(&lock);
}

static void set_progress(void *unused, uint32_t *start, uint32_t *curr, uint32_t *end) {
    if (!start || !curr || !end) return;
    uint32_t total = *end - *start;
    uint32_t pos = *curr - *start;
    if (total == 0 || total > 44100u * 3600u * 12u) return;
    uint64_t dur_ms = (uint64_t)total * 1000ULL / 44100ULL;
    uint64_t pos_ms = pos <= total ? (uint64_t)pos * 1000ULL / 44100ULL : dur_ms;
    uint64_t now = mono_ms_air();
    pthread_mutex_lock(&lock);
    current_meta.duration_ms = dur_ms;
    current_meta.position_ms = pos_ms;
    current_meta.progress_at_ms = now;
    current_meta.has_progress = true;
    ++current_meta.seq;
    pthread_mutex_unlock(&lock);
}

static void audio(void *unused, raop_ntp_t *clock, audio_decode_struct *data) {
    if (data->ct != 2 || data->data_len <= 0 || data->data_len > 8192 || !data->data) return;
    if (data->data[0] != 0x20) return;
    pthread_mutex_lock(&lock);
    if (av_new_packet(packet, data->data_len) == 0) {
        memcpy(packet->data, data->data, data->data_len);
        int rc = avcodec_send_packet(decoder, packet);
        av_packet_unref(packet);
        while (rc == 0 && avcodec_receive_frame(decoder, frame) == 0) {
            if (frame->sample_rate == 44100 && frame->ch_layout.nb_channels == 2 &&
                frame->nb_samples > 0 && frame->nb_samples <= 352) {
                AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
                if (!resampler && (swr_alloc_set_opts2(&resampler, &stereo, AV_SAMPLE_FMT_S16, 48000,
                    &frame->ch_layout, frame->format, 44100, 0, NULL) < 0 || swr_init(resampler) < 0))
                    swr_free(&resampler);
                if (resampler) {
                    int16_t samples[512 * 2];
                    uint8_t *out = (uint8_t *)samples;
                    int n = swr_convert(resampler, &out, 512, (const uint8_t **)frame->extended_data, frame->nb_samples);
                    if (n > 0) enqueue(samples, (unsigned)n);
                }
            }
            av_frame_unref(frame);
        }
    }
    pthread_mutex_unlock(&lock);
}

static bool open_audio(void) {
    // ALAC configuration for AirPlay audio (352 samples, 16-bit stereo, 44.1 kHz).
    static const uint8_t config[36] = {
        0,0,0,36,'a','l','a','c',0,0,0,0,0,0,1,96,0,16,40,10,14,2,0,255,
        0,0,0,0,0,0,0,0,0,0,172,68
    };
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_ALAC);
    if (!codec || !(decoder = avcodec_alloc_context3(codec))) return false;
    decoder->extradata = av_mallocz(sizeof config + AV_INPUT_BUFFER_PADDING_SIZE);
    if (!decoder->extradata) return false;
    memcpy(decoder->extradata, config, sizeof config);
    decoder->extradata_size = sizeof config;
    decoder->thread_count = 1;
    packet = av_packet_alloc();
    frame = av_frame_alloc();
    return packet && frame && avcodec_open2(decoder, codec, NULL) == 0;
}

static void volume(void *unused, float db) {
    pthread_mutex_lock(&lock);
    gain = !(db > -144) ? 0 : db >= 0 ? 1 : powf(10, db / 20);
    pthread_mutex_unlock(&lock);
}
static double initial_volume(void *unused) { return 0; }
static void show_pin(void *unused, char *pin) {
    if (pin && strlen(pin) == 4 && strspn(pin, "0123456789") == 4)
        atomic_store(&pairing, 10000u + (unsigned)atoi(pin));
}
unsigned air_pin(void) { return atomic_load(&pairing); }
static void remember(void *unused, const char *id, const char *key, const char *name) {
    if (key && strlen(key) < sizeof registered) strcpy(registered, key);
    atomic_store(&pairing, 0);
}
static bool known(void *unused, const char *key) {
    return key && registered[0] && !strcmp(registered, key);
}
static void skip_video(void *unused, raop_ntp_t *clock, video_decode_struct *data) {}
static int reject_video(void *unused, video_codec_t codec, unsigned short a, unsigned short b,
                        unsigned short c, unsigned short d, unsigned short e, unsigned short f) { return -1; }
static void noop(void *unused) {}
static void reset_video(void *unused, reset_type_t type) {}
static void reset_connection(void *unused, int reason) { flush(NULL); }
static void quiet(void *unused, int level, const char *message) {}

void air_stop(void) {
    if (advertised) {
        dnssd_unregister_raop(discovery);
        dnssd_unregister_airplay(discovery);
        advertised = false;
    }
    if (server) {
        raop_destroy(server);
        server = NULL;
    }
    dnssd_destroy(discovery);
    discovery = NULL;
    disconnect_connection(NULL);
    avcodec_free_context(&decoder);
    av_packet_free(&packet);
    av_frame_free(&frame);
    memset(registered, 0, sizeof registered);
    atomic_store(&pairing, 0);
}

bool air_start(const char *art_dir) {
    int error = 0;
    unsigned short port = 0, tcp[2] = {0}, udp[3] = {0};
    unsigned char mac[6];
    char id[18];
    raop_callbacks_t cb = {0};
    if (!initialized) { ntp_global_init(); initialized = true; }
    pthread_mutex_lock(&lock);
    snprintf(art_root, sizeof art_root, "%s", art_dir ? art_dir : "");
    clear_meta_locked();
    pthread_mutex_unlock(&lock);
    gain = 1;
    if (!open_audio() || RAND_bytes(mac, sizeof mac) != 1) goto fail;
    mac[0] = (mac[0] & 0xfc) | 2;
    snprintf(id, sizeof id, "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    discovery = dnssd_init("PlayPod", 7, (const char *)mac, 6, 1, &error);
    if (!discovery || error) goto fail;
    dnssd_set_airplay_features(discovery, 0, 0);
    dnssd_set_airplay_features(discovery, 4, 0);
    dnssd_set_airplay_features(discovery, 7, 0);
    dnssd_set_airplay_features(discovery, 27, 1);
    dnssd_set_airplay_features(discovery, 42, 0);
    cb.audio_process = audio;
    cb.audio_flush = flush;
    cb.audio_set_volume = volume;
    cb.audio_set_client_volume = initial_volume;
    cb.audio_set_metadata = set_metadata;
    cb.audio_set_coverart = set_coverart;
    cb.audio_stop_coverart_rendering = stop_coverart;
    cb.audio_set_progress = set_progress;
    cb.display_pin = show_pin;
    cb.register_client = remember;
    cb.check_register = known;
    cb.conn_destroy = disconnect_connection;
    cb.conn_reset = reset_connection;
    cb.conn_feedback = noop;
    cb.video_process = skip_video;
    cb.video_reset = reset_video;
    cb.video_set_codec_and_size = reject_video;
    cb.video_pause = cb.video_resume = noop;
    server = raop_init(&cb);
    if (!server) goto fail;
    raop_set_log_callback(server, quiet, NULL);
    // UxPlay requires a fully initialized HTTP server in raop_destroy.
    if (raop_init2(server, 1, id, "")) { server = NULL; goto fail; }
    raop_set_plist(server, "pin", 0);
    raop_set_tcp_ports(server, tcp);
    raop_set_udp_ports(server, udp);
    raop_set_dnssd(server, discovery);
    if (raop_start_httpd(server, &port) <= 0 || !port) goto fail;
    raop_set_port(server, port);
    advertised = true;
    if (dnssd_register_raop(discovery, port) || dnssd_register_airplay(discovery, port)) goto fail;
    return true;
fail:
    air_stop();
    return false;
}
