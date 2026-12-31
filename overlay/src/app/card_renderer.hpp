// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "overlay_ui.hpp"
#include "provider_sdk.hpp"
#include "vintendo_music_protocol.hpp"
#include <cstdio>
#include <cstring>
#include <initializer_list>

// Vintendo Music card, laid out like the approved mockup:
//  header   breadcrumb + Lyrics button (flips the cover to its lyrics side)
//  player   cover | title, artist · album, status pills, live spectrum, timeline
//           transport pills (shuffle, previous, play/pause, next, repeat)
//           settings list (volume, repeat, shuffle, SMB folders, library views)
//  browser  list rows with thumbnail/icon, letter rail, now-playing strip.
// Rounded shapes and icons are white PNGs (music_assets) tinted with set_tint.
// Draw order matters: every picture/panel is added first, then one transparent
// text layer, so labels are never hidden under a later background.
namespace vintendo::ui {
struct Palette {
    oui::Color background{0.030f,0.042f,0.085f,0.97f};
    oui::Color surface{0.085f,0.115f,0.200f,1.0f};
    oui::Color raised{0.060f,0.085f,0.160f,0.99f};
    oui::Color disabled_surface{0.060f,0.075f,0.120f,1.0f};
    oui::Color selected{0.070f,0.200f,0.420f,1.0f};
    oui::Color text{0.97f,0.985f,1.0f,1.0f};
    oui::Color muted{0.66f,0.74f,0.88f,1.0f};
    oui::Color faint{0.42f,0.50f,0.66f,1.0f};
    oui::Color accent{0.20f,0.62f,1.0f,1.0f};
    oui::Color glow{0.36f,0.50f,1.0f,0.95f};
    oui::Color line{0.20f,0.26f,0.42f,0.70f};
    oui::Color white{1.0f,1.0f,1.0f,1.0f};
    oui::Color clear{0.0f,0.0f,0.0f,0.0f};
};

inline constexpr const char* music_assets="/user/data/vintendo-native-ui/music/assets/";
inline constexpr unsigned kPlayerControls=15,kTransport=5,kSettings=5,kBrowserRows=7,kFlipFrames=12;
// Player control order (see VintendoMusicClient::snapshot).
enum PlayerSlot : unsigned { SlotLyrics=0,SlotShuffle,SlotPrevious,SlotPlay,SlotNext,SlotRepeat,
    SlotVolume,SlotRepeatRow,SlotShuffleRow,SlotFolders,SlotViews,SlotPhone,SlotSettings,SlotAirPlay,SlotBandInfo };

// Each shortcut gets its own label. Distribute the space between the
// rendered strings, including when a status or the focused row changes.
struct ButtonGuide {
    static constexpr unsigned capacity=6;
    static constexpr float size=18;
    void* labels[capacity]{};
    char previous[capacity][112]{};
    unsigned count=0;
    oui::Rect area{};
    bool build(oui::Builder& b,void* layer,const oui::Rect& bounds,const Palette& p){
        area={48,bounds.h-41,bounds.w-96,32};
        for(auto& label:labels){
            label=b.add_label(layer,area,"");
            if(!label)return false;
            b.set_text_style(label,size,0,p.white,1);
            b.set_text_valign(label,2);
            b.set_visible(label,false);
        }
        return true;
    }
    void show(oui::Builder& b,std::initializer_list<const char*> items){
        if(items.size()>capacity)return;
        unsigned n=0;
        bool changed=items.size()!=count;
        for(const char* item:items){
            if(std::strcmp(previous[n],item)){
                std::snprintf(previous[n],sizeof previous[n],"%s",item);
                changed=true;
            }
            ++n;
        }
        if(!changed)return;
        for(unsigned i=n;i<count;i++)b.set_visible(labels[i],false);
        count=n;
        if(!n)return;
        float widths[capacity]{},sum=0;
        for(unsigned i=0;i<n;i++){
            b.set_rect(labels[i],area);
            b.set_text(labels[i],previous[i]);
            b.set_visible(labels[i],true);
            const float measured=b.text_width(labels[i]);
            // Older shells may not expose GetTextWidth. Count UTF-8 glyphs
            // rather than bytes so arrows and button symbols occupy one slot.
            unsigned glyphs=0;
            for(unsigned char c:previous[i]){
                if(!c)break;
                if((c&0xc0)!=0x80)++glyphs;
            }
            widths[i]=(measured>0&&measured<=area.w?measured:glyphs*size*0.56f)+18;
            sum+=widths[i];
        }
        const float available=area.w-12*(n-1);
        const float scale=sum>available?available/sum:1;
        const float gap=n>1?(area.w-sum*scale)/(n-1):0;
        float x=area.x;
        for(unsigned i=0;i<n;i++){
            const float w=n==1?area.w:widths[i]*scale;
            b.set_rect(labels[i],{x,area.y,w,area.h});
            x+=w+gap;
        }
    }
};

struct CardWidgets {
    oui::Rect bounds{};
    void* glow=nullptr;void* background=nullptr;void* ring=nullptr;void* logo=nullptr;void* divider=nullptr;
    void* text_layer=nullptr;void* breadcrumb=nullptr;
    void* lyrics_bg=nullptr;void* lyrics_ring=nullptr;void* lyrics_icon=nullptr;void* lyrics_text=nullptr;
    oui::Rect lyrics_button{};
    // Phone remote, Settings, and AirPlay header buttons plus shared modal panel.
    void* phone_bg=nullptr;void* phone_ring=nullptr;void* phone_icon=nullptr;void* phone_text=nullptr;oui::Rect phone_button{};
    void* settings_bg=nullptr;void* settings_ring=nullptr;void* settings_icon=nullptr;void* settings_text=nullptr;oui::Rect settings_button{};
    void* airplay_bg=nullptr;void* airplay_ring=nullptr;void* airplay_icon=nullptr;void* airplay_text=nullptr;oui::Rect airplay_button{};
    void* band_bg=nullptr;void* band_ring=nullptr;void* band_icon=nullptr;void* band_text=nullptr;oui::Rect band_button{};
    void* modal_bg=nullptr;void* modal_ring=nullptr;void* modal_qr=nullptr;void* modal_layer=nullptr;
    void* modal_title=nullptr;void* modal_help=nullptr;void* modal_address=nullptr;void* modal_note=nullptr;void* modal_close=nullptr;void* modal_info=nullptr;void* bio_lines[13]{};
    unsigned bio_first=0,bio_last=0;
    char bio_artist[80]{};
    bool phone_open=false,airplay_open=false,art_zoom_open=false,band_info_open=false;
    // Cover card. Front: ring, frame, artwork (hub-created) or placeholder.
    void* art_ring=nullptr;void* artwork_frame=nullptr;void* artwork=nullptr;void* art_placeholder=nullptr;
    oui::Rect art_bounds{},art_image_bounds{},placeholder_bounds{};
    void* title=nullptr;void* subtitle=nullptr;
    void* status_pill=nullptr;void* status_ring=nullptr;void* status_icon=nullptr;void* status=nullptr;
    void* format_pill=nullptr;void* format_ring=nullptr;void* format_icon=nullptr;void* format_label=nullptr;
    void* spectrum_caption=nullptr;void* visualizer_bars[24]{};oui::Rect visualizer_bounds{};
    void* time_left=nullptr;void* time_right=nullptr;void* progress_track=nullptr;void* progress_fill=nullptr;
    void* progress_knob=nullptr;oui::Rect progress_bounds{};
    // Back of the cover card: lyrics.
    void* lyric_bg=nullptr;void* lyric_title=nullptr;void* lyric_previous=nullptr;void* lyric_label=nullptr;
    void* lyric_label2=nullptr;void* lyric_next=nullptr;void* lyric_footer=nullptr;oui::Rect lyric_bounds{};
    // Transport.
    void* transport_bg[kTransport]{};void* transport_ring[kTransport]{};void* transport_icon[kTransport]{};
    void* separators[2]{};oui::Rect transport_bounds[kTransport]{},transport_icon_bounds[kTransport]{};
    char transport_paths[kTransport][128]{};
    // Settings list.
    void* list_bg=nullptr;void* list_ring=nullptr;
    void* row_bg[kSettings]{};void* row_ring[kSettings]{};void* row_icon[kSettings]{};void* row_label[kSettings]{};
    void* dividers[kSettings-1]{};oui::Rect row_bounds[kSettings]{};
    void* volume_track=nullptr;void* volume_fill=nullptr;void* volume_knob=nullptr;void* volume_value=nullptr;
    oui::Rect volume_bounds{};
    void* repeat_left=nullptr;void* repeat_value=nullptr;void* repeat_right=nullptr;
    void* switch_track=nullptr;void* switch_knob=nullptr;oui::Rect switch_bounds{};
    void* folders_chevron=nullptr;void* views_value=nullptr;void* views_chevron=nullptr;
    // Browser.
    void* browser_bg[kBrowserRows]{};void* browser_ring[kBrowserRows]{};void* browser_thumb[kBrowserRows]{};
    void* browser_title[kBrowserRows]{};void* browser_detail[kBrowserRows]{};
    oui::Rect browser_bounds[kBrowserRows]{};char browser_paths[kBrowserRows][128]{};bool browser_art[kBrowserRows]{};
    oui::Rect letter_bounds{};void* letter_layer=nullptr;void* letter_rail=nullptr;void* letter_title=nullptr;void* letter_selected=nullptr;void* letter_hint=nullptr;
    void* letter_cells[27]{};
    void* now_strip=nullptr;void* now_icon=nullptr;void* now_label=nullptr;
    ButtonGuide guide{};
    // Non-debug Now Playing toast banner (top-right, shown while card is closed).
    void* toast_bg=nullptr;void* toast_ring=nullptr;void* toast_icon=nullptr;void* toast_layer=nullptr;
    void* toast_badge=nullptr;void* toast_title=nullptr;void* toast_artist=nullptr;
    bool toast_open=false;
    // State.
    unsigned lyric_effect=0;
    bool lyric_split=false,lyric_pending=false;
    float lyric_sizes[2]{30,30};
    std::uint64_t lyric_start=0,lyric_frame=0;
    char lyric_cache[3][128]{};int lyric_state_cache=-1;int letter_index=-1;
    bool lyrics_side=false,flipping=false;unsigned flip_frame=0;
    bool letter_visible=false,browser_view=false,music_card=false,laid_out=false;
};

inline void asset_path(const char* kind,const char* name,char* out,std::size_t capacity){
    std::snprintf(out,capacity,"%s%s-%s.png",music_assets,kind,name&&name[0]?name:"note");
}
inline void* add_icon(oui::Builder& b,const oui::Rect& r,const char* name,const oui::Color& tint){
    char path[128];asset_path("icon",name,path,sizeof path);
    void* image=b.add_image(r,path);if(image)(void)b.set_tint(image,tint);return image;
}
inline void* add_shape(oui::Builder& b,const oui::Rect& r,const char* name,const oui::Color& tint){
    char path[128];asset_path("shape",name,path,sizeof path);
    void* image=b.add_image(r,path);if(image)(void)b.set_tint(image,tint);return image;
}
inline const char* code_icon(const char* code){
    if(!std::strcmp(code,"FOL"))return "folder";
    if(!std::strcmp(code,"ART"))return "artist";
    if(!std::strcmp(code,"ALB"))return "album";
    if(!std::strcmp(code,"PLS"))return "playlist";
    if(!std::strcmp(code,"RFR"))return "refresh";
    return "track";
}
inline const char* browser_icon(const providers::CardControl& c){
    if(!std::strcmp(c.id,"folder-item"))return "folder";
    if(!std::strcmp(c.id,"folder-up"))return "up";
    if(!std::strcmp(c.id,"now-playing"))return "now";
    return code_icon(c.icon);
}
inline bool is_row(const providers::CardControl& c){return std::strcmp(c.id,"folder-letter")!=0;}
inline bool is_browser(const providers::ProviderCardSnapshot& model){
    return model.control_count>0&&
        (!std::strcmp(model.controls[0].id,"now-playing")||!std::strcmp(model.controls[0].id,"folder-up"));
}
// Controls the cursor can land on (the letter rail is driven by ←/→ instead).
inline unsigned selectable_count(const providers::ProviderCardSnapshot& m){
    unsigned n=0;for(unsigned i=0;i<m.control_count&&i<16;i++)if(is_row(m.controls[i]))n=i+1;return n;
}
inline oui::Rect scaled_x(const oui::Rect& r,float s){
    const float w=r.w*s<1.0f?1.0f:r.w*s;return {r.x+(r.w-w)*0.5f,r.y,w,r.h};
}
inline oui::Rect rel(const CardWidgets& w,const oui::Rect& r){return {r.x-w.bounds.x,r.y-w.bounds.y,r.w,r.h};}

inline bool build_provider_card(oui::Builder& b,const providers::ProviderCardSnapshot& model,
                                const oui::Rect& bounds,CardWidgets& out,const Palette& p={}){
    out=CardWidgets{};
    out.bounds=bounds;
    out.music_card=!std::strcmp(model.provider_id,"vintendo-music");
    const float X=bounds.x,Y=bounds.y,W=bounds.w,H=bounds.h;
    auto at=[&](float x,float y,float w,float h){return oui::Rect{X+x,Y+y,w,h};};

    // Frame: soft outer glow, rounded body, bright rim.
    out.glow=add_shape(b,{X-7,Y-7,W+14,H+14},"card-ring",{p.glow.r,p.glow.g,p.glow.b,0.30f});
    out.background=add_shape(b,bounds,"card",p.background);
    out.ring=add_shape(b,bounds,"card-ring",p.glow);
    if(!out.background)return false;
    out.logo=add_icon(b,at(22,12,40,40),"playpod",p.white);
    out.divider=b.add_panel(at(24,64,W-48,1),p.line);
    out.lyrics_button=at(W-160,14,126,42);
    out.lyrics_bg=add_shape(b,out.lyrics_button,"pill-126",p.surface);
    out.lyrics_ring=add_shape(b,out.lyrics_button,"pill-126-ring",p.accent);
    out.lyrics_icon=add_icon(b,{out.lyrics_button.x+18,out.lyrics_button.y+10,22,22},"lyrics",p.muted);
    out.phone_button=at(W-298,14,126,42);
    out.phone_bg=add_shape(b,out.phone_button,"pill-126",p.surface);
    out.phone_ring=add_shape(b,out.phone_button,"pill-126-ring",p.accent);
    out.phone_icon=add_icon(b,{out.phone_button.x+18,out.phone_button.y+10,22,22},"phone",p.muted);
    out.settings_button=at(W-436,14,126,42);
    out.settings_bg=add_shape(b,out.settings_button,"pill-126",p.surface);
    out.settings_ring=add_shape(b,out.settings_button,"pill-126-ring",p.accent);
    out.settings_icon=add_icon(b,{out.settings_button.x+16,out.settings_button.y+10,22,22},"settings",p.muted);
    out.airplay_button=at(W-574,14,126,42);
    out.airplay_bg=add_shape(b,out.airplay_button,"pill-126",p.surface);
    out.airplay_ring=add_shape(b,out.airplay_button,"pill-126-ring",p.accent);
    out.airplay_icon=add_icon(b,{out.airplay_button.x+16,out.airplay_button.y+10,22,22},"airplay",p.muted);
    out.band_button=at(W-712,14,126,42);
    out.band_bg=add_shape(b,out.band_button,"pill-126",p.surface);
    out.band_ring=add_shape(b,out.band_button,"pill-126-ring",p.accent);
    out.band_icon=add_icon(b,{out.band_button.x+14,out.band_button.y+10,22,22},"artist",p.muted);

    // Now playing.
    out.art_bounds=at(40,84,268,260);
    out.art_image_bounds={out.art_bounds.x+4,out.art_bounds.y+4,out.art_bounds.w-8,out.art_bounds.h-8};
    out.placeholder_bounds=out.art_image_bounds;
    out.artwork_frame=b.add_panel(out.art_image_bounds,p.surface);
    out.art_placeholder=add_icon(b,out.placeholder_bounds,"playpod",p.white);
    out.art_ring=add_shape(b,out.art_bounds,"art-ring",p.glow);
    out.status_pill=add_shape(b,at(338,176,340,40),"pill-340",p.raised);
    out.status_ring=add_shape(b,at(338,176,340,40),"pill-340-ring",{p.glow.r,p.glow.g,p.glow.b,0.75f});
    out.status_icon=add_icon(b,at(358,186,20,20),"play",p.accent);
    out.format_pill=add_shape(b,at(690,176,196,40),"pill-196",p.raised);
    out.format_ring=add_shape(b,at(690,176,196,40),"pill-196-ring",{p.glow.r,p.glow.g,p.glow.b,0.75f});
    out.format_icon=add_icon(b,at(708,186,20,20),"now",p.accent);
    out.visualizer_bounds=at(338,246,W-378,76);
    {
        const float gap=6.0f,bar_w=(out.visualizer_bounds.w-gap*23.0f)/24.0f;
        for(unsigned i=0;i<24;i++){
            // Cyan -> blue -> violet -> magenta, as in the mockup.
            const float t=static_cast<float>(i)/23.0f;
            const oui::Color color=t<0.5f?oui::Color{0.05f+0.15f*t,0.85f-0.9f*t,1.0f,0.96f}:
                oui::Color{0.12f+1.6f*(t-0.5f),0.40f-0.5f*(t-0.5f),1.0f-0.35f*(t-0.5f),0.96f};
            out.visualizer_bars[i]=b.add_panel({out.visualizer_bounds.x+i*(bar_w+gap),
                out.visualizer_bounds.y+out.visualizer_bounds.h-4.0f,bar_w,4.0f},color);
            if(!out.visualizer_bars[i])return false;
        }
    }
    out.progress_bounds=at(408,342,W-544,6);
    out.progress_track=b.add_panel(out.progress_bounds,{0.20f,0.25f,0.40f,1.0f});
    out.progress_fill=b.add_panel({out.progress_bounds.x,out.progress_bounds.y,0,6},p.accent);
    out.progress_knob=add_shape(b,{out.progress_bounds.x-9,out.progress_bounds.y-6,18,18},"disc",p.white);

    // Back of the cover card (lyrics): covers the cover and the track details.
    out.lyric_bounds=at(40,84,W-80,240);
    out.lyric_bg=add_shape(b,out.lyric_bounds,"panel",p.raised);

    // Transport.
    {
        const float widths[kTransport]{110,120,86,120,110},heights[kTransport]{50,54,86,54,50};
        const float gaps[kTransport]{57,48,48,57,0}; // shuffle|sep|prev, prev..play, play..next, next|sep|repeat
        float x=(W-756.0f)*0.5f;const float cy=414.0f;
        // One pill picture per size, so the round ends are never stretched.
        static const char* pills[kTransport]{"pill-110","pill-120","disc","pill-120","pill-110"};
        static const char* pill_rings[kTransport]{"pill-110-ring","pill-120-ring","disc-ring","pill-120-ring","pill-110-ring"};
        static const char* icons[kTransport]{"shuffle","prev","play","next","repeat"};
        for(unsigned i=0;i<kTransport;i++){
            out.transport_bounds[i]=at(x,cy-heights[i]*0.5f,widths[i],heights[i]);
            const bool round=i==2;
            out.transport_bg[i]=add_shape(b,out.transport_bounds[i],round?"disc":pills[i],p.surface);
            out.transport_ring[i]=add_shape(b,out.transport_bounds[i],round?"disc-ring":pill_rings[i],p.accent);
            const float size=round?36.0f:26.0f;
            out.transport_icon_bounds[i]={out.transport_bounds[i].x+(widths[i]-size)*0.5f,Y+cy-size*0.5f,size,size};
            asset_path("icon",icons[i],out.transport_paths[i],sizeof out.transport_paths[i]);
            out.transport_icon[i]=b.add_image(out.transport_icon_bounds[i],out.transport_paths[i]);
            if(!out.transport_bg[i]||!out.transport_icon[i])return false;
            if(i==0||i==3)out.separators[i==0?0:1]=b.add_panel(at(x+widths[i]+28,cy-17,1,34),p.line);
            x+=widths[i]+gaps[i];
        }
    }

    // Settings list.
    out.list_bg=add_shape(b,at(34,474,W-68,326),"panel",{0.045f,0.062f,0.120f,0.98f});
    out.list_ring=add_shape(b,at(34,474,W-68,326),"panel-ring",{p.glow.r,p.glow.g,p.glow.b,0.45f});
    {
        static const char* icons[kSettings]{"volume","repeat","shuffle","folder","library"};
        for(unsigned i=0;i<kSettings;i++){
            const oui::Rect r=at(42,482+i*63.0f,W-84,58);out.row_bounds[i]=r;
            out.row_bg[i]=add_shape(b,r,"row",p.selected);
            out.row_ring[i]=add_shape(b,r,"row-ring",p.accent);
            out.row_icon[i]=add_icon(b,{r.x+28,r.y+15,28,28},icons[i],p.text);
            if(i+1<kSettings)out.dividers[i]=b.add_panel({r.x+24,r.y+60,r.w-48,1},p.line);
            if(!out.row_bg[i])return false;
        }
        const auto& v=out.row_bounds[0];
        out.volume_bounds={v.x+340,v.y+27,v.w-500,5};
        out.volume_track=b.add_panel(out.volume_bounds,{0.20f,0.25f,0.40f,1.0f});
        out.volume_fill=b.add_panel({out.volume_bounds.x,out.volume_bounds.y,0,5},p.accent);
        out.volume_knob=add_shape(b,{out.volume_bounds.x-11,out.volume_bounds.y-9,22,22},"disc",p.white);
        const auto& rp=out.row_bounds[1];
        out.repeat_left=add_icon(b,{rp.x+rp.w-236,rp.y+17,24,24},"chevron-left",p.muted);
        out.repeat_right=add_icon(b,{rp.x+rp.w-60,rp.y+17,24,24},"chevron-right",p.muted);
        const auto& sh=out.row_bounds[2];
        out.switch_bounds={sh.x+sh.w-104,sh.y+15,62,30};
        out.switch_track=add_shape(b,out.switch_bounds,"pill-62",{0.22f,0.27f,0.42f,1.0f});
        out.switch_knob=add_shape(b,{out.switch_bounds.x+4,out.switch_bounds.y+4,22,22},"disc",p.white);
        out.folders_chevron=add_icon(b,{out.row_bounds[3].x+out.row_bounds[3].w-60,out.row_bounds[3].y+17,24,24},"chevron-right",p.muted);
        out.views_chevron=add_icon(b,{out.row_bounds[4].x+out.row_bounds[4].w-60,out.row_bounds[4].y+17,24,24},"chevron-right",p.muted);
    }

    // Browser rows (hidden in the player).
    for(unsigned i=0;i<kBrowserRows;i++){
        const oui::Rect r=at(40,84+i*80.0f,W-80,72);out.browser_bounds[i]=r;
        out.browser_bg[i]=add_shape(b,r,"row",p.surface);
        out.browser_ring[i]=add_shape(b,r,"row-ring",p.accent);
        asset_path("icon","note",out.browser_paths[i],sizeof out.browser_paths[i]);
        out.browser_thumb[i]=b.add_image({r.x+20,r.y+18,36,36},out.browser_paths[i]);
        if(!out.browser_bg[i]||!out.browser_thumb[i])return false;
    }
    const oui::Rect rail=at(W-266,84,232,196);
    out.letter_rail=b.add_panel(rail,p.surface);
    if(!out.letter_rail)return false;
    // Highlight sits between the rail and its letters; panels use card-absolute rects.
    out.letter_bounds=rail;
    out.letter_selected=b.add_panel({rail.x+12,rail.y+38,26,26},p.selected);
    out.letter_layer=b.add_panel(rail,p.clear);
    if(!out.letter_layer)return false;
    out.letter_title=b.add_label(out.letter_layer,{14,10,204,20},"JUMP TO LETTER");
    out.letter_hint=b.add_label(out.letter_layer,{14,168,204,20},"← → jump");
    if(!out.letter_title||!out.letter_selected||!out.letter_hint)return false;
    b.set_text_style(out.letter_title,12,3,p.accent);
    b.set_text_style(out.letter_hint,12,0,p.muted);
    static char alpha[26][2]{};
    const char* letters[27]{};letters[0]="#";
    for(unsigned i=0;i<26;i++){alpha[i][0]=static_cast<char>('A'+i);alpha[i][1]=0;letters[i+1]=alpha[i];}
    for(unsigned i=0;i<27;i++){
        const unsigned col=i%7,row=i/7;
        out.letter_cells[i]=b.add_label(out.letter_layer,{12.0f+col*30.0f,38.0f+row*31.0f,26,26},letters[i]);
        if(!out.letter_cells[i])return false;
        b.set_text_style(out.letter_cells[i],15,1,p.muted,1);
    }
    out.now_strip=b.add_panel(at(34,H-128,W-68,60),p.raised);
    if(!out.now_strip)return false;
    out.now_icon=add_icon(b,at(52,H-114,32,32),"now",p.accent);
    out.now_label=b.add_label(out.now_strip,{66,14,W-68-86,32},"");
    if(!out.now_label)return false;
    b.set_text_style(out.now_label,18,1,p.text);

    // Text layer: every remaining label, above all pictures.
    out.text_layer=b.add_panel(bounds,p.clear);
    if(!out.text_layer)return false;
    auto label=[&](const oui::Rect& r,float size,int weight,const oui::Color& color,int align)->void*{
        void* l=b.add_label(out.text_layer,rel(out,r),"");
        if(l)b.set_text_style(l,size,weight,color,align);return l;
    };
    out.breadcrumb=label(at(66,20,W-650,26),15,1,{0.50f,0.68f,1.0f,1.0f},0);
    // Center the icon and measured caption as one group inside each pill.
    auto header_label=[&](const oui::Rect& pill,void* icon,const char* caption,float fallback){
        auto text=label(pill,15,1,p.text,1);
        b.set_text(text,caption);
        b.set_text_valign(text,2);
        const float measured=b.text_width(text);
        const float width=(measured>0&&measured<=80?measured:fallback)+6;
        const float x=pill.x+(pill.w-22-5-width)*0.5f;
        b.set_rect(icon,{x,pill.y+(pill.h-22)*0.5f,22,22});
        // ShellUI draws the caption at the top of its box. Match the icon's
        // center using a 20 px line box for the 15 px header font.
        constexpr float lineHeight=20.0f;
        b.set_rect(text,rel(out,{x+27,pill.y+(pill.h-lineHeight)*0.5f,width,lineHeight}));
        return text;
    };
    out.lyrics_text=header_label(out.lyrics_button,out.lyrics_icon,"Lyrics",43);
    out.phone_text=header_label(out.phone_button,out.phone_icon,"Phone",47);
    out.settings_text=header_label(out.settings_button,out.settings_icon,"Settings",60);
    out.airplay_text=header_label(out.airplay_button,out.airplay_icon,"AirPlay",51);
    out.band_text=header_label(out.band_button,out.band_icon,"Info",29);
    out.title=label(at(338,82,W-378,52),36,1,p.text,0);
    out.subtitle=label(at(340,134,W-380,30),19,0,p.muted,0);
    out.status=label(at(388,182,280,28),15,1,p.text,0);
    out.format_label=label(at(736,182,144,28),15,1,p.text,0);
    out.spectrum_caption=label(at(338,224,W-378,20),12,3,p.white,2);
    out.time_left=label(at(338,332,60,24),14,1,p.muted,0);
    out.time_right=label(at(W-128,332,88,24),14,1,p.muted,2);
    out.lyric_title=label({out.lyric_bounds.x+24,out.lyric_bounds.y+16,out.lyric_bounds.w-48,20},12,3,p.white,1);
    const float lx=out.lyric_bounds.x+24,lw=out.lyric_bounds.w-48,ly=out.lyric_bounds.y;
    out.lyric_previous=label({lx,ly+50,lw,34},18,0,p.faint,1);
    out.lyric_label=label({lx,ly+96,lw,60},30,1,p.text,1);
    out.lyric_label2=label({lx,ly+138,lw,46},30,1,p.text,1);
    out.lyric_next=label({lx,ly+178,lw,34},18,0,p.muted,1);
    out.lyric_footer=label({lx,ly+212,lw,22},13,0,p.faint,1);
    for(unsigned i=0;i<kSettings;i++){
        const auto& r=out.row_bounds[i];
        out.row_label[i]=label({r.x+76,r.y+13,300,32},19,0,p.text,0);
    }
    const auto& v=out.row_bounds[0];
    out.volume_value=label({v.x+v.w-140,v.y+13,110,32},19,1,p.text,2);
    const auto& rp=out.row_bounds[1];
    out.repeat_value=label({rp.x+rp.w-210,rp.y+13,148,32},19,0,p.text,1);
    const auto& vw=out.row_bounds[4];
    out.views_value=label({vw.x+vw.w-300,vw.y+13,230,32},19,0,p.muted,2);
    for(unsigned i=0;i<kBrowserRows;i++){
        const auto& r=out.browser_bounds[i];
        out.browser_title[i]=label({r.x+88,r.y+8,r.w-120,30},20,1,p.text,0);
        out.browser_detail[i]=label({r.x+88,r.y+40,r.w-120,24},14,0,p.muted,0);
    }
    if(!out.guide.build(b,out.text_layer,bounds,p))return false;
    if(!out.breadcrumb||!out.title||!out.subtitle||!out.status||!out.lyric_label)return false;
    (void)b.set_text_valign(out.lyric_label,1);
    b.set_text(out.spectrum_caption,"SPECTRUM  ·  L3 style");
    b.set_text(out.lyric_title,"LYRICS   /   L3  Glide");
    b.set_text(out.format_label,"48 kHz  ·  Stereo");
    static const char* row_names[kSettings]{"Music Volume","Repeat","Shuffle","Browse SMB Folders","Other Library Views"};
    for(unsigned i=0;i<kSettings;i++)b.set_text(out.row_label[i],row_names[i]);
    // QR panel, above everything else.
    const oui::Rect modal=at((W-560)*0.5f,110,560,570);
    out.modal_bg=add_shape(b,modal,"modal",{0.045f,0.065f,0.130f,1.0f});
    out.modal_ring=add_shape(b,modal,"modal-ring",p.glow);
    out.modal_qr=add_icon(b,{modal.x+116,modal.y+104,328,328},"phone",p.white);
    out.modal_layer=b.add_panel(modal,p.clear);
    if(!out.modal_bg||!out.modal_qr||!out.modal_layer)return false;
    auto modal_label=[&](float y,float h,float size,int weight,const oui::Color& color)->void*{
        void* l=b.add_label(out.modal_layer,{24,y,512,h},"");if(l)b.set_text_style(l,size,weight,color,1);return l;
    };
    out.modal_title=modal_label(22,42,28,1,p.text);
    out.modal_help=modal_label(64,28,17,0,p.muted);
    out.modal_address=modal_label(446,32,20,1,p.text);
    out.modal_note=modal_label(482,26,15,0,p.muted);
    for(unsigned i=0;i<13;i++){
        auto& line=out.bio_lines[i];
        line=modal_label(102+26*i,26,17,0,p.text);
        if(!line)return false;
        b.set_text_style(line,17,0,p.text,0);
        b.set_visible(line,false);
    }
    out.modal_info=modal_label(108,320,17,0,p.text);
    if(out.modal_info)b.set_text_valign(out.modal_info,0);
    out.modal_close=modal_label(524,32,ButtonGuide::size,0,p.white);
    if(!out.modal_title||!out.modal_help||!out.modal_info)return false;
    b.set_text(out.modal_note,"Your phone must be on the same network as this PS5.");
    b.set_text(out.modal_close,"○ close");

    // Non-debug Now Playing toast banner (top-right, hidden by default).
    const float sw=b.screen_width()>600.0f?b.screen_width():1920.0f;
    const oui::Rect tr{sw-524.0f,42.0f,484.0f,114.0f};
    out.toast_bg=add_shape(b,tr,"card",{0.04f,0.06f,0.13f,0.96f});
    out.toast_ring=add_shape(b,tr,"card-ring",{0.28f,0.72f,1.0f,0.96f});
    out.toast_icon=add_icon(b,{tr.x+15.0f,tr.y+15.0f,84.0f,84.0f},"playpod",p.white);
    out.toast_layer=b.add_panel(tr,p.clear);
    if(out.toast_layer){
        out.toast_badge=b.add_label(out.toast_layer,{114,14,352,22},"");
        out.toast_title=b.add_label(out.toast_layer,{114,38,352,34},"");
        out.toast_artist=b.add_label(out.toast_layer,{114,74,352,26},"");
        if(out.toast_badge)b.set_text_style(out.toast_badge,14,1,{0.31f,0.76f,0.97f,1.0f},0);
        if(out.toast_title)b.set_text_style(out.toast_title,22,1,p.text,0);
        if(out.toast_artist)b.set_text_style(out.toast_artist,16,0,p.muted,0);
    }
    for(void* x:{out.toast_bg,out.toast_ring,out.toast_icon,out.toast_layer,out.toast_badge,out.toast_title,out.toast_artist})
        if(x)b.set_visible(x,false);

    out.laid_out=false; // the first sync applies the view
    return true;
}

inline void format_time(std::uint64_t ms,char* out,std::size_t capacity){
    const auto seconds=ms/1000;
    std::snprintf(out,capacity,"%llu:%02llu",static_cast<unsigned long long>(seconds/60),
        static_cast<unsigned long long>(seconds%60));
}
inline double slider_fraction(const providers::CardControl& c){
    if(!(c.maximum>c.minimum))return 0.0;
    const double f=(c.value-c.minimum)/(c.maximum-c.minimum);
    return f<0.0?0.0:f>1.0?1.0:f;
}
inline constexpr unsigned kVisualizerModes=5;
inline const char* visualizer_mode_caption(unsigned mode){
    switch(mode%kVisualizerModes){
        case 1: return "MIRROR WAVE  ·  L3 style";
        case 2: return "FIRE BARS  ·  L3 style";
        case 3: return "NEON WAVE  ·  L3 style";
        case 4: return "AURORA  ·  L3 style";
        default: return "SPECTRUM  ·  L3 style";
    }
}
inline oui::Color hue_rgb(float h){
    h-=static_cast<float>(static_cast<int>(h));
    if(h<0.0f)h+=1.0f;
    const float s=h*6.0f;
    const int sector=static_cast<int>(s)%6;
    const float f=s-static_cast<float>(static_cast<int>(s));
    switch(sector){
        case 0: return {1.0f,f,0.12f,0.96f};
        case 1: return {1.0f-f,1.0f,0.12f,0.96f};
        case 2: return {0.10f,1.0f,0.15f+0.85f*f,0.96f};
        case 3: return {0.10f,1.0f-0.85f*f,1.0f,0.96f};
        case 4: return {0.15f+0.85f*f,0.15f,1.0f,0.96f};
        default: return {1.0f,0.15f,1.0f-0.85f*f,0.96f};
    }
}
// One visualizer bar, level 0..1 across 5 selectable styles (L3 cycles mode).
inline void set_spectrum_bar(oui::Builder& b,const CardWidgets& w,unsigned i,float level,unsigned mode=0,float phase=0.0f){
    if(i>=24||!w.visualizer_bars[i])return;
    const float lv=level<0.0f?0.0f:level>1.0f?1.0f:level;
    const auto& r=w.visualizer_bounds;const float gap=6.0f,bar_w=(r.w-gap*23.0f)/24.0f;
    const float x=r.x+i*(bar_w+gap);
    const float t=static_cast<float>(i)/23.0f;
    const float dist=static_cast<float>(i<12?11-i:i-12)/11.0f;
    const unsigned m=mode%kVisualizerModes;
    oui::Rect rect{};
    oui::Color color{};
    if(m==0){
        const float h=4.0f+(r.h-4.0f)*lv;
        rect={x,r.y+r.h-h,bar_w,h};
        color=t<0.5f?oui::Color{0.05f+0.15f*t,0.85f-0.9f*t,1.0f,0.96f}:
            oui::Color{0.12f+1.6f*(t-0.5f),0.40f-0.5f*(t-0.5f),1.0f-0.35f*(t-0.5f),0.96f};
    }else if(m==1){
        // Mirror Wave: expands symmetrically up & down from vertical center.
        const float h=6.0f+(r.h-6.0f)*lv;
        rect={x,r.y+(r.h-h)*0.5f,bar_w,h};
        color={0.08f+0.88f*dist,0.92f-0.68f*dist,0.95f-0.10f*dist,0.96f};
    }else if(m==2){
        // Fire Bars: color heats up dynamically with amplitude.
        const float boosted=lv*1.15f>1.0f?1.0f:lv*1.15f;
        const float h=4.0f+(r.h-4.0f)*boosted;
        rect={x,r.y+r.h-h,bar_w,h};
        color={0.95f+0.05f*boosted,0.14f+0.78f*boosted,0.04f+0.45f*boosted*boosted,0.96f};
    }else if(m==3){
        // Neon Wave: floating glowing pills riding the live contour.
        const float pill_h=12.0f+10.0f*lv;
        const float travel=r.h-pill_h;
        rect={x,r.y+travel*(1.0f-lv),bar_w,pill_h};
        color=hue_rgb(t*0.75f+phase);
    }else{
        // Aurora: bass-centered horizon with shifting emerald/cyan/violet glow.
        const float h=5.0f+(r.h-5.0f)*lv;
        rect={x,r.y+r.h-h,bar_w,h};
        color=hue_rgb(0.36f+0.34f*dist+phase*0.4f);
    }
    (void)b.set_rect(w.visualizer_bars[i],rect);
    (void)b.set_color(w.visualizer_bars[i],color);
}

inline void reset_standard_modal(oui::Builder& b,const CardWidgets& w,const Palette& p){
    const oui::Rect modal{w.bounds.x+(w.bounds.w-560.0f)*0.5f,w.bounds.y+110.0f,560.0f,570.0f};
    b.set_rect(w.modal_bg,modal);
    b.set_rect(w.modal_ring,modal);
    b.set_rect(w.modal_layer,modal);
    b.set_rect(w.modal_qr,{modal.x+116.0f,modal.y+104.0f,328.0f,328.0f});
    (void)b.set_tint(w.modal_qr,p.white);
    b.set_rect(w.modal_title,{24,22,512,42});
    b.set_text_style(w.modal_title,28,1,p.text,1);
    b.set_rect(w.modal_help,{24,64,512,28});
    b.set_text_style(w.modal_help,17,0,p.muted,1);
    b.set_rect(w.modal_note,{24,482,512,26});
    b.set_rect(w.modal_close,{24,524,512,32});
    b.set_rect(w.modal_info,{24,108,512,320});
    b.set_text_style(w.modal_info,17,0,p.text,0);
}

// The phone QR panel. `address` and `picture` come from the music service;
// empty means it has not published them (no network, or not running).
inline void show_phone_panel(oui::Builder& b,CardWidgets& w,bool open,const char* address="",const char* picture="",const Palette& p={}){
    w.phone_open=open;
    if(open){w.airplay_open=false;w.art_zoom_open=false;}
    const bool ready=open&&address[0]&&picture[0];
    for(void* x:{w.modal_bg,w.modal_ring,w.modal_layer,w.modal_title,w.modal_help,w.modal_close})b.set_visible(x,open);
    b.set_visible(w.modal_info,false);
    for(void* x:{w.modal_address,w.modal_note})b.set_visible(x,ready);
    const bool shown=ready&&b.set_image(w.modal_qr,picture);
    b.set_visible(w.modal_qr,shown);
    if(!open)return;
    reset_standard_modal(b,w,p);
    b.set_rect(w.modal_address,{24,446,512,32});
    b.set_text_style(w.modal_address,20,1,p.text,1);
    b.set_text(w.modal_title,ready?"Control from your phone":"Phone control isn't ready");
    b.set_text(w.modal_help,ready?"Scan with your phone's camera":"Check that this PS5 is connected to your network");
    b.set_text(w.modal_address,address);
    b.set_text(w.modal_note,"Your phone must be on the same network as this PS5.");
    b.set_text(w.modal_close,"○ close");
}

// Dedicated AirPlay receiver panel (opened from the header button left of Settings).
inline void show_airplay_panel(oui::Builder& b,CardWidgets& w,bool open,std::uint16_t state=0,bool streaming=false,const Palette& p={}){
    namespace ipc=vintendo::music::ipc;
    w.airplay_open=open;
    if(open){w.phone_open=false;w.art_zoom_open=false;}
    for(void* x:{w.modal_bg,w.modal_ring,w.modal_layer,w.modal_title,w.modal_help,w.modal_address,w.modal_note,w.modal_close})
        b.set_visible(x,open);
    b.set_visible(w.modal_info,false);
    b.set_visible(w.modal_qr,false);
    if(!open)return;
    reset_standard_modal(b,w,p);
    b.set_text(w.modal_title,"AirPlay Audio");
    b.set_text(w.modal_note,"Your phone must be on the same network as this PS5.");
    char center[64]{};
    const char* help="Stream music from your iPhone or iPad to PlayPod";
    const char* guide="× start AirPlay       ○ close";
    float center_size=34.0f;
    oui::Color center_color=p.text;
    if(!state){
        help="AirPlay is not available in this player build";
        std::snprintf(center,sizeof center,"Unavailable");
        center_color=p.muted;
        guide="○ close";
    }else if(state>=ipc::air_pin_base){
        help="Enter this 4-digit code on your phone to pair";
        std::snprintf(center,sizeof center,"PIN   %04u",unsigned(state-ipc::air_pin_base));
        center_size=54.0f;
        center_color=p.accent;
        guide="× stop AirPlay       ○ close";
    }else if(state==ipc::air_starting){
        help="Starting built-in AirPlay receiver…";
        std::snprintf(center,sizeof center,"Starting…");
        guide="× cancel       ○ close";
    }else if(state==ipc::air_ready){
        help=streaming?"Connected — streaming audio to PlayPod":"Choose PlayPod in your phone's AirPlay audio list";
        std::snprintf(center,sizeof center,streaming?"Streaming Live":"Ready  ·  PlayPod");
        center_color=streaming?p.accent:p.text;
        guide="× stop AirPlay       ○ close";
    }else if(state==ipc::air_failed){
        help="AirPlay could not start on the network";
        std::snprintf(center,sizeof center,"Failed to start");
        guide="× retry       ○ close";
    }else{
        std::snprintf(center,sizeof center,"AirPlay is off");
        center_color=p.muted;
    }
    b.set_rect(w.modal_address,{24,224,512,96});
    b.set_text_style(w.modal_address,center_size,1,center_color,1);
    b.set_text(w.modal_help,help);
    b.set_text(w.modal_address,center);
    b.set_text(w.modal_close,guide);
}

// Big centered cover art focus modal (toggled with R3).
inline void show_art_zoom(oui::Builder& b,CardWidgets& w,bool open,const char* uri="",const char* title="",const char* subtitle="",const Palette& p={}){
    w.art_zoom_open=open;
    if(open){w.phone_open=false;w.airplay_open=false;}
    for(void* x:{w.modal_bg,w.modal_ring,w.modal_layer,w.modal_title,w.modal_help,w.modal_close})b.set_visible(x,open);
    b.set_visible(w.modal_info,false);
    b.set_visible(w.modal_address,false);
    b.set_visible(w.modal_note,false);
    if(!open){
        b.set_visible(w.modal_qr,false);
        reset_standard_modal(b,w,p);
        return;
    }
    const oui::Rect zoom{w.bounds.x+(w.bounds.w-680.0f)*0.5f,w.bounds.y+57.0f,680.0f,736.0f};
    b.set_rect(w.modal_bg,zoom);
    b.set_rect(w.modal_ring,zoom);
    b.set_rect(w.modal_layer,zoom);
    b.set_rect(w.modal_qr,{zoom.x+60.0f,zoom.y+28.0f,560.0f,560.0f});
    char fallback[128]{};
    const bool has_art=uri&&uri[0];
    if(!has_art)asset_path("icon","playpod",fallback,sizeof fallback);
    const bool shown=b.set_image(w.modal_qr,has_art?uri:fallback);
    (void)b.set_tint(w.modal_qr,p.white);
    b.set_visible(w.modal_qr,shown);
    b.set_rect(w.modal_title,{32,600,616,38});
    b.set_text_style(w.modal_title,24,1,p.text,1);
    b.set_rect(w.modal_help,{32,640,616,28});
    b.set_text_style(w.modal_help,17,0,p.muted,1);
    b.set_rect(w.modal_close,{32,684,616,32});
    b.set_text(w.modal_title,title&&title[0]?title:"Play Pod");
    b.set_text(w.modal_help,subtitle?subtitle:"");
    b.set_text(w.modal_close,"R3 close       ○ back");
}

inline void show_band_info_panel(oui::Builder& b,CardWidgets& w,bool open,
                                 const music::ipc::BandInfo& info,const Palette& p={},const char* cover="",const char* album="",const char* track=""){
    if(!open||!w.band_info_open){w.bio_first=w.bio_last=0;}
    w.band_info_open=open;
    for(auto line:w.bio_lines)b.set_visible(line,false);
    for(void* x:{w.modal_bg,w.modal_ring,w.modal_layer,w.modal_title,w.modal_help,w.modal_note,w.modal_close,w.modal_address})
        b.set_visible(x,open);
    b.set_visible(w.modal_info,false);
    if(!open){
        b.set_visible(w.modal_qr,false);
        reset_standard_modal(b,w,p);
        return;
    }
    const oui::Rect box{w.bounds.x+60,w.bounds.y+115,1060,620};
    for(auto x:{w.modal_bg,w.modal_ring,w.modal_layer})b.set_rect(x,box);
    b.set_rect(w.modal_qr,{box.x+42,box.y+72,342,342});
    const bool portrait=info.portrait[0]&&b.set_image(w.modal_qr,info.portrait);
    if(!portrait&&!(cover[0]&&b.set_image(w.modal_qr,cover))){
        char icon[128];asset_path("icon","playpod",icon,sizeof icon);
        b.set_image(w.modal_qr,icon);
    }
    b.set_tint(w.modal_qr,p.white);
    b.set_visible(w.modal_qr,true);
    b.set_rect(w.modal_title,{424,70,600,54});
    b.set_text_style(w.modal_title,32,1,p.text,0);
    b.set_text(w.modal_title,info.artist[0]?info.artist:"Info");
    b.set_rect(w.modal_help,{424,37,594,28});
    b.set_text_style(w.modal_help,16,1,p.accent,0);
    b.set_text(w.modal_help,"ABOUT THE ARTIST");
    b.set_rect(w.modal_address,{36,436,354,34});
    b.set_text_style(w.modal_address,19,1,p.text,1);
    b.set_text(w.modal_address,track);
    b.set_rect(w.modal_note,{32,474,362,32});
    b.set_text(w.modal_note,album);
    b.set_rect(w.modal_close,{32,554,996,36});
    b.set_text(w.modal_close,"\u25cb close");
    using State=music::ipc::BandInfoState;
    if(info.state==State::Ready){
        w.bio_first=info.first;
        w.bio_last=info.total>13?info.total-13:0;
        for(unsigned i=0;i<13&&info.first+i<info.total;i++){
            auto line=w.bio_lines[i];
            b.set_rect(line,{424,142+29.0f*i,598,28});
            b.set_text_style(line,19,0,p.text,0);
            b.set_text(line,info.lines[i]);
            b.set_visible(line,true);
        }
        if(w.bio_last){
            char guide[180];
            std::snprintf(guide,sizeof guide,"\u2191 \u2193 scroll     L1 R1 page     %u-%u / %u     \u25cb close",
                info.first+1,info.first+13,info.total);
            b.set_text(w.modal_close,guide);
        }
        return;
    }
    const char* start=
        info.state==State::Loading?"Looking up this artist...":
        info.state==State::Empty?"Play a track with an artist name to see a profile.":
        info.state==State::NotFound?"No artist profile found.":"Could not load this profile. Reopen Info to retry.";
    for(unsigned i=0;i<13&&*start;i++){
        unsigned n=0,space=0;
        while(start[n]&&n<55){
            if(start[n]==' ')space=n;
            ++n;
        }
        if(start[n]&&space)n=space;
        while(n&&(static_cast<unsigned char>(start[n])&192)==128)--n;
        if(!n)break;
        char row[64]{};
        std::memcpy(row,start,n);
        start+=n;
        while(*start==' ')++start;
        if(i==12&&*start)std::memcpy(row+n,"...",4);
        b.set_rect(w.bio_lines[i],{424,142+29.0f*i,598,28});
        b.set_text_style(w.bio_lines[i],19,0,p.text,0);
        b.set_text(w.bio_lines[i],row);
        b.set_visible(w.bio_lines[i],true);
    }
}

// Widgets that belong to the player only / browser only.
template<class F> void for_player_widgets(CardWidgets& w,F f){
    for(void* x:{w.lyrics_bg,w.lyrics_icon,w.lyrics_text,w.phone_bg,w.phone_icon,w.phone_text,w.settings_bg,w.settings_icon,w.settings_text,w.airplay_bg,w.airplay_icon,w.airplay_text,w.band_bg,w.band_icon,w.band_text,w.status_pill,w.status_ring,w.status_icon,w.status,
                 w.format_pill,w.format_ring,w.format_icon,w.format_label,w.spectrum_caption,w.title,w.subtitle,
                 w.list_bg,w.list_ring,w.volume_track,w.volume_fill,w.volume_knob,w.volume_value,w.repeat_left,
                 w.repeat_value,w.repeat_right,w.switch_track,w.switch_knob,w.folders_chevron,w.views_value,
                 w.views_chevron,w.separators[0],w.separators[1]})f(x);
    for(void* x:w.visualizer_bars)f(x);
    for(unsigned i=0;i<kTransport;i++){f(w.transport_bg[i]);f(w.transport_icon[i]);}
    for(unsigned i=0;i<kSettings;i++){f(w.row_icon[i]);f(w.row_label[i]);}
    for(void* x:w.dividers)f(x);
}
template<class F> void for_browser_widgets(CardWidgets& w,F f){
    for(void* x:{w.now_strip,w.now_icon,w.now_label})f(x);
}

inline void hide_card_content(oui::Builder& b,CardWidgets& w,bool keep_frame){
    for_player_widgets(w,[&](void* x){if(x)b.set_visible(x,false);});
    for_browser_widgets(w,[&](void* x){if(x)b.set_visible(x,false);});
    for(unsigned i=0;i<kBrowserRows;i++)
        for(void* x:{w.browser_bg[i],w.browser_ring[i],w.browser_thumb[i],w.browser_title[i],w.browser_detail[i]})
            if(x)b.set_visible(x,false);
    for(unsigned i=0;i<kTransport;i++)if(w.transport_ring[i])b.set_visible(w.transport_ring[i],false);
    for(unsigned i=0;i<kSettings;i++){
        if(w.row_bg[i])b.set_visible(w.row_bg[i],false);
        if(w.row_ring[i])b.set_visible(w.row_ring[i],false);
    }
    for(void* x:{w.art_ring,w.artwork_frame,w.artwork,w.art_placeholder,w.lyric_bg,w.lyric_title,w.lyric_previous,
                 w.lyric_label,w.lyric_label2,w.lyric_next,w.lyric_footer,w.progress_track,w.progress_fill,
                 w.progress_knob,w.time_left,w.time_right,w.lyrics_ring,w.phone_ring,w.settings_ring,w.airplay_ring,w.band_ring,
                 w.letter_rail,w.letter_layer,w.letter_selected,w.modal_bg,w.modal_ring,w.modal_qr,w.modal_layer,
                 w.modal_title,w.modal_help,w.modal_address,w.modal_note,w.modal_close,w.modal_info,w.logo,w.divider,w.breadcrumb})
        if(x)b.set_visible(x,false);
    for(void* l:w.guide.labels)if(l)b.set_visible(l,false);
    for(void* x:{w.glow,w.background,w.ring})if(x)b.set_visible(x,keep_frame);
    if(w.text_layer)b.set_visible(w.text_layer,keep_frame);
    w.laid_out=false;
}

inline void restore_card_chrome(oui::Builder& b,CardWidgets& w){
    for(void* x:{w.glow,w.background,w.ring,w.logo,w.divider,w.text_layer,w.breadcrumb})if(x)b.set_visible(x,true);
    w.laid_out=false;
}

inline void show_now_playing_toast(oui::Builder& b,CardWidgets& w,bool open,
                                   const char* badge="",const char* title="",const char* artist=""){
    w.toast_open=open;
    if(open){
        if(w.toast_badge)b.set_text(w.toast_badge,badge&&badge[0]?badge:"NOW PLAYING  ·  PLAYPOD");
        if(w.toast_title)b.set_text(w.toast_title,title&&title[0]?title:"PlayPod");
        if(w.toast_artist)b.set_text(w.toast_artist,artist?artist:"");
    }
    for(void* x:{w.toast_bg,w.toast_ring,w.toast_icon,w.toast_layer,w.toast_badge,w.toast_title,w.toast_artist})
        if(x)b.set_visible(x,open);
}

// Cover card faces at full size (no flip running).
inline void show_cover_faces(oui::Builder& b,CardWidgets& w,bool player,bool has_art){
    const bool back=player&&w.lyrics_side,front=player&&!w.lyrics_side;
    b.set_rect(w.art_ring,w.art_bounds);b.set_visible(w.art_ring,front);
    b.set_rect(w.artwork_frame,w.art_image_bounds);b.set_visible(w.artwork_frame,front);
    if(w.artwork){b.set_rect(w.artwork,w.art_image_bounds);b.set_visible(w.artwork,front&&has_art);}
    if(w.art_placeholder){b.set_rect(w.art_placeholder,w.placeholder_bounds);b.set_visible(w.art_placeholder,front&&!has_art);}
    b.set_rect(w.lyric_bg,w.lyric_bounds);b.set_visible(w.lyric_bg,back);
    for(void* l:{w.lyric_title,w.lyric_previous,w.lyric_label,w.lyric_label2,w.lyric_next,w.lyric_footer})b.set_visible(l,back);
    // Track details sit under the lyrics side; hide their text there.
    for(void* l:{w.title,w.subtitle,w.status,w.format_label,w.spectrum_caption})b.set_visible(l,front);
}
inline void flip_cover(CardWidgets& w){
    if(w.flipping||w.browser_view)return;
    w.lyrics_side=!w.lyrics_side;w.flipping=true;w.flip_frame=0;
}
// One animation step per frame; returns true while turning. First half: the
// side being left narrows to an edge. Second half: the new side opens.
inline bool step_cover_flip(oui::Builder& b,CardWidgets& w,bool has_art){
    if(!w.flipping)return false;
    const float t=static_cast<float>(++w.flip_frame)/static_cast<float>(kFlipFrames);
    if(t>=1.0f){w.flipping=false;show_cover_faces(b,w,!w.browser_view,has_art);return false;}
    const bool first_half=t<0.5f;
    const float s=first_half?1.0f-2.0f*t:2.0f*t-1.0f;
    const bool back=first_half?!w.lyrics_side:w.lyrics_side;
    for(void* l:{w.lyric_title,w.lyric_previous,w.lyric_label,w.lyric_label2,w.lyric_next,w.lyric_footer,
                 w.title,w.subtitle,w.status,w.format_label,w.spectrum_caption})b.set_visible(l,false);
    b.set_visible(w.lyric_bg,back);
    b.set_visible(w.art_ring,!back);b.set_visible(w.artwork_frame,!back);
    if(w.artwork)b.set_visible(w.artwork,!back&&has_art);
    if(w.art_placeholder)b.set_visible(w.art_placeholder,!back&&!has_art);
    if(back)b.set_rect(w.lyric_bg,scaled_x(w.lyric_bounds,s));
    else{
        b.set_rect(w.art_ring,scaled_x(w.art_bounds,s));b.set_rect(w.artwork_frame,scaled_x(w.art_image_bounds,s));
        if(w.artwork)b.set_rect(w.artwork,scaled_x(w.art_image_bounds,s));
        if(w.art_placeholder)b.set_rect(w.art_placeholder,scaled_x(w.placeholder_bounds,s));
    }
    return true;
}

// Sets a centered label, shrinking the text until it fits `avail` pixels.
inline float fit_line(oui::Builder& b,void* label,const char* text,float size,float minimum,int weight,
                     const oui::Color& color,float avail){
    b.set_text(label,text);b.set_text_style(label,size,weight,color,1);
    if(!text[0])return size;
    const float width=b.text_width(label);
    if(width>avail&&width>0){float fitted=size*avail/width*0.97f;if(fitted<minimum)fitted=minimum;
        b.set_text_style(label,fitted,weight,color,1);return fitted;}
    return size;
}
inline void step_lyric_effect(oui::Builder& b,CardWidgets& w,std::uint64_t now,const Palette& p){
    if(!w.lyric_pending&&!w.lyric_start)return;
    if(w.lyric_pending){w.lyric_pending=false;w.lyric_start=now;w.lyric_frame=0;}
    const auto elapsed=now-w.lyric_start;
    const bool done=elapsed>=300||w.lyric_effect==3||!w.lyrics_side||w.browser_view;
    if(!done&&w.lyric_frame&&now-w.lyric_frame<24)return;
    w.lyric_frame=now;
    const float left=done?0.f:1.f-static_cast<float>(elapsed)/300.f;
    const float ease=left*left;
    const float dy=w.lyric_effect==0?12.f*ease:0.f;
    auto ink=p.text;
    if(w.lyric_effect==2){
        ink.r+=(p.accent.r-ink.r)*ease;
        ink.g+=(p.accent.g-ink.g)*ease;
    }else ink.a=1.f-0.65f*ease;
    const auto r=rel(w,w.lyric_bounds);
    for(unsigned i=0;i<(w.lyric_split?2u:1u);++i){
        auto label=i?w.lyric_label2:w.lyric_label;
        const float top=w.lyric_split?(i?132.f:88.f):96.f;
        b.set_rect(label,{r.x+24,r.y+top+dy,r.w-48,w.lyric_split?46.f:60.f});
        const float size=w.lyric_sizes[i]*(w.lyric_effect==2?1.f-0.09f*ease:1.f);
        b.set_text_style(label,size,1,ink,1);
    }
    if(done)w.lyric_start=0;
}
// The current lyric: one line if it fits, else two lines split at the space
// nearest the middle.
inline void fit_current_lyric(oui::Builder& b,CardWidgets& w,const char* line,const Palette& p){
    const float avail=w.lyric_bounds.w-48,x=w.lyric_bounds.x+24-w.bounds.x,y=w.lyric_bounds.y-w.bounds.y;
    w.lyric_split=false;w.lyric_sizes[0]=30;
    b.set_text(w.lyric_label,line);b.set_text_style(w.lyric_label,30,1,p.text,1);
    const float width=line[0]?b.text_width(w.lyric_label):0;
    if(width<=avail){b.set_text(w.lyric_label2,"");b.set_rect(w.lyric_label,{x,y+96,avail,60});return;}
    const std::size_t n=std::strlen(line);std::size_t best=n;
    auto distance=[&](std::size_t i){return i>n/2?i-n/2:n/2-i;};
    for(std::size_t i=1;i+1<n;i++)if(line[i]==' '&&(best==n||distance(i)<distance(best)))best=i;
    if(best==n){b.set_text(w.lyric_label2,"");b.set_rect(w.lyric_label,{x,y+96,avail,60});
        w.lyric_sizes[0]=fit_line(b,w.lyric_label,line,30,16,1,p.text,avail);return;}
    char first[128]{};std::snprintf(first,sizeof first,"%.*s",static_cast<int>(best),line);
    b.set_rect(w.lyric_label,{x,y+88,avail,46});b.set_rect(w.lyric_label2,{x,y+132,avail,46});
    w.lyric_split=true;
    w.lyric_sizes[0]=fit_line(b,w.lyric_label,first,28,16,1,p.text,avail);
    w.lyric_sizes[1]=fit_line(b,w.lyric_label2,line+best+1,28,16,1,p.text,avail);
}

inline void sync_player(oui::Builder& b,const providers::ProviderCardSnapshot& m,CardWidgets& w,const Palette& p){
    const auto& c=m.controls;
    b.set_text(w.title,m.title);b.set_text(w.subtitle,m.subtitle);b.set_text(w.status,m.status);
    const bool playing=m.control_count>SlotPlay&&c[SlotPlay].checked;
    char path[128];
    asset_path("icon",playing?"play":"pause",path,sizeof path);(void)b.set_image(w.status_icon,path);
    // Transport icons and states.
    asset_path("icon",playing?"pause":"play",path,sizeof path);
    if(std::strcmp(path,w.transport_paths[2])&&b.set_image(w.transport_icon[2],path))
        std::snprintf(w.transport_paths[2],sizeof w.transport_paths[2],"%s",path);
    // Timeline.
    if(m.duration_ms){
        const double f=m.position_ms>=m.duration_ms?1.0:double(m.position_ms)/double(m.duration_ms);
        const auto& r=w.progress_bounds;const float fill=static_cast<float>(r.w*f);
        b.set_rect(w.progress_fill,{r.x,r.y,fill,r.h});b.set_rect(w.progress_knob,{r.x+fill-9,r.y-6,18,18});
        char a[24],t[24];format_time(m.position_ms,a,sizeof a);format_time(m.duration_ms,t,sizeof t);
        b.set_text(w.time_left,a);b.set_text(w.time_right,t);
    }else{b.set_text(w.time_left,"0:00");b.set_text(w.time_right,"0:00");
        b.set_rect(w.progress_fill,{w.progress_bounds.x,w.progress_bounds.y,0,w.progress_bounds.h});
        b.set_rect(w.progress_knob,{w.progress_bounds.x-9,w.progress_bounds.y-6,18,18});}
    for(void* x:{w.progress_track,w.progress_fill,w.progress_knob,w.time_left,w.time_right})b.set_visible(x,true);
    if(m.control_count<kPlayerControls)return;
    // Volume.
    const float vf=static_cast<float>(slider_fraction(c[SlotVolume]));
    const auto& v=w.volume_bounds;
    b.set_rect(w.volume_fill,{v.x,v.y,v.w*vf,v.h});b.set_rect(w.volume_knob,{v.x+v.w*vf-11,v.y-9,22,22});
    b.set_text(w.volume_value,c[SlotVolume].value_text);
    // Repeat / shuffle / views.
    const auto& rp=c[SlotRepeatRow];
    b.set_text(w.repeat_value,rp.selected<rp.item_count?rp.items[rp.selected]:"Off");
    const bool shuffle=c[SlotShuffleRow].checked;
    (void)b.set_tint(w.switch_track,shuffle?p.accent:oui::Color{0.22f,0.27f,0.42f,1.0f});
    b.set_rect(w.switch_knob,{w.switch_bounds.x+(shuffle?36.0f:4.0f),w.switch_bounds.y+4,22,22});
    const auto& views=c[SlotViews];
    b.set_text(w.views_value,views.selected<views.item_count?views.items[views.selected]:"");
}

inline void sync_browser(oui::Builder& b,const providers::ProviderCardSnapshot& m,CardWidgets& w,const Palette& p,bool narrow){
    for(unsigned i=0;i<kBrowserRows;i++){
        const bool present=i<m.control_count&&is_row(m.controls[i]);
        const auto& c=m.controls[i];
        auto r=w.browser_bounds[i];if(narrow)r.w-=250;
        for(void* x:{w.browser_bg[i],w.browser_thumb[i],w.browser_title[i],w.browser_detail[i]})b.set_visible(x,present);
        if(!present){b.set_visible(w.browser_ring[i],false);continue;}
        b.set_rect(w.browser_bg[i],r);b.set_rect(w.browser_ring[i],r);
        b.set_rect(w.browser_title[i],rel(w,{r.x+88,r.y+8,r.w-120,30}));
        b.set_rect(w.browser_detail[i],rel(w,{r.x+88,r.y+40,r.w-120,24}));
        b.set_text(w.browser_title[i],!std::strcmp(c.id,"now-playing")?"Back to player":c.label);
        char detail[96]{};
        if(c.value_text[0])std::snprintf(detail,sizeof detail,"%s",c.value_text);
        b.set_text(w.browser_detail[i],detail);
        const bool art=m.row_art[i][0]!=0;
        char path[128];
        if(art)std::snprintf(path,sizeof path,"%s",m.row_art[i]);else asset_path("icon",browser_icon(c),path,sizeof path);
        if(std::strcmp(path,w.browser_paths[i])&&b.set_image(w.browser_thumb[i],path))
            std::snprintf(w.browser_paths[i],sizeof w.browser_paths[i],"%s",path);
        w.browser_art[i]=art;
        b.set_rect(w.browser_thumb[i],art?oui::Rect{r.x+8,r.y+6,60,60}:oui::Rect{r.x+20,r.y+18,36,36});
        if(art)(void)b.set_tint(w.browser_thumb[i],p.white);
    }
    if(w.now_label){
        char now[200]{};
        if(m.duration_ms)std::snprintf(now,sizeof now,"%.60s   ·   %.110s",m.title,m.lyric_line[0]?m.lyric_line:m.subtitle);
        else std::snprintf(now,sizeof now,"Nothing playing   ·   pick a track to start");
        b.set_text(w.now_label,now);
    }
}

inline void sync_provider_card(oui::Builder& b,const providers::ProviderCardSnapshot& model,
                               CardWidgets& w,const Palette& p={}){
    int letter_control=-1;
    for(unsigned i=0;i<model.control_count&&i<16;i++)
        if(!std::strcmp(model.controls[i].id,"folder-letter")){letter_control=static_cast<int>(i);break;}
    const bool show_letters=letter_control>=0;
    const bool browser=is_browser(model);
    const bool has_art=model.artwork.uri[0]!=0;
    if(w.letter_visible!=show_letters||w.browser_view!=browser||!w.laid_out){
        if(!w.laid_out)show_phone_panel(b,w,false);
        w.letter_visible=show_letters;w.browser_view=browser;w.laid_out=true;
        if(browser)w.flipping=false;
        for_player_widgets(w,[&](void* x){if(x)b.set_visible(x,!browser);});
        for_browser_widgets(w,[&](void* x){if(x)b.set_visible(x,browser);});
        for(unsigned i=0;i<kBrowserRows;i++)if(browser)b.set_visible(w.browser_ring[i],false);
        else for(void* x:{w.browser_bg[i],w.browser_ring[i],w.browser_thumb[i],w.browser_title[i],w.browser_detail[i]})b.set_visible(x,false);
        if(!browser)for(void* x:{w.progress_track,w.progress_fill,w.progress_knob,w.time_left,w.time_right})b.set_visible(x,true);
        else for(void* x:{w.progress_track,w.progress_fill,w.progress_knob,w.time_left,w.time_right,w.lyrics_ring,w.phone_ring,w.settings_ring,w.airplay_ring,w.band_ring})b.set_visible(x,false);
        for(unsigned i=0;i<kTransport;i++)b.set_visible(w.transport_ring[i],false);
        for(unsigned i=0;i<kSettings;i++){b.set_visible(w.row_bg[i],false);b.set_visible(w.row_ring[i],false);}
        b.set_visible(w.letter_rail,show_letters);b.set_visible(w.letter_layer,show_letters);b.set_visible(w.letter_selected,show_letters);
        if(browser&&show_letters)w.guide.show(b,{"↑ ↓ choose","× open","← → letter","L1 R1 page","○ back","□ player"});
        else if(browser)w.guide.show(b,{"↑ ↓ choose","× open","L1 R1 page","○ back","□ player"});
    }
    if(!w.flipping)show_cover_faces(b,w,!browser,has_art);
    char crumb[160];
    if(browser)std::snprintf(crumb,sizeof crumb,"Play POD   /   %.100s",model.controls[0].value_text);
    else std::snprintf(crumb,sizeof crumb,"Play POD");
    b.set_text(w.breadcrumb,crumb);

    // Lyrics (back of the cover card).
    {
        const bool has_line=model.lyric_line[0]!=0;
        const char* line=has_line?model.lyric_line:
            model.lyrics_state==1?"Searching online for lyrics…":
            model.lyrics_state==2?(model.lyric_next[0]?"…":"Lyrics loaded"):
            model.lyrics_state==3?"No synced lyrics found for this track":
            "Lyrics appear when a track plays";
        const char* previous=has_line?model.lyric_previous:"";
        const char* next=model.lyrics_state==2?model.lyric_next:"";
        const float avail=w.lyric_bounds.w-48;
        if(std::strcmp(line,w.lyric_cache[0])||w.lyric_state_cache!=(has_line?1:0)){
            std::snprintf(w.lyric_cache[0],sizeof w.lyric_cache[0],"%s",line);w.lyric_state_cache=has_line?1:0;
            w.lyric_start=0;
            w.lyric_pending=has_line&&w.lyrics_side&&!browser&&w.lyric_effect<3;
            if(has_line)fit_current_lyric(b,w,line,p);
            else{b.set_text(w.lyric_label2,"");
                b.set_rect(w.lyric_label,{w.lyric_bounds.x+24-w.bounds.x,w.lyric_bounds.y+96-w.bounds.y,avail,60});
                fit_line(b,w.lyric_label,line,22,14,0,p.muted,avail);}
        }
        if(std::strcmp(previous,w.lyric_cache[1])){std::snprintf(w.lyric_cache[1],sizeof w.lyric_cache[1],"%s",previous);
            fit_line(b,w.lyric_previous,previous,18,13,0,p.faint,avail);}
        if(std::strcmp(next,w.lyric_cache[2])){std::snprintf(w.lyric_cache[2],sizeof w.lyric_cache[2],"%s",next);
            fit_line(b,w.lyric_next,next,18,13,0,p.muted,avail);}
        char footer[160]{};if(model.duration_ms)std::snprintf(footer,sizeof footer,"%.70s   ·   %.70s",model.title,model.subtitle);
        b.set_text(w.lyric_footer,footer);
    }

    if(browser)sync_browser(b,model,w,p,show_letters);else sync_player(b,model,w,p);

    if(show_letters){
        const unsigned selected=model.controls[letter_control].selected<=26?model.controls[letter_control].selected:1;
        const unsigned col=selected%7,row=selected/7;
        b.set_rect(w.letter_selected,{w.letter_bounds.x+10.0f+col*30.0f,w.letter_bounds.y+37.0f+row*31.0f,30,28});
        if(w.letter_index!=static_cast<int>(selected)){
            if(w.letter_index>=0&&w.letter_index<27)b.set_text_style(w.letter_cells[w.letter_index],15,1,p.muted,1);
            b.set_text_style(w.letter_cells[selected],15,3,p.text,1);
            w.letter_index=static_cast<int>(selected);
        }
    }
}

// Focus: rings and highlight follow `selected`; icon tints show state.
inline void focus_provider_control(oui::Builder& b,const providers::ProviderCardSnapshot& m,
                                   CardWidgets& w,unsigned selected,const Palette& p={}){
    if(w.browser_view){
        for(unsigned i=0;i<kBrowserRows;i++){
            const bool present=i<m.control_count&&is_row(m.controls[i]),focused=present&&i==selected;
            b.set_visible(w.browser_ring[i],focused);
            (void)b.set_tint(w.browser_bg[i],focused?p.selected:p.surface);
            if(present&&!w.browser_art[i])(void)b.set_tint(w.browser_thumb[i],focused?p.text:p.muted);
        }
        return;
    }
    if(m.control_count<kPlayerControls)return;
    const auto& c=m.controls;
    b.set_visible(w.lyrics_ring,selected==SlotLyrics);
    b.set_visible(w.phone_ring,selected==SlotPhone);
    b.set_visible(w.settings_ring,selected==SlotSettings);
    b.set_visible(w.airplay_ring,selected==SlotAirPlay);
    b.set_visible(w.band_ring,selected==SlotBandInfo);
    (void)b.set_tint(w.airplay_bg,selected==SlotAirPlay?p.selected:p.surface);
    (void)b.set_tint(w.band_bg,selected==SlotBandInfo?p.selected:p.surface);
    (void)b.set_tint(w.settings_bg,selected==SlotSettings?p.selected:p.surface);
    (void)b.set_tint(w.phone_bg,selected==SlotPhone?p.selected:p.surface);
    (void)b.set_tint(w.lyrics_bg,selected==SlotLyrics?p.selected:p.surface);
    (void)b.set_tint(w.band_icon,selected==SlotBandInfo?p.accent:p.muted);
    (void)b.set_tint(w.lyrics_icon,w.lyrics_side?p.accent:p.muted);
    for(unsigned i=0;i<kTransport;i++){
        const unsigned slot=SlotShuffle+i;const bool focused=selected==slot;
        b.set_visible(w.transport_ring[i],focused||slot==SlotPlay);
        (void)b.set_tint(w.transport_ring[i],focused?p.white:p.accent);
        (void)b.set_tint(w.transport_bg[i],focused?p.selected:p.surface);
        const bool lit=(slot==SlotShuffle&&c[SlotShuffle].checked)||(slot==SlotRepeat&&c[SlotRepeat].selected!=0);
        (void)b.set_tint(w.transport_icon[i],!c[slot].enabled?p.faint:lit?p.accent:p.text);
    }
    for(unsigned i=0;i<kSettings;i++){
        const bool focused=selected==SlotVolume+i;
        b.set_visible(w.row_bg[i],focused);b.set_visible(w.row_ring[i],focused);
    }
}
} // namespace vintendo::ui
