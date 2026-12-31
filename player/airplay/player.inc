// SPDX-License-Identifier: AGPL-3.0-or-later
// Runs on player_main, which owns the relay and all receiver lifecycle calls.
// Command handlers only change the requested source under g_mutex.
void clear_stream_status() {
    g_status.source=ipc::Source::None;
    g_status.playback=ipc::Playback::Stopped;
    g_status.position_ms=g_status.duration_ms=0;
    g_status.lyrics_state=ipc::LyricsState::Unavailable;
    g_status.track_id[0]=g_status.title[0]=g_status.artist[0]=g_status.album[0]=0;
    g_status.lyric_line[0]=g_status.lyric_previous[0]=g_status.lyric_next[0]=0;
    g_status.artwork_path[0]=g_status.error[0]=0;
    g_status.sampled_at_ms=mono_ms();
    ++g_status.status_revision;
}
__attribute__((noinline))
void play_airplay(std::uint32_t generation) {
    pthread_mutex_lock(&g_mutex);
    clear_stream_status();
    g_status.source=ipc::Source::Stream;
    g_status.playback=ipc::Playback::Loading;
    std::snprintf(g_status.title,sizeof g_status.title,"AirPlay");
    std::snprintf(g_status.artist,sizeof g_status.artist,"Starting receiver...");
    pthread_mutex_unlock(&g_mutex);
    char art_dir[320];
    std::snprintf(art_dir,sizeof art_dir,"%s/art",g_runtime_root);
    const bool started=air_start(art_dir);
    bool sending=false;
    std::uint64_t deadline=0, frames=0;
    std::uint32_t seen_meta=0;
    std::vector<vintendo::music::lyrics::Cue> lyrics;
    std::size_t lyric_cursor=0;
    std::string active_lyric;
    std::uint32_t seen_lyrics_revision=0;
    char lyric_title[96]{}, lyric_artist[80]{};
    std::uint64_t lyric_dur_s=0, last_lyric_pos_ms=0;
    while(started&&!g_stop){
        pthread_mutex_lock(&g_mutex);
        const bool switched=g_track_generation!=generation;
        const bool paused=g_paused;
        const int volume=g_status.independent_volume;
        const bool connected=g_relay_client>=0&&!g_relay_broken;
        pthread_mutex_unlock(&g_mutex);
        if(switched)break;

        std::int16_t samples[kGrain*2];
        bool flushed=false;
        const bool ready=air_read(samples,kGrain,paused||!connected,&flushed);
        if(sending&&(!ready||flushed)){
            (void)relay_send_control(0);
            sending=false;
        }
        if(ready){
            if(!sending){
                deadline=mono_ns();
                sending=relay_send_control(1);
            }
            if(sending){
                for(auto& s:samples)s=std::int16_t(std::int32_t(s)*volume/100);
                sending=relay_send_frame('P',0,samples,sizeof samples);
                if(sending)frames+=kGrain;
            }
        }
        const auto pin=air_pin();
        const auto playback=paused?ipc::Playback::Paused:sending?ipc::Playback::Playing:ipc::Playback::Loading;
        air_meta_t meta{};
        air_meta(&meta);
        const char* fallback_detail=paused?"Paused here  ·  Resume for live audio":
            pin?"Open AirPlay to see the code":sending?"Streaming from your phone":
            "Choose PlayPod in AirPlay";
        const char* title=meta.title[0]?meta.title:"AirPlay";
        const char* artist=meta.title[0]?(meta.artist[0]?meta.artist:"AirPlay"):fallback_detail;
        const char* album=meta.title[0]?meta.album:"";
        const auto now=mono_ms();
        std::uint64_t pos_ms=frames*1000/kRate;
        std::uint64_t dur_ms=0;
        if(meta.has_progress&&meta.duration_ms>0){
            dur_ms=meta.duration_ms;
            pos_ms=meta.position_ms;
            if(sending&&!paused&&now>meta.progress_at_ms){
                const auto elapsed=now-meta.progress_at_ms;
                pos_ms=pos_ms+elapsed<dur_ms?pos_ms+elapsed:dur_ms;
            }
        }
        const std::uint16_t next_air=pin?std::uint16_t(pin):ipc::air_ready;
        const bool meta_changed=meta.seq!=seen_meta;
        pthread_mutex_lock(&g_mutex);
        if(g_track_generation==generation){
            const bool time_changed=dur_ms!=g_status.duration_ms||(pos_ms/1000)!=(g_status.position_ms/1000);
            if(meta_changed||time_changed||g_status.airplay!=next_air||g_status.playback!=playback||
               std::strcmp(g_status.title,title)||std::strcmp(g_status.artist,artist)||
               std::strcmp(g_status.album,album)||std::strcmp(g_status.artwork_path,meta.artwork_path)){
                g_status.airplay=next_air;
                g_status.playback=playback;
                std::snprintf(g_status.title,sizeof g_status.title,"%s",title);
                std::snprintf(g_status.artist,sizeof g_status.artist,"%s",artist);
                std::snprintf(g_status.album,sizeof g_status.album,"%s",album);
                std::snprintf(g_status.artwork_path,sizeof g_status.artwork_path,"%s",meta.artwork_path);
                g_status.position_ms=pos_ms;
                g_status.duration_ms=dur_ms;
                g_status.sampled_at_ms=now;
                ++g_status.status_revision;
                seen_meta=meta.seq;
            }
        }
        pthread_mutex_unlock(&g_mutex);

        // Fetch time-synced lyrics via LRCLIB whenever AirPlay reports a new song + duration.
        const std::uint64_t dur_s=dur_ms/1000ULL;
        if(!meta.title[0]){
            if(lyric_title[0]||!lyrics.empty()){
                lyric_title[0]=lyric_artist[0]=0;lyric_dur_s=0;last_lyric_pos_ms=0;
                lyrics.clear();lyric_cursor=0;active_lyric.clear();
                status_lyric("");
                pthread_mutex_lock(&g_mutex);
                if(g_track_generation==generation){g_status.lyrics_state=ipc::LyricsState::Unavailable;++g_status.status_revision;}
                pthread_mutex_unlock(&g_mutex);
            }
        }else if(dur_s>=1&&(std::strcmp(meta.title,lyric_title)||std::strcmp(meta.artist,lyric_artist)||
                 (lyric_dur_s>dur_s?lyric_dur_s-dur_s:dur_s-lyric_dur_s)>2)){
            std::snprintf(lyric_title,sizeof lyric_title,"%s",meta.title);
            std::snprintf(lyric_artist,sizeof lyric_artist,"%s",meta.artist);
            lyric_dur_s=dur_s;last_lyric_pos_ms=0;
            lyrics.clear();lyric_cursor=0;active_lyric.clear();
            status_lyric("");
            LibraryTrack air_track{};
            std::snprintf(air_track.title,sizeof air_track.title,"%s",meta.title);
            std::snprintf(air_track.artist,sizeof air_track.artist,"%s",meta.artist);
            std::snprintf(air_track.album,sizeof air_track.album,"%s",meta.album);
            request_online_lyrics(air_track,generation,dur_ms,false,seen_lyrics_revision);
        }
        bool lyrics_replaced=false;
        pthread_mutex_lock(&g_mutex);
        if(g_remote_lyrics_generation==generation&&g_remote_lyrics_revision!=seen_lyrics_revision){
            lyrics=g_remote_lyrics;seen_lyrics_revision=g_remote_lyrics_revision;lyrics_replaced=true;
        }
        pthread_mutex_unlock(&g_mutex);
        if(!lyrics.empty()){
            if(lyrics_replaced||pos_ms+500<last_lyric_pos_ms){
                lyric_cursor=0;active_lyric.clear();
                while(lyric_cursor<lyrics.size()&&lyrics[lyric_cursor].at_ms<=pos_ms)
                    active_lyric=lyrics[lyric_cursor++].text;
                publish_lyric(lyrics,lyric_cursor,active_lyric);
            }else{
                const std::size_t before=lyric_cursor;
                while(lyric_cursor<lyrics.size()&&lyrics[lyric_cursor].at_ms<=pos_ms)
                    active_lyric=lyrics[lyric_cursor++].text;
                if(lyric_cursor!=before)publish_lyric(lyrics,lyric_cursor,active_lyric);
            }
            last_lyric_pos_ms=pos_ms;
        }

        if(sending){
            deadline+=std::uint64_t(kGrain)*1000000000ULL/kRate;
            if(mono_ns()>deadline+30000000ULL)deadline=mono_ns();
            wait_deadline(deadline);
        }else ::usleep(10000);
    }
    if(sending)(void)relay_send_control(0);
    if(started)air_stop();
    pthread_mutex_lock(&g_mutex);
    clear_stream_status();
    if(g_track_generation==generation&&!started){
        g_status.airplay=ipc::air_failed;
        g_status.playback=ipc::Playback::Error;
        std::snprintf(g_status.error,sizeof g_status.error,"AirPlay could not start. Check the network.");
    }else if(g_air_generation!=g_track_generation)g_status.airplay=ipc::air_off;
    pthread_mutex_unlock(&g_mutex);
}
