// SPDX-License-Identifier: AGPL-3.0-or-later
// Host unit tests for PlayPod's built-in AirPlay audio receiver:
// ALAC decode + 44.1->48 kHz resample, corrupt-frame rejection, gain,
// flush/disconnect, overflow cap, PIN pairing, DMAP metadata, cover art,
// progress timeline, and start/stop lifecycle.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../airplay/receiver.c"

static void encode_alac_packets(int count, int16_t amp, void (*emit)(const uint8_t *, int)) {
    const AVCodec *enc_codec = avcodec_find_encoder(AV_CODEC_ID_ALAC);
    assert(enc_codec != NULL);
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;

    AVFrame *in = av_frame_alloc();
    AVPacket *pkt = av_packet_alloc();
    assert(in && pkt);
    in->format = AV_SAMPLE_FMT_S16P;
    in->sample_rate = 44100;
    assert(av_channel_layout_copy(&in->ch_layout, &stereo) == 0);
    in->nb_samples = 352;
    assert(av_frame_get_buffer(in, 0) == 0);

    int phase = 0;
    for (int p = 0; p < count; ++p) {
        AVCodecContext *enc = avcodec_alloc_context3(enc_codec);
        assert(enc != NULL);
        enc->sample_fmt = AV_SAMPLE_FMT_S16P;
        enc->sample_rate = 44100;
        assert(av_channel_layout_copy(&enc->ch_layout, &stereo) == 0);
        assert(avcodec_open2(enc, enc_codec, NULL) == 0);

        assert(av_frame_make_writable(in) == 0);
        int16_t *l = (int16_t *)in->data[0];
        int16_t *r = (int16_t *)in->data[1];
        for (int i = 0; i < 352; ++i) {
            int16_t v = (int16_t)(amp * sin(2.0 * 3.141592653589793 * 440.0 * (phase++) / 44100.0));
            l[i] = v;
            r[i] = (int16_t)(-v);
        }
        assert(avcodec_send_frame(enc, in) == 0);
        assert(avcodec_send_frame(enc, NULL) == 0);
        while (avcodec_receive_packet(enc, pkt) == 0) {
            emit(pkt->data, pkt->size);
            av_packet_unref(pkt);
        }
        avcodec_free_context(&enc);
    }
    av_packet_free(&pkt);
    av_frame_free(&in);
}

static void feed_audio(const uint8_t *data, int size) {
    audio_decode_struct d = {0};
    d.ct = 2;
    d.data = (unsigned char *)data;
    d.data_len = size;
    audio(NULL, NULL, &d);
}

static int peak_abs(const int16_t *buf, unsigned samples) {
    int peak = 0;
    for (unsigned i = 0; i < samples; ++i) {
        int v = buf[i] < 0 ? -buf[i] : buf[i];
        if (v > peak) peak = v;
    }
    return peak;
}

static size_t append_dmap(uint8_t *dst, const char tag[4], const char *val) {
    size_t len = strlen(val);
    memcpy(dst, tag, 4);
    dst[4] = (uint8_t)(len >> 24);
    dst[5] = (uint8_t)(len >> 16);
    dst[6] = (uint8_t)(len >> 8);
    dst[7] = (uint8_t)(len);
    memcpy(dst + 8, val, len);
    return 8 + len;
}

int main(void) {
    char tmp_dir[] = "/tmp/playpod-air-art-XXXXXX";
    assert(mkdtemp(tmp_dir) != NULL);

    // 1. Live start/stop lifecycle.
    assert(air_start(tmp_dir));
    assert(air_pin() == 0);

    // 2. PIN pairing callbacks and client registration.
    show_pin(NULL, "0427");
    assert(air_pin() == 10427);
    show_pin(NULL, "bad!");
    assert(air_pin() == 10427);
    assert(!known(NULL, "client-key-1"));
    remember(NULL, "id1", "client-key-1", "iPhone");
    assert(air_pin() == 0);
    assert(known(NULL, "client-key-1"));
    assert(!known(NULL, "other-key"));

    // 3. DMAP metadata parsing (minm/asar/asal) + sanitization + bad-packet safety.
    uint8_t dmap[256];
    size_t body = 0;
    body += append_dmap(dmap + 8 + body, "minm", "Midnight\nDrive");
    body += append_dmap(dmap + 8 + body, "asar", "Synth\tWave");
    body += append_dmap(dmap + 8 + body, "asal", "Night EP");
    memcpy(dmap, "mlit", 4);
    dmap[4] = (uint8_t)(body >> 24);
    dmap[5] = (uint8_t)(body >> 16);
    dmap[6] = (uint8_t)(body >> 8);
    dmap[7] = (uint8_t)(body);
    set_metadata(NULL, dmap, (int)(8 + body));
    air_meta_t m = {0};
    air_meta(&m);
    assert(strcmp(m.title, "Midnight Drive") == 0);
    assert(strcmp(m.artist, "Synth Wave") == 0);
    assert(strcmp(m.album, "Night EP") == 0);

    // Truncated / malformed DMAP must be ignored without clobbering existing metadata.
    uint8_t bad_dmap[12] = {'m','l','i','t', 0,0,0,99, 'm','i','n','m'};
    set_metadata(NULL, bad_dmap, sizeof bad_dmap);
    air_meta(&m);
    assert(strcmp(m.title, "Midnight Drive") == 0);

    // 4. Cover art JPEG -> PNG replacement, old-file cleanup, invalid magic reject, stop_coverart.
    const uint8_t fake_jpg[8] = {0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46};
    set_coverart(NULL, fake_jpg, sizeof fake_jpg);
    air_meta(&m);
    char first_art[192];
    snprintf(first_art, sizeof first_art, "%s", m.artwork_path);
    assert(strstr(first_art, ".jpg") != NULL);
    struct stat st;
    assert(stat(first_art, &st) == 0 && st.st_size == sizeof fake_jpg);

    // Invalid image bytes are ignored.
    const uint8_t bogus[8] = {'N','O','T','A','N','I','M','G'};
    set_coverart(NULL, bogus, sizeof bogus);
    air_meta(&m);
    assert(strcmp(m.artwork_path, first_art) == 0);

    // Replacing with PNG writes a new unique filename and deletes the previous JPEG.
    const uint8_t fake_png[12] = {0x89,'P','N','G',0x0d,0x0a,0x1a,0x0a, 1,2,3,4};
    set_coverart(NULL, fake_png, sizeof fake_png);
    air_meta(&m);
    assert(strstr(m.artwork_path, ".png") != NULL);
    assert(strcmp(m.artwork_path, first_art) != 0);
    assert(stat(m.artwork_path, &st) == 0 && st.st_size == sizeof fake_png);
    assert(stat(first_art, &st) != 0); // old JPEG removed
    char second_art[192];
    snprintf(second_art, sizeof second_art, "%s", m.artwork_path);

    // 5. Progress timeline (RTP timestamps at 44100 Hz).
    uint32_t rtp_start = 1000000u, rtp_curr = 1000000u + 44100u * 30u, rtp_end = 1000000u + 44100u * 180u;
    set_progress(NULL, &rtp_start, &rtp_curr, &rtp_end);
    air_meta(&m);
    assert(m.has_progress && m.position_ms == 30000 && m.duration_ms == 180000);

    // 6. Audio flush (e.g. pause/seek) keeps metadata & cover art intact!
    flush(NULL);
    air_meta(&m);
    assert(strcmp(m.title, "Midnight Drive") == 0);
    assert(strcmp(m.artwork_path, second_art) == 0);

    // 7. Corrupt ALAC packet (first byte != 0x20) must be ignored.
    uint8_t bad[64];
    memset(bad, 0xFF, sizeof bad);
    feed_audio(bad, sizeof bad);
    int16_t out[512 * 2];
    bool flushed = false;
    assert(!air_read(out, 256, false, &flushed));
    assert(queued == 0);

    // 8. Real ALAC packets decode and resample 44.1 kHz -> 48 kHz stereo.
    encode_alac_packets(24, 16000, feed_audio);
    assert(queued >= prebuffer);
    assert(air_read(out, 256, false, &flushed));
    int full_peak = peak_abs(out, 256 * 2);
    assert(full_peak > 12000);

    // 9. Volume control (-6 dB ~ half, -144 dB -> silence).
    volume(NULL, -6.0206f);
    assert(air_read(out, 256, false, &flushed));
    int half_peak = peak_abs(out, 256 * 2);
    assert(half_peak > full_peak / 3 && half_peak < (full_peak * 2) / 3);
    volume(NULL, -144.0f);
    assert(air_read(out, 256, false, &flushed));
    assert(peak_abs(out, 256 * 2) == 0);
    volume(NULL, 0.0f);

    // 10. Disconnect clears buffered audio, metadata, progress, and deletes temp artwork.
    disconnect_connection(NULL);
    assert(!air_read(out, 256, false, &flushed));
    assert(flushed);
    air_meta(&m);
    assert(m.title[0] == 0 && m.artist[0] == 0 && m.album[0] == 0);
    assert(m.artwork_path[0] == 0 && !m.has_progress);
    assert(stat(second_art, &st) != 0);

    // 11. Ring overflow (> 3 s) drops back cleanly without blocking or corrupting state.
    int16_t chunk[1024 * 2];
    for (int i = 0; i < 1024 * 2; ++i) chunk[i] = 1000;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < 200; ++i) enqueue(chunk, 1024);
    pthread_mutex_unlock(&lock);
    assert(queued <= capacity);
    assert(air_read(out, 256, false, &flushed));
    assert(flushed);

    // 12. Stop clears registered client and allows clean restart.
    air_stop();
    assert(!known(NULL, "client-key-1"));
    assert(air_pin() == 0);
    assert(air_start(tmp_dir));
    air_stop();
    (void)rmdir(tmp_dir);

    puts("PASS: AirPlay receiver ALAC decode, 48 kHz resample, DMAP metadata, cover art, progress, gain, flush, overflow, PIN and restart");
    return 0;
}
