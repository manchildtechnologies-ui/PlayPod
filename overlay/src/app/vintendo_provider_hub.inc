// SPDX-License-Identifier: AGPL-3.0-or-later
// Vintendo Native UI production overlay: standalone SMB music player.
#include "card_registry.hpp"
#include "card_renderer.hpp"
#include "music_settings.hpp"
#include "playpod_intro.hpp"
#include "vintendo_music_provider.hpp"
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace oui { namespace app {
namespace {
namespace ui=vintendo::ui;
using vintendo::providers::ControlKind;
using vintendo::providers::ProviderCommand;
using vintendo::providers::ProviderCommandResult;
vintendo::providers::VintendoMusicProvider music_provider;
vintendo::providers::CardRegistry card_registry;
ui::CardWidgets widgets{};
ui::settings::Panel settings_panel{};
ui::IntroPlayer intro_player{};
vintendo::providers::ProviderCardSnapshot model{};
oui::Rect layout_bounds{};
unsigned selected=ui::SlotPlay;   // focused control
unsigned player_selected=ui::SlotPlay,transport_column=ui::SlotPlay; // restored when leaving a list
bool shown=false;
char last_toast_key[240]{};
std::uint64_t toast_until_ms=0;
std::atomic<bool> card_dirty{true};
std::atomic<std::uint8_t> audio_spectrum[24]{};
float visualizer_level[24]{};
unsigned visualizer_mode=0;
float visualizer_phase=0.0f;
constexpr ui::Palette palette{};
constexpr std::uint32_t kLeft=0x1u,kUp=0x2u,kRight=0x4u,kDown=0x8u,kSquare=0x10u,kCross=0x80u,kL1=0x400u,kR1=0x800u,kL3=0x4000u,kR3=0x8000u;

void register_music_card(){
    if(card_registry.find("vintendo-music"))return;
    (void)music_provider.register_card(card_registry,100);
    (void)card_registry.start("vintendo-music");
}
void fallback_model(){
    std::snprintf(model.provider_id,sizeof model.provider_id,"vintendo-music");
    std::snprintf(model.title,sizeof model.title,"Vintendo Music");
    std::snprintf(model.subtitle,sizeof model.subtitle,"SMB music player");
    std::snprintf(model.status,sizeof model.status,"Connecting to Vintendo Music service");
    model.control_count=0;
}

void sync_card(Builder& b){
    const bool was_browser=widgets.browser_view;
    model={};
    if(!card_registry.snapshot("vintendo-music",model))fallback_model();
    if(model.artwork.uri[0]){
        if(!widgets.artwork)widgets.artwork=b.add_image(widgets.art_image_bounds,model.artwork.uri);
        else (void)b.set_image(widgets.artwork,model.artwork.uri);
    }else if(widgets.artwork)(void)b.set_image(widgets.artwork,"");
    ui::sync_provider_card(b,model,widgets,palette);
    // Entering a list starts on its first item; returning restores the player focus.
    if(widgets.browser_view!=was_browser)selected=widgets.browser_view?1:player_selected;
    const unsigned count=ui::selectable_count(model);
    if(count&&selected>=count)selected=count-1;
    if(!widgets.browser_view)player_selected=selected;
    ui::focus_provider_control(b,model,widgets,selected,palette);
    if(!widgets.browser_view){
        if(widgets.art_zoom_open&&widgets.artwork)b.set_visible(widgets.artwork,false);
        b.set_text(widgets.spectrum_caption,ui::visualizer_mode_caption(visualizer_mode));
        const auto air_state=music_provider.client.status().airplay;
        if(widgets.airplay_icon)(void)b.set_tint(widgets.airplay_icon,
            vintendo::music::ipc::air_enabled(air_state)?palette.accent:palette.muted);
        const bool speaker=vintendo::music::relay::controller_only.load();
        const bool blocked=speaker&&vintendo::music::relay::speaker_blocked.load();
        b.set_text(widgets.row_label[0],speaker?"Volume  ·  Controller":"Volume  ·  System");
        b.set_text(widgets.format_label,speaker?"48 kHz  ·  Mono":"48 kHz  ·  Stereo");
        static constexpr const char* levels[]={"Off","Light","Medium","Strong"};
        const unsigned level=vintendo::music::relay::haptic_level.load();
        const bool failed=level&&vintendo::music::relay::haptic_unavailable.load();
        static constexpr const char* modes[]={"Off","Beats","Flow"};
        const unsigned mode=vintendo::music::relay::light_mode.load();
        const bool no_light=mode&&vintendo::music::relay::light_unavailable.load();
        char haptics[48],lights[48];
        std::snprintf(haptics,sizeof haptics,"L1 Haptics · %s",failed?"Unavailable":levels[level%4]);
        std::snprintf(lights,sizeof lights,"△ Lights · %s",no_light?"Unavailable":modes[mode%3]);
        if(blocked)widgets.guide.show(b,{"Controller speaker unavailable. Press Play to retry or × on Volume for system audio."});
        else if(selected==ui::SlotVolume)widgets.guide.show(b,{"← → volume",
            speaker?"× Play through system":"× Play through controller",haptics,lights});
        else widgets.guide.show(b,{"× select","R1 lyrics","R3 cover","○ close",haptics,lights});
    }
}

void sync_visualizer(Builder& b){
    if(widgets.browser_view||!widgets.visualizer_bars[0])return;
    visualizer_phase+=0.0045f;
    if(visualizer_phase>=1.0f)visualizer_phase-=1.0f;
    const bool symmetric=(visualizer_mode==1||visualizer_mode==4);
    const float decay=visualizer_mode==4?0.12f:0.20f;
    for(unsigned i=0;i<24;i++){
        const unsigned band=symmetric?(i<12?(11-i)*2:(i-12)*2):i;
        const float target=static_cast<float>(audio_spectrum[band<24?band:23].load(std::memory_order_relaxed));
        const float rate=target>visualizer_level[i]?0.62f:decay;
        visualizer_level[i]+=(target-visualizer_level[i])*rate;
        ui::set_spectrum_bar(b,widgets,i,visualizer_level[i]/255.0f,visualizer_mode,visualizer_phase);
    }
}

bool run(const char* id,std::uint8_t choice,bool checked,double value=0){
    ProviderCommand command{};ProviderCommandResult result{};
    std::snprintf(command.control_id,sizeof command.control_id,"%s",id);
    command.selected=choice;command.checked=checked;command.value=value;
    return card_registry.execute("vintendo-music",command,false,result);
}
void refresh(Builder& b){card_dirty.store(true,std::memory_order_release);sync_card(b);}

void sync_art_zoom(Builder& b){
    if(widgets.artwork)b.set_visible(widgets.artwork,false);
    ui::show_art_zoom(b,widgets,true,model.artwork.uri,model.title,model.subtitle,palette);
}
void close_art_zoom(Builder& b){
    ui::show_art_zoom(b,widgets,false,"","","",palette);
    refresh(b);
}
void sync_airplay_panel(Builder& b){
    const auto st=music_provider.client.status();
    const bool streaming=st.source==vintendo::music::ipc::Source::Stream&&
        st.playback==vintendo::music::ipc::Playback::Playing;
    ui::show_airplay_panel(b,widgets,true,st.airplay,streaming,palette);
}
void open_airplay_panel(Builder& b){
    sync_airplay_panel(b);
}
// Shows the QR code the music service published (see phone_remote.inc).
void open_phone_panel(Builder& b){
    char address[64]{},picture[128]{};
    if(FILE* file=std::fopen("/user/data/vintendo-native-ui/art/phone.txt","r")){
        if(std::fgets(address,sizeof address,file)&&std::fgets(picture,sizeof picture,file)){
            address[std::strcspn(address,"\r\n")]=0;picture[std::strcspn(picture,"\r\n")]=0;
        }
        std::fclose(file);
    }
    ui::show_phone_panel(b,widgets,true,address,picture,palette);
}
void sync_band_info_panel(Builder& b,bool retry=false){
    const auto status=music_provider.client.status();
    vintendo::music::ipc::BandInfo info{};
    if(std::strcmp(status.artist,widgets.bio_artist)){
        std::snprintf(widgets.bio_artist,sizeof widgets.bio_artist,"%s",status.artist);
        widgets.bio_first=widgets.bio_last=0;
    }
    if(!music_provider.client.band_info(status.artist,info,retry,widgets.bio_first)){
        info.state=vintendo::music::ipc::BandInfoState::Failed;
        std::snprintf(info.artist,sizeof info.artist,"%.79s",status.artist);
    }
    ui::show_band_info_panel(b,widgets,true,info,palette,status.artwork_path,status.album,status.title);
}
void open_band_info_panel(Builder& b){
    if(widgets.artwork)b.set_visible(widgets.artwork,false);
    sync_band_info_panel(b,true);
}

void sync_settings(Builder& b){
    vintendo::music::ipc::ShareSettings saved{};
    const bool answered=music_provider.client.share_settings(saved);
    if(answered&&!settings_panel.loaded)ui::settings::load(settings_panel,saved);
    ui::settings::render(b,settings_panel,saved,answered,palette);
}
// The artwork is added after the panel was built, so it would show through.
void open_settings(Builder& b){
    ui::settings::open(settings_panel);music_provider.client.share_watch(true);
    if(widgets.artwork)b.set_visible(widgets.artwork,false);
    // The first GetShare reply can arrive after this immediate render. Keep
    // the open panel dirty until the provider has delivered that reply.
    card_dirty.store(true,std::memory_order_release);
    sync_settings(b);
}
void close_settings(Builder& b){
    ui::settings::close(settings_panel);music_provider.client.share_watch(false);
    sync_settings(b);refresh(b);
}

// × on the focused control.
void press(Builder& b){
    if(selected>=model.control_count)return;
    const auto& c=model.controls[selected];
    if(!std::strcmp(c.id,"lyrics")){ui::flip_cover(widgets);refresh(b);return;}
    if(!std::strcmp(c.id,"phone")){open_phone_panel(b);return;}
    if(!std::strcmp(c.id,"airplay-menu")){open_airplay_panel(b);return;}
    if(!std::strcmp(c.id,"band-info")){open_band_info_panel(b);return;}
    if(!std::strcmp(c.id,"settings")||(!std::strcmp(c.id,"browse-smb")&&music_provider.client.share_off())){open_settings(b);return;}
    if(!std::strcmp(c.id,"repeat")){(void)run("repeat",static_cast<std::uint8_t>((c.selected+1)%3),false);refresh(b);return;}
    if(!std::strcmp(c.id,"shuffle")){(void)run("shuffle",0,!c.checked);refresh(b);return;}
    if(!std::strcmp(c.id,"volume")){
        auto& speaker=vintendo::music::relay::controller_only;
        vintendo::music::relay::speaker_blocked.store(false);
        speaker.store(!speaker.load());
        refresh(b);return;
    }
    if(!std::strcmp(c.id,"library-view")){(void)run("library-view",c.selected,true);refresh(b);return;}
    if(!std::strcmp(c.id,"playback")){(void)run("playback",c.selected,!c.checked);refresh(b);return;}
    (void)run(c.id,c.selected,c.kind==ControlKind::Toggle?!c.checked:c.checked);
    refresh(b);
}

// ←/→ on the focused player row: move along the transport, or adjust the row.
void player_horizontal(int direction,Builder& b){
    if(model.control_count<ui::kPlayerControls)return;
    if(selected>=ui::SlotShuffle&&selected<=ui::SlotRepeat){
        const int next=static_cast<int>(selected)+direction;
        if(next>=static_cast<int>(ui::SlotShuffle)&&next<=static_cast<int>(ui::SlotRepeat))
            selected=transport_column=static_cast<unsigned>(next);
        refresh(b);return;
    }
    if(selected==ui::SlotBandInfo||selected==ui::SlotAirPlay||selected==ui::SlotSettings||selected==ui::SlotPhone||selected==ui::SlotLyrics){
        // Left to right: Band Info, AirPlay, Settings, Phone, Lyrics.
        static constexpr unsigned header[5]{ui::SlotBandInfo,ui::SlotAirPlay,ui::SlotSettings,ui::SlotPhone,ui::SlotLyrics};
        unsigned pos=4;
        for(unsigned i=0;i<5;i++)if(header[i]==selected){pos=i;break;}
        if(direction<0&&pos>0)--pos;
        else if(direction>0&&pos<4)++pos;
        selected=header[pos];
        refresh(b);return;
    }
    const auto& c=model.controls[selected];
    if(selected==ui::SlotVolume){
        double v=c.value+5.0*direction;if(v<0)v=0;if(v>100)v=100;(void)run("volume",0,false,v);
    }else if(selected==ui::SlotRepeatRow){
        (void)run("repeat",static_cast<std::uint8_t>((c.selected+3+direction)%3),false);
    }else if(selected==ui::SlotShuffleRow){
        (void)run("shuffle",0,!c.checked);
    }else if(selected==ui::SlotViews&&c.item_count){
        (void)run("library-view",static_cast<std::uint8_t>((c.selected+c.item_count+direction)%c.item_count),false);
    }
    refresh(b);
}
// ↑/↓ in the player: header (Settings, Phone, Lyrics) -> transport -> volume -> repeat -> shuffle -> folders -> views.
void player_vertical(int direction){
    unsigned line=selected==ui::SlotLyrics||selected>=ui::SlotPhone?0:selected<=ui::SlotRepeat?1:selected-ui::SlotVolume+2;
    const int target=static_cast<int>(line)+direction;
    if(target<0||target>6)return;
    line=static_cast<unsigned>(target);
    selected=line==0?ui::SlotLyrics:line==1?transport_column:ui::SlotVolume+line-2;
}

// Lists: moving past either end pages; L1/R1 page directly.
void page(bool forward,Builder& b){
    if(forward?!model.can_page_next:!model.can_page_previous)return;
    (void)run("library-action",forward?1:0,true);
    refresh(b);
    const unsigned count=ui::selectable_count(model);
    selected=forward||count<2?1:count-1;
    refresh(b);
}
void browser_pad(std::uint32_t down,Builder& b){
    const unsigned count=ui::selectable_count(model);
    if(down&kCross){
        // Opening a folder starts on its first item; playing a track keeps the cursor.
        const bool opens=selected<model.control_count&&(!std::strcmp(model.controls[selected].id,"folder-item")||
            !std::strcmp(model.controls[selected].id,"folder-up")||!std::strcmp(model.controls[selected].icon,"ART")||
            !std::strcmp(model.controls[selected].icon,"ALB")||!std::strcmp(model.controls[selected].icon,"PLS"));
        press(b);
        if(opens&&widgets.browser_view)selected=1;
        return;
    }
    if(down&kR1){page(true,b);return;}
    if(down&kL1){page(false,b);return;}
    if(down&(kLeft|kRight)){
        int letter=-1;
        for(unsigned i=0;i<model.control_count;i++)if(!std::strcmp(model.controls[i].id,"folder-letter")){letter=static_cast<int>(i);break;}
        if(letter>=0){
            const auto& c=model.controls[letter];
            (void)run("folder-letter",static_cast<std::uint8_t>((c.selected+((down&kLeft)?26u:1u))%27u),true);
            refresh(b);
        }else page((down&kRight)!=0,b);
        return;
    }
    if(down&kDown){
        if(selected+1<count)++selected;else{page(true,b);return;}
    }else if(down&kUp){
        if(selected>1)--selected;
        else if(selected==1&&model.can_page_previous){page(false,b);return;}
        else if(selected)--selected;
    }
    refresh(b);
}
}

// Called by the authenticated PCM relay consumer on its audio thread. The
// bounded Goertzel bank reads the exact stereo frames sent to AudioOut and
// publishes only 24 small levels; the PUI thread owns all widget updates.
void on_audio_pcm(const std::int16_t* pcm,unsigned frames){
    if(!pcm||frames<256)return;
    static constexpr float coefficients[24]={
        1.999397637f,1.997590912f,1.994580913f,1.990369453f,1.984959069f,1.978353020f,
        1.970555285f,1.961570561f,1.940062506f,1.913880671f,1.865985598f,1.807978586f,
        1.715457220f,1.576692855f,1.414213562f,1.191398609f,0.899222659f,0.533425515f,
        0.098135349f,-0.390180644f,-0.942793474f,-1.414213562f,-1.715457220f,-1.883088130f};
    for(unsigned band=0;band<24;band++){
        float q1=0.0f,q2=0.0f;
        const float coefficient=coefficients[band];
        for(unsigned i=0;i<256;i++){
            const float sample=(static_cast<float>(pcm[i*2])+static_cast<float>(pcm[i*2+1]))*(1.0f/65536.0f);
            const float q0=sample+coefficient*q1-q2;q2=q1;q1=q0;
        }
        float power=q1*q1+q2*q2-coefficient*q1*q2;
        if(power<0.0f)power=0.0f;
        const float amplitude=__builtin_sqrtf(power)*(1.0f/128.0f);
        const float perceptual=__builtin_sqrtf(amplitude);
        float level=(perceptual-0.04f)*1.28f;
        if(level<0.0f)level=0.0f;if(level>1.0f)level=1.0f;
        audio_spectrum[band].store(static_cast<std::uint8_t>(level*255.0f),std::memory_order_relaxed);
    }
}

void reset(){
    card_registry.stop_all();
    while(card_registry.size())(void)card_registry.remove(card_registry.at(0)->id);
    vintendo::music::relay::intro_audio_active.store(false,std::memory_order_release);
    intro_player.release_io();intro_player=ui::IntroPlayer{};
    model={};widgets={};settings_panel={};selected=player_selected=transport_column=ui::SlotPlay;shown=false;
    last_toast_key[0]=0;toast_until_ms=0;
    for(auto& band:audio_spectrum)band.store(0,std::memory_order_relaxed);
    for(auto& level:visualizer_level)level=0.0f;
    card_dirty.store(true,std::memory_order_release);
}

bool build(Builder& b){
    register_music_card();
    b.set_open(1,0x4000u|0x8000u);
    const float w=1180,h=850,x=(b.screen_width()-w)*.5f,y=(b.screen_height()-h)*.5f;
    layout_bounds={x,y,w,h};
    if(!card_registry.snapshot("vintendo-music",model))fallback_model();
    if(!ui::build_provider_card(b,model,{x,y,w,h},widgets,palette))return false;
    if(!ui::settings::build(b,{x,y,w,h},settings_panel,palette))return false;
    sync_settings(b); // hidden
    b.set_visible(nullptr,false);
    return true;
}

void finish_intro(Builder& b,bool mark_done){
    intro_player.stop(b,mark_done);
    ui::restore_card_chrome(b,widgets);
    card_dirty.store(true,std::memory_order_release);
    sync_card(b);
}

void check_now_playing_toast(std::uint64_t now,Builder& b){
    const auto st=music_provider.client.status();
    char key[240]{};
    if(st.playback==vintendo::music::ipc::Playback::Playing&&(st.title[0]||st.track_id[0])){
        std::snprintf(key,sizeof key,"%u|%s|%s|%s",static_cast<unsigned>(st.source),st.track_id,st.title,st.artist);
    }
    if(shown){
        if(key[0])std::snprintf(last_toast_key,sizeof last_toast_key,"%s",key);
        if(widgets.toast_open)ui::show_now_playing_toast(b,widgets,false);
        return;
    }
    if(key[0]&&std::strcmp(key,last_toast_key)!=0){
        std::snprintf(last_toast_key,sizeof last_toast_key,"%s",key);
        const bool is_air=st.source==vintendo::music::ipc::Source::Stream;
        const char* badge=is_air?"NOW PLAYING  ·  AIRPLAY":"NOW PLAYING  ·  PLAYPOD";
        const char* title=st.title[0]?st.title:(is_air?"AirPlay Audio":"PlayPod");
        const char* artist=st.artist[0]?st.artist:(is_air?"AirPlay":"PlayPod");
        ui::hide_card_content(b,widgets,false);
        ui::show_now_playing_toast(b,widgets,true,badge,title,artist);
        toast_until_ms=now+4500;
        b.set_capture(false);
        b.set_visible(nullptr,true);
        return;
    }
    if(widgets.toast_open&&now>=toast_until_ms){
        ui::show_now_playing_toast(b,widgets,false);
        b.set_visible(nullptr,false);
    }
}

void on_gesture(Gesture g,Builder& b){
    shown=g==Gesture::ForcedClose?false:!shown;
    if(widgets.toast_open)ui::show_now_playing_toast(b,widgets,false);
    if(widgets.phone_open)ui::show_phone_panel(b,widgets,false,"","",palette);
    if(widgets.airplay_open)ui::show_airplay_panel(b,widgets,false,0,false,palette);
    if(widgets.art_zoom_open)ui::show_art_zoom(b,widgets,false,"","","",palette);
    if(widgets.band_info_open){vintendo::music::ipc::BandInfo empty{};ui::show_band_info_panel(b,widgets,false,empty,palette);}
    if(settings_panel.open)close_settings(b);
    if(!shown){
        if(intro_player.active)intro_player.stop(b,true);
        b.set_capture(false);b.set_visible(nullptr,false);
        return;
    }
    b.set_capture(true);b.set_visible(nullptr,true);
    if(intro_player.should_play()){
        ui::hide_card_content(b,widgets,true);
        if(intro_player.start(b,layout_bounds,overlay::now_ms())){
            widgets.guide.show(b,{"× or ○ skip intro"});
            return;
        }
    }
    ui::restore_card_chrome(b,widgets);
    card_dirty.store(true,std::memory_order_release);sync_card(b);
}
void on_text(const char*,Builder&){}
void on_chat(const char*,Builder&){}
void on_tick(std::uint64_t,Builder& b){
    const auto now=overlay::now_ms();
    check_now_playing_toast(now,b);
    if(!shown)return;
    if(intro_player.active){
        if(!intro_player.step(b,now))finish_intro(b,true);
        return;
    }
    if(widgets.band_info_open){
        if(card_dirty.exchange(false,std::memory_order_acq_rel))sync_band_info_panel(b);
        return;
    }
    if(settings_panel.open){
        if(!settings_panel.keyboard&&(card_dirty.exchange(false,std::memory_order_acq_rel)||!settings_panel.loaded))
            sync_settings(b);
        return;
    }
    if(ui::step_cover_flip(b,widgets,model.artwork.uri[0]!=0))return;
    if(card_dirty.exchange(false,std::memory_order_acq_rel)){
        sync_card(b);
        if(widgets.airplay_open)sync_airplay_panel(b);
        if(widgets.art_zoom_open)sync_art_zoom(b);
    }
    ui::step_lyric_effect(b,widgets,now,palette);
    sync_visualizer(b);
}

bool pump_io(){
    static std::uint64_t next_poll=0;
    const auto now=overlay::now_ms();
    card_registry.update_all(now);
    bool updated=music_provider.client.consume_changed();
    const int hint=music_provider.client.consume_selection_hint();
    if(hint>=0){selected=static_cast<unsigned>(hint);updated=true;}
    if(now>=next_poll){next_poll=now+250;updated=true;}
    if(updated)card_dirty.store(true,std::memory_order_release);
    return updated;
}

void shutdown(){shown=false;}

// Player: ↑/↓ rows, ←/→ along the transport or adjust the row, × select, R1 lyrics, ○ close.
// Lists:  ↑/↓ rows (paging past the ends), ←/→ letter or page, L1/R1 page, × open, ○ back.
// □ always returns to the player (from a list, or from the lyrics side).
void on_pad(std::uint32_t down,float,float,Builder& b){
    if(intro_player.active){
        if(!(down&kPadRepeat)&&(down&(kCross|kPadBack)))finish_intro(b,true);
        return;
    }
    if(settings_panel.open){
        const auto action=ui::settings::pad(settings_panel,down,(down&kPadRepeat)!=0,(down&kPadBack)!=0);
        if(action==ui::settings::Action::Close){close_settings(b);return;}
        if(action==ui::settings::Action::Save)music_provider.client.share_save(ui::settings::draft(settings_panel));
        sync_settings(b);return;
    }
    if(widgets.band_info_open){
        if(down&(kUp|kDown|kL1|kR1)){
            const unsigned step=(down&(kL1|kR1))?13:1;
            const auto old=widgets.bio_first;
            if(down&(kUp|kL1))widgets.bio_first=old>step?old-step:0;
            else widgets.bio_first=old+step<widgets.bio_last?old+step:widgets.bio_last;
            if(old!=widgets.bio_first)sync_band_info_panel(b);
            return;
        }
        if(!(down&kPadRepeat)&&(down&(kPadBack|kCross))){
            vintendo::music::ipc::BandInfo empty{};ui::show_band_info_panel(b,widgets,false,empty,palette);refresh(b);
        }
        return;
    }
    if(widgets.art_zoom_open){
        if(!(down&kPadRepeat)&&(down&(kR3|kPadBack)))close_art_zoom(b);
        return;
    }
    if(widgets.airplay_open){
        const auto state=music_provider.client.status().airplay;
        if(!(down&kPadRepeat)){
            if(state&&(down&(kCross|kSquare))){
                (void)run("airplay",0,!vintendo::music::ipc::air_enabled(state));
            }else if(down&kPadBack){
                ui::show_airplay_panel(b,widgets,false,0,false,palette);
                refresh(b);
            }
        }
        return;
    }
    if(widgets.phone_open){
        if(!(down&kPadRepeat)&&(down&(kPadBack|kCross|kSquare)))ui::show_phone_panel(b,widgets,false,"","",palette);
        return;
    }
    if(down&kPadBack){
        if(widgets.browser_view){(void)run("back",0,false);refresh(b);return;}
        if(widgets.lyrics_side&&!widgets.flipping){ui::flip_cover(widgets);return;}
        shown=false;b.set_capture(false);b.set_visible(nullptr,false);return;
    }
    if(widgets.flipping)return;
    if(!widgets.browser_view&&(down&0x20u)){ // Triangle
        if(!(down&kPadRepeat)){
            auto& mode=vintendo::music::relay::light_mode;
            vintendo::music::relay::light_unavailable.store(false);
            mode.store((mode.load()+1)%3);
            refresh(b);
        }
        return;
    }
    if(!widgets.browser_view&&(down&kL1)){
        if(!(down&kPadRepeat)){
            auto& level=vintendo::music::relay::haptic_level;
            vintendo::music::relay::haptic_unavailable.store(false);
            level.store((level.load()+1)%4);
            refresh(b);
        }
        return;
    }
    if(down&kSquare){
        if(widgets.browser_view){(void)run("now-playing",0,false);refresh(b);}
        else if(widgets.lyrics_side)ui::flip_cover(widgets);
        return;
    }
    if(!widgets.browser_view&&(down&kR3)){
        if(!(down&kPadRepeat))sync_art_zoom(b);
        return;
    }
    if(!widgets.browser_view&&(down&kL3)){
        if(!(down&kPadRepeat)){
            if(widgets.lyrics_side){
                static constexpr const char* captions[]{"LYRICS   /   L3  Glide","LYRICS   /   L3  Fade","LYRICS   /   L3  Pulse","LYRICS   /   L3  Off"};
                widgets.lyric_effect=(widgets.lyric_effect+1)%4;
                b.set_text(widgets.lyric_title,captions[widgets.lyric_effect]);
                widgets.lyric_pending=widgets.lyric_state_cache==1;
                widgets.lyric_start=0;
                ui::step_lyric_effect(b,widgets,overlay::now_ms(),palette);
                return;
            }
            visualizer_mode=(visualizer_mode+1)%ui::kVisualizerModes;
            b.set_text(widgets.spectrum_caption,ui::visualizer_mode_caption(visualizer_mode));
            sync_visualizer(b);
        }
        return;
    }
    if(!widgets.browser_view&&(down&kR1)){
        if(!(down&kPadRepeat)){ui::flip_cover(widgets);refresh(b);}
        return;
    }
    // Holding a direction may move or change volume, never toggle over and over.
    if((down&kPadRepeat)&&!widgets.browser_view&&(down&(kLeft|kRight))&&selected>=ui::SlotRepeatRow)return;
    if(widgets.browser_view){browser_pad(down,b);return;}
    if(down&kCross){if(!(down&kPadRepeat))press(b);return;}
    if(down&kLeft){player_horizontal(-1,b);return;}
    if(down&kRight){player_horizontal(1,b);return;}
    if(down&kUp){player_vertical(-1);refresh(b);return;}
    if(down&kDown){player_vertical(1);refresh(b);return;}
}
}}
