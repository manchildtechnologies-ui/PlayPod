// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
namespace overlay {
// One color per eight audio blocks (42.7 ms). A beat must rise above the
// recent average. Keep a dim base color and leave 427 ms between pulses.
struct MusicLight {
    unsigned blocks=0,cooldown=0,hue=0,quiet=16;
    float low=0,energy=0,average=0,previous=0,pulse=0,volume=0;
    bool render(const std::int16_t* pcm,unsigned mode,unsigned& rgb){
        for(unsigned i=0;i<256;i++){
            const float left=pcm[i*2],right=pcm[i*2+1];
            low+=0.023f*((left+right)*0.5f-low);
            energy+=__builtin_fabsf(low)+0.15f*(__builtin_fabsf(left)+__builtin_fabsf(right));
        }
        if(++blocks<8)return false;
        const float level=energy/2048.0f;
        blocks=0;energy=0;
        if(cooldown)--cooldown;
        const bool beat=!cooldown&&level>average*1.28f+80&&level>previous*1.12f+30;
        previous=level;
        average+=0.10f*(level-average);
        volume+=0.28f*(level/(level+2800.0f)-volume);
        pulse*=0.74f;
        if(beat){
            cooldown=10;pulse=1.0f;
            if(mode==1)hue=(hue+379)%1536;
        }
        if(level<28){if(quiet<16)++quiet;}else quiet=0;
        if(quiet>=16){rgb=0;return true;}
        if(mode==2)hue=(hue+3+unsigned(volume*24))%1536;
        const unsigned gain=mode==1?unsigned(38+204*pulse):unsigned(45+150*volume+50*pulse);
        auto channel=[&](unsigned offset){
            const unsigned pos=(hue+offset)%1536;
            const unsigned dist=pos<768?pos:1536-pos;
            const unsigned value=dist<256?255:dist>=512?0:511-dist;
            return (value*gain)/255;
        };
        rgb=(channel(0)<<16)|(channel(1024)<<8)|channel(512);
        return true;
    }
};

// Stereo DualSense waveforms from the post-volume, 48 kHz music signal.
// Preserve phase on each side. Emphasize attacks over sustained bass.
struct MusicHaptics {
    struct Side {
        float dc=0,low=0,bass=0,fast=0,slow=0;
        std::int16_t process(float sample,float limit){
            // One-pole high pass at 30 Hz, two low passes at 170 Hz.
            dc+=0.00392f*(sample-dc);
            low+=0.02201f*(sample-dc-low);
            bass+=0.02201f*(low-bass);
            const float magnitude=bass<0?-bass:bass;
            fast+=(magnitude>fast?0.014f:0.0008f)*(magnitude-fast);
            slow+=0.00014f*(fast-slow);
            if(fast<60.0f)return 0;
            const float onset=fast>slow?(fast-slow)/(fast+150.0f):0.0f;
            // Soft saturation limits even full-scale input and retains dynamics.
            const float pulse=bass*(0.45f+1.75f*onset);
            return std::int16_t(limit*pulse/(5400.0f+(pulse<0?-pulse:pulse)));
        }
    } sides[2]{};
    void render(const std::int16_t* stereo,std::int16_t* motors,unsigned level){
        static constexpr float limits[]={0,6000,12500,20500};
        const float limit=limits[level<4?level:0];
        for(unsigned i=0;i<512;++i)motors[i]=sides[i&1].process(stereo[i],limit);
    }
};

// 200 ms cap, stereo frames. Q16 source phase survives grain boundaries.
struct RelayAudio {
    // 53 ms before playing: remote voices reach the core unevenly; 32 ms ran dry mid-speech.
    static constexpr unsigned capacity=9600,target=3584,prime=2560;
    std::int16_t pcm[capacity*2]{};
    unsigned head=0,count=0,phase=0,step=65536;
    bool primed=false;
    void clear(){head=count=phase=0;step=65536;primed=false;}
    void push(const std::uint8_t* bytes,unsigned n){
        for(unsigned i=0;i+3<n;i+=4){
            if(count==capacity){head=(head+1)%capacity;--count;}
            const unsigned at=(head+count)%capacity;
            for(unsigned c=0;c<2;c++)pcm[2*at+c]=std::int16_t(bytes[i+2*c]|unsigned(bytes[i+2*c+1])<<8);
            ++count;
        }
    }
    unsigned ratio()const{return unsigned((std::uint64_t(65536)*65536)/step);}
    // False only for a primed stream running dry mid-grain, not idle priming silence.
    bool render(std::int16_t* out){
        if(!primed){
            if(count<prime){std::memset(out,0,512*sizeof *out);return true;}
            primed=true;
        }
        unsigned wanted=65536;
        if(count>target){
            const unsigned extra=count-target;
            wanted=65865+(extra>4096?4096:extra)*535/4096; // 1.005..1.013 input/output
        }
        if(count<=target)step=65536;
        else step=unsigned(int(step)+(int(wanted)-int(step))/16);
        bool full=true;
        for(unsigned i=0;i<256;i++){
            if(!count){out[2*i]=out[2*i+1]=0;full=false;continue;}
            const unsigned next=(head+1)%capacity;
            for(unsigned c=0;c<2;c++){
                const int a=pcm[2*head+c],b=count>1?pcm[2*next+c]:a;
                out[2*i+c]=std::int16_t(a+((std::int64_t(b-a)*phase)>>16));
            }
            phase+=step;unsigned take=phase>>16;phase&=65535;
            if(take>count)take=count;
            head=(head+take)%capacity;count-=take;
            if(!count){phase=0;primed=false;}
        }
        return full;
    }
};
}
