// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/core/relay_audio.hpp"
#include "../src/core/hook_diagnostics.hpp"
#include "../src/app/vintendo_music_relay.hpp"
#include "../../src/voice_relay.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <atomic>
#include <cstdarg>
#include <cerrno>
#include <string>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <fcntl.h>
#include <pthread.h>
#include "../src/core/protocol.hpp"
namespace relay_test {
using namespace overlay;
static Request request;
template<class T>T fn(Function which){return reinterpret_cast<T>(request.functions[which]);}
static std::vector<std::string> logs;
static void note(const char* format,...){
    char text[4096];va_list args;va_start(args,format);
    std::vsnprintf(text,sizeof text,format,args);va_end(args);logs.emplace_back(text);
}
#include "../src/core/relay_worker.inc"
static void hook_diagnostics(){
    using namespace overlay::hook_diag;
    for(auto& c:counters){c.in=0;c.out=0;c.stage=0;}
    last_upd_ms=0;logs.clear();
    {
        Scope update(upd);stage(upd,13);
        {Scope text(set_text);stage(set_text,3);
            report(note);
            assert(logs.size()==2);
            assert(logs[0]=="HOOKS upd_in=1 upd_out=0 upd_stage=13 h2_in=0 h2_out=0 h2_stage=0 share_in=0 share_out=0 share_stage=0 last_upd_ms=0");
            assert(logs[1].find("set_text=1/0/3")!=std::string::npos);
            assert(counters[upd].out==0&&counters[set_text].out==0);
        }
        assert(counters[set_text].in==1&&counters[set_text].out==1&&counters[set_text].stage==0);
    }
    auto early_return=[](){Scope pad_read(pad);stage(pad,2);return;};
    early_return();
    assert(counters[upd].in==1&&counters[upd].out==1&&counters[upd].stage==0);
    assert(counters[pad].in==1&&counters[pad].out==1&&counters[pad].stage==0);
    for(auto& c:counters){c.in=UINT64_MAX;c.out=UINT64_MAX;c.stage=~0u;}
    last_upd_ms=UINT64_MAX;logs.clear();report(note);
    assert(logs.size()==2);
    assert(logs[0].find("last_upd_ms=18446744073709551615")!=std::string::npos);
    for(unsigned i=add_panel;i<Count;i++)
        assert(logs[1].find(std::string(names[i])+"=18446744073709551615/18446744073709551615/4294967295")!=std::string::npos);
    for(auto& c:counters){c.in=0;c.out=0;c.stage=0;}
    last_upd_ms=0;logs.clear();
}
static unsigned personal_opens,main_opens,closes, mic_opens,speaker_opens,speaker_writes;
static int speaker_rc=19,query_rc,write_rc;
static int vibration_rc=20,pair_rc;
static unsigned vibration_opens,vibration_closes,paired,solo;
static RelayWorker::PortState route{};
static int query(int handle,RelayWorker::PortState* state){
    assert(handle==19);*state=route;return query_rc;
}
static int speaker_output(int handle,const void* data){
    assert(handle==19);
    const auto* mono=static_cast<const std::int16_t*>(data);
    if(!mono[0]){
        for(unsigned i=0;i<256;i++)assert(!mono[i]);
        return write_rc;
    }
    assert(mono[0]==32767&&mono[1]==-32768&&mono[2]==0&&mono[255]==2500);
    ++speaker_writes;return write_rc;
}
static int mic_close_failures, mic_open_result = 23;
static std::vector<std::uint8_t> sent;
static int user_rc,foreground_user,personal_rc,main_rc;
static int init(){return 0;}
static int foreground(int* user){*user=foreground_user;return user_rc;}
static int open(int user,int type,int index,unsigned grain,unsigned rate,unsigned format){
    assert(index==0&&grain==256&&rate==48000);
    if(type==4){assert(user==foreground_user&&format==0);++speaker_opens;return speaker_rc;}
    assert(format==1);
    if(type==10){assert(user==foreground_user);++vibration_opens;return vibration_rc;}
    if(type==3){assert(user==foreground_user);++personal_opens;return personal_rc;}
    assert(type==0&&user==0xff);++main_opens;return main_rc;
}
static int close(int handle){
    if(handle==20){++vibration_closes;return 0;}
    assert(handle==17||handle==18||handle==19);++closes;return 0;
}
static ssize_t send(int,const void* bytes,size_t n,int){
    auto* frame=static_cast<const std::uint8_t*>(bytes);
    assert((n==4&&frame[0]=='S'&&(frame[1]&~vintendo::music::relay::status_speaker_lost)==relay_worker.status()) || (n==8&&frame[0]=='A'));
    sent.insert(sent.end(),frame,frame+n);return ssize_t(n);
}
static void ports(){
    static_assert(optional(UserGetForegroundUser)&&optional(AudioOutOpen));
    request.functions[AudioOutInit]=reinterpret_cast<std::uintptr_t>(init);
    request.functions[AudioOutOpen]=reinterpret_cast<std::uintptr_t>(open);
    request.functions[AudioOutClose]=reinterpret_cast<std::uintptr_t>(close);
    request.functions[UserGetForegroundUser]=reinterpret_cast<std::uintptr_t>(foreground);
    request.functions[RelaySend]=reinterpret_cast<std::uintptr_t>(send);
    auto& r=relay_worker;r.fd=42;r.wanted=1;
    // Even a working PERSONAL port and foreground user must not enable it:
    // without a verified jack detector, either jack state must stay on MAIN.
    for(unsigned test=0;test<5;test++){
        personal_opens=main_opens=closes=0;logs.clear();
        foreground_user=test==3?-1:7;user_rc=test==2?-1:0;
        personal_rc=17;main_rc=test==4?-1:18;
        assert(r.update_audio()==(test!=4));
        assert(personal_opens==0&&main_opens==1);
        assert(r.out==(test==4?-1:18));
        if(test!=4){
            assert(logs.back().find("MAIN")!=std::string::npos);
            assert(r.update_audio()); // An open port is retained.
            assert(personal_opens==0&&main_opens==1);
            r.close_audio();assert(r.out==-1&&closes==1);
        }
    }
    // Failed MAIN never falls back to PERSONAL; retry and reopen remain on MAIN.
    main_rc=18;assert(r.update_audio()&&r.out==18&&personal_opens==0);
    r.wanted=0;assert(r.update_audio()&&r.out==-1);
    r.wanted=1;assert(r.update_audio()&&r.out==18&&personal_opens==0);
    r.close_audio();r.fd=-1;
}
static void controller_output(){
    using namespace vintendo::music::relay;
    auto& r=relay_worker;
    request.functions[AudioOutGetPortState]=reinterpret_cast<std::uintptr_t>(query);
    request.functions[AudioOutOutput]=reinterpret_cast<std::uintptr_t>(speaker_output);
    r.fd=42;r.wanted=1;main_opens=closes=0;foreground_user=7;user_rc=0;
    assert(r.update_audio()&&r.out==18);
    std::int16_t pcm[512]{};
    auto fill=[&](){
        pcm[0]=pcm[1]=32767;pcm[2]=pcm[3]=-32768;
        pcm[4]=-75;pcm[5]=75;pcm[510]=4000;pcm[511]=1000;
    };
    controller_only=true;
    assert(r.write_playback(pcm)&&speaker_writes==0); // switch between render and submit
    assert(r.update_audio()&&r.out==19&&closes==1&&speaker_opens==1);
    // Reproduce the exact first state seen after opening PADSPK on 13.60.
    route.outputs=0x84;route.channels=1;
    assert(r.write_playback(pcm)&&!r.logged_speaker_audio&&r.wanted==1);
    for(unsigned block=0;block<256;++block){
        fill();
        assert(r.write_playback(pcm)&&r.wanted==1&&r.out==19&&!speaker_blocked);
    }
    assert(speaker_writes==256&&r.logged_speaker_audio);
    route.outputs=4;fill();
    assert(r.write_playback(pcm)&&speaker_writes==257&&!speaker_blocked);
    constexpr unsigned rejected[]={5,0,0x40,0x80,0x85,0x86,0xc4,0x8c,0x104};
    for(unsigned mask:rejected){
        r.wanted=1;route.outputs=mask;fill();
        assert(r.update_audio()&&r.write_playback(pcm));
        assert(speaker_blocked&&r.out<0&&!r.wanted&&speaker_writes==257);
        assert(main_opens==1&&personal_opens==0);
    }
    enum Failure { Stereo, Query, Write, Open, UserLookup, InvalidUser, MissingQuery };
    for(auto test:{Stereo,Query,Write,Open,UserLookup,InvalidUser,MissingQuery}){
        r.wanted=1;r.audio.count=32;fill();
        route.outputs=0x84;
        route.channels=test==Stereo?2:1;query_rc=test==Query?-1:0;
        write_rc=test==Write?-1:0;speaker_rc=test==Open?-1:19;
        user_rc=test==UserLookup?-1:0;foreground_user=test==InvalidUser?-1:7;
        if(test==MissingQuery)request.functions[AudioOutGetPortState]=0;
        assert(r.update_audio());
        if(r.out>=0)assert(r.write_playback(pcm));
        assert(speaker_blocked&&controller_only&&r.out<0&&!r.audio.count&&!r.wanted);
        assert(sent[sent.size()-3]==status_speaker_lost);
        assert(r.update_audio()&&r.out<0&&main_opens==1&&personal_opens==0);
    }
    assert(speaker_writes==258);
    request.functions[AudioOutGetPortState]=reinterpret_cast<std::uintptr_t>(query);
    r.wanted=1;fill();
    assert(r.update_audio()&&r.write_playback(pcm)&&!speaker_blocked);
    controller_only=false;
    assert(r.update_audio()&&r.out==18&&main_opens==2);
    r.close_audio();r.fd=-1;r.wanted=0;
    puts("PASS: 13.60 PADSPK 0x84 for 256 blocks, 0x04, mono mix, unsafe routes, loss and retry without fallback");
}
static void haptic_filter(){
    auto peak=[](int hz,unsigned level){
        MusicHaptics filter{};
        std::int16_t pcm[512]{},motors[512]{};
        int maximum=0,tail=0;
        for(int block=0;block<120;++block){
            for(int i=0;i<256;++i)
                pcm[2*i]=std::int16_t(24000*std::sin((256*block+i)*hz*6.28318530718/48000));
            filter.render(pcm,motors,level);
            for(unsigned i=0;i<256;++i){
                assert(!motors[i*2+1]);
                const int a=std::abs(int(motors[i*2]));
                assert(a<=20500);
                maximum=std::max(maximum,a);
                if(block>=100)tail=std::max(tail,a);
            }
        }
        std::fill_n(pcm,512,0);
        for(int i=0;i<60;i++)filter.render(pcm,motors,level);
        for(auto x:motors)assert(x==0);
        if(level&&hz==80)assert(maximum>tail);
        return maximum;
    };
    int light=peak(80,1),medium=peak(80,2),strong=peak(80,3);
    assert(peak(80,0)==0&&light>0&&light<medium&&medium<strong);
    assert(peak(4000,3)<strong/10);
    puts("PASS: haptic bass response, attack emphasis, independent grips, limits and silence");
}
static int paired_output(RelayWorker::OutputBlock* blocks,unsigned n){
    assert(n==2&&blocks[1].handle==20&&blocks[0].handle==relay_worker.out);
    auto* pcm=static_cast<const std::int16_t*>(blocks[0].samples);
    assert(pcm[0]==(relay_worker.speaker?6000:12000));
    auto* motors=static_cast<const std::int16_t*>(blocks[1].samples);
    bool felt=false;
    for(unsigned i=0;i<256;++i){assert(!motors[2*i+1]);felt|=motors[2*i]!=0;}
    assert(felt);++paired;return pair_rc;
}
static int solo_output(int handle,const void* data){
    assert(handle==19&&static_cast<const std::int16_t*>(data)[0]==6000);
    ++solo;return 0;
}
static void music_vibration(){
    using namespace vintendo::music::relay;
    auto& r=relay_worker;
    const auto saved=request;
    request.functions[AudioOutOutputs]=reinterpret_cast<std::uintptr_t>(paired_output);
    request.functions[AudioOutOutput]=reinterpret_cast<std::uintptr_t>(solo_output);
    r.fd=42;r.wanted=1;controller_only=true;haptic_level=0;
    auto write=[&](){
        std::int16_t pcm[512]{};
        for(unsigned i=0;i<256;++i)pcm[2*i]=12000;
        assert(r.update_audio()&&r.write_playback(pcm));
    };
    write();assert(!vibration_opens&&solo==1);
    haptic_level=1;write();assert(paired==1&&vibration_opens==1);
    haptic_level=3;write();assert(paired==2&&vibration_opens==1);
    haptic_level=0;write();assert(vibration_closes==1&&solo==2);
    vibration_rc=-1;haptic_level=1;write();write();
    assert(vibration_opens==2&&haptic_unavailable&&solo==4&&r.out==19);
    vibration_rc=20;pair_rc=-1;haptic_level=2;write();
    assert(haptic_unavailable&&r.vibration<0&&solo==5&&r.out==19);
    pair_rc=0;haptic_level=3;write();assert(!haptic_unavailable&&r.vibration==20);
    controller_only=false;write();assert(r.out==18&&r.vibration==20);
    r.wanted=0;assert(r.update_audio()&&r.vibration<0&&r.out<0);
    r.wanted=1;controller_only=true;write();
    route.outputs=5;write();assert(r.vibration<0&&r.out<0&&speaker_blocked);
    route.outputs=0x84;speaker_blocked=false;r.wanted=1;
    request.functions[AudioOutOutputs]=0;write();
    assert(haptic_unavailable&&r.out==19&&solo==6);
    haptic_level=0;controller_only=false;r.close_audio();r.fd=-1;r.wanted=0;request=saved;
    puts("PASS: haptic and music sync, level change, pause, route change, speaker loss and audio-only fallback");
}
static int pad_rc=31,color_rc=0,colors=0,resets=0,pad_closes=0;
static int get_pad(int user,int type,int index){
    assert(user==foreground_user&&type==0&&index==0);return pad_rc;
}
static int open_pad(int user,int type,int index,void* param){
    assert(user==foreground_user&&type==0&&index==0&&!param);return 32;
}
static int set_color(int h,PadLights::Color* c){
    assert((h==31||h==32)&&!c->reserved&&(c->r||c->g||c->b));++colors;return color_rc;
}
static int reset_color(int h){assert(h==31||h==32);++resets;return 0;}
static int close_pad(int h){assert(h==32);++pad_closes;return 0;}
static void music_lights(){
    using namespace vintendo::music::relay;
    MusicLight effect{};
    std::int16_t pcm[512]{};
    auto step=[&](int amplitude,unsigned mode){
        unsigned rgb=0;
        for(unsigned i=0;i<512;i++)pcm[i]=std::int16_t(amplitude);
        for(int i=0;i<8;i++)assert(effect.render(pcm,mode,rgb)==(i==7));
        return rgb;
    };
    assert(step(0,1)==0);
    const auto first=step(10000,1),hue=effect.hue;
    assert(first&&hue);
    for(int i=0;i<9;i++){step(i%2?11000:0,1);assert(effect.hue==hue);}
    assert(step(24000,1)!=first&&effect.hue!=hue);
    const auto flow=step(8000,2);
    assert(step(8000,2)!=flow);
    for(int i=0;i<20;i++)step(0,2);
    assert(step(0,2)==0);

    auto saved=request;
    request.functions[PadGetHandle]=reinterpret_cast<std::uintptr_t>(get_pad);
    request.functions[PadOpen]=reinterpret_cast<std::uintptr_t>(open_pad);
    request.functions[PadClose]=reinterpret_cast<std::uintptr_t>(close_pad);
    request.functions[PadSetLightBar]=reinterpret_cast<std::uintptr_t>(set_color);
    request.functions[PadResetLightBar]=reinterpret_cast<std::uintptr_t>(reset_color);
    auto& r=relay_worker;
    auto& lights=pad_lights;
    light_mode=1;controller_only=true;haptic_level=0;
    request.functions[AudioOutOutput]=reinterpret_cast<std::uintptr_t>(solo_output);
    r.fd=42;r.wanted=1;
    assert(r.update_audio());
    for(int n=0;n<8;n++){
        std::fill_n(pcm,512,6000);assert(r.write_playback(pcm));
    }
    const auto t=now_ms();
    lights.pump(t);lights.pump(t);
    assert(colors==1&&lights.handle==31&&!lights.owned&&r.vibration<0);
    r.wanted=0;assert(r.update_audio());lights.pump(t+1);
    assert(resets==1&&!pad_closes&&lights.handle<0);
    pad_rc=-1;lights.frame.store(((t+50)<<24)|flow);lights.pump(t+50);
    assert(colors==2&&lights.owned);
    light_mode=0;lights.pump(t+60);assert(pad_closes==1&&resets==2);
    light_mode=2;color_rc=-1;lights.pump(t+70);
    assert(light_unavailable&&pad_closes==2&&resets==2);
    lights.pump(t+90);assert(colors==3);
    color_rc=0;lights.frame.store(((t+3200)<<24)|first);lights.pump(t+3200);
    assert(colors==4&&!light_unavailable);
    lights.pump(t+3700);assert(resets==3&&pad_closes==3);
    light_mode=0;controller_only=false;r.close_audio();r.fd=-1;request=saved;
    puts("PASS: light beat spacing, changing colors, flow, silence, pause, ownership and error recovery");
}
static int mic_open(int user,int type,int index,unsigned grain,unsigned rate,unsigned format){
    assert(user==foreground_user&&type==0&&index==0&&grain==256&&rate==48000&&format==1);
    ++mic_opens;return mic_open_result;
}
static int mic_close(int handle){
    assert(handle==23);++closes;
    if(mic_close_failures<0)return -1;
    if(mic_close_failures){--mic_close_failures;return -1;}
    return 0;
}
static int socket_error,connect_rc,connect_error,option_error,poll_calls;
static int socket_flags,setfl_arg,setfl_calls;
static bool cancel_connect;
static int error_value;
static int* get_error(){return &error_value;}
static int control(int fd,int command,...){
    assert(fd==42);
    if(command==F_GETFL)return socket_flags;
    assert(command==F_SETFL);
    va_list args;va_start(args,command);
    setfl_arg=va_arg(args,int);
    va_end(args);
    ++setfl_calls;
    return option_error;
}
static int connect(int,const sockaddr*,socklen_t){error_value=connect_error;return connect_rc;}
static int poll(pollfd* p,nfds_t,int){++poll_calls;if(cancel_connect)relay_worker.stop=true;p->revents=POLLOUT;return 1;}
static int get_option(int,int,int,void* value,socklen_t*){*static_cast<int*>(value)=socket_error;return 0;}
static void bounded_connect(){
    request.functions[RelayFcntl]=reinterpret_cast<std::uintptr_t>(control);
    request.functions[RelayConnect]=reinterpret_cast<std::uintptr_t>(connect);
    request.functions[RelayPoll]=reinterpret_cast<std::uintptr_t>(poll);
    request.functions[RelayGetSockOpt]=reinterpret_cast<std::uintptr_t>(get_option);
    request.functions[RelayError]=reinterpret_cast<std::uintptr_t>(get_error);
    auto& r=relay_worker;r.fd=42;r.stop=false;
    socket_flags=O_RDWR|O_APPEND;setfl_arg=-1;setfl_calls=0;poll_calls=0;
    connect_rc=-1;connect_error=EINPROGRESS;socket_error=0;
    assert(r.connect_socket(nullptr,0,now_ms()+2000)&&poll_calls==1);
    assert(setfl_calls==1&&(setfl_arg&O_NONBLOCK)&&(setfl_arg&socket_flags)==socket_flags);
    socket_error=ECONNREFUSED;assert(!r.connect_socket(nullptr,0,now_ms()+2000));
    socket_error=0;cancel_connect=true;assert(!r.connect_socket(nullptr,0,now_ms()+2000));
    cancel_connect=false;r.stop=false;
    assert(!r.connect_socket(nullptr,0,now_ms()));
    option_error=-1;assert(r.connect_socket(nullptr,0,now_ms()+2000));option_error=0;
    const int before_getfl=setfl_calls; // fcntl is best effort (O_NONBLOCK does not take on the PS5)
    socket_flags=-1;assert(r.connect_socket(nullptr,0,now_ms()+2000)&&setfl_calls==before_getfl);
    socket_flags=O_RDWR|O_APPEND;
    r.fd=-1;
}
static void mic_ownership(){
    auto& r=relay_worker;r.fd=42;r.wanted=0;r.in=-1;r.out=-1;r.tx_len=0;
    request.functions[AudioInOpen]=reinterpret_cast<std::uintptr_t>(mic_open);
    request.functions[AudioInClose]=reinterpret_cast<std::uintptr_t>(mic_close);
    foreground_user=7;user_rc=0;mic_opens=closes=0;mic_close_failures=0;sent.clear();
    assert(r.update_audio()&&mic_opens==0); // Default-closed before any core grant.
    const std::uint8_t generation[]={9,0,0,0};
    assert(RelayWorker::frame(&r,'C',2,generation,4));
    assert(r.update_audio()&&r.in==23&&mic_opens==1);
    assert(RelayWorker::frame(&r,'C',0,generation,4));
    mic_close_failures=1;sent.clear();
    assert(r.update_audio()&&r.in==-1&&closes==2);
    assert(sent.size()==12&&sent[0]=='S'&&!(sent[1]&2));
    assert(sent[4]=='A'&&sent[8]==9); // ACK follows successful close, carries generation.
    sent.clear();assert(r.update_audio()&&sent.empty()&&mic_opens==1);
    assert(!RelayWorker::frame(&r,'C',2,nullptr,0)); // Legacy control cannot grant capture.
    assert(RelayWorker::frame(&r,'C',2,generation,4));
    assert(r.update_audio()&&r.in==23&&mic_opens==2);
    assert(r.close_audio()&&r.in==-1);
    assert(RelayWorker::frame(&r,'C',2,generation,4));
    assert(r.update_audio()&&r.in==23);
    mic_close_failures=-1;sent.clear();logs.clear();
    unsigned before=closes;
    assert(RelayWorker::frame(&r,'C',0,generation,4));
    assert(r.update_audio()&&r.in==-1&&closes==before+3);
    assert(sent.size()==12&&sent[4]=='A'&&sent[8]==9);
    assert(logs.back().find("treating as closed")!=std::string::npos);
    // Disconnect/teardown releases output too, even when all mic closes fail.
    r.in=23;r.out=18;before=closes;
    assert(r.close_audio()&&r.in==-1&&r.out==-1&&closes==before+4);
    mic_close_failures=0;
    // R14-3: failed availability is reannounced on the same socket after backoff.
    r.unavailable=true;r.mic_retry_at=UINT64_MAX;sent.clear();
    assert(r.update_audio()&&r.unavailable&&sent.empty());
    r.mic_retry_at=0;assert(r.update_audio()&&!r.unavailable&&!sent.empty());
    r.mic_ack_pending=true;r.mic_generation=123;
    r.reset_link();sent.clear();
    assert(!r.mic_ack_pending&&!r.mic_generation&&r.update_audio()&&sent.empty());
    // Real failed open reports unavailable; retry announces recovery on same link.
    mic_open_result=-1;r.wanted=2;sent.clear();
    assert(r.update_audio()&&r.unavailable&&r.in<0);
    const unsigned failed_opens=mic_opens;
    assert(!(r.wanted&2));
    mic_open_result=23;r.mic_retry_at=0;
    assert(r.update_audio()&&!r.unavailable&&r.in<0&&mic_opens==failed_opens);
    assert(r.update_audio()&&r.in<0&&mic_opens==failed_opens);
    assert(RelayWorker::frame(&r,'C',2,generation,4));
    assert(r.update_audio()&&r.in==23&&mic_opens==failed_opens+1);
    r.wanted=0;assert(r.update_audio()&&r.in<0);
    r.fd=-1;
}
static int join_calls,join_result,create_calls;
static int create(pthread_t*,const pthread_attr_t*,void*(*)(void*),void*){++create_calls;return 0;}
static int join(pthread_t,void**){++join_calls;return join_result;}
static void teardown_result(){
    RelayWorker worker;worker.started=true;worker.done=false;
    worker.fd=42;worker.in=23;worker.out=18;
    request.functions[RelayThreadJoin]=reinterpret_cast<std::uintptr_t>(join);
    assert(!worker.finish()&&worker.stop.load()&&!join_calls);
    assert(worker.started&&worker.fd==42&&worker.in==23&&worker.out==18);
    const auto saved=request;
    for(unsigned i=AudioOutInit;i<FunctionCount;i++)request.functions[i]=1;
    request.functions[RelayThreadCreate]=reinterpret_cast<std::uintptr_t>(create);
    worker.start();assert(!create_calls&&worker.started&&!worker.done.load());
    request=saved;
    worker.done=true;join_result=-1;
    assert(!worker.finish()&&join_calls==1&&worker.started);
    join_result=0;assert(worker.finish()&&join_calls==2&&!worker.started);
    // done means run() exited, including bounded retirement of a revoked handle.
    RelayWorker exited;exited.stop=true;exited.in=23;
    mic_close_failures=-1;const unsigned before=closes;
    exited.run();
    assert(exited.done.load()&&exited.in==-1&&closes==before+3);
    mic_close_failures=0;
}

}
static unsigned frames,play_bytes;
static int frame(void*,std::uint8_t type,std::uint8_t flags,const std::uint8_t*,unsigned n){
    ++frames;
    if(type=='C')assert(flags==3&&n==0);
    if(type=='P'){assert(n%4==0);play_bytes+=n;}
    return 1;
}
static void framing(){
    // Fragment every boundary; unknown frames must not desynchronize subsequent PCM.
    const std::uint8_t wire[]={'C',3,0,0,'?',0,3,0,1,2,3,'P',0,4,0,1,0,2,0};
    for(unsigned split=0;split<=sizeof wire;split++){
        voice_relay_parser parser{};frames=play_bytes=0;
        assert(voice_relay_feed(&parser,wire,split,frame,nullptr));
        assert(voice_relay_feed(&parser,wire+split,sizeof wire-split,frame,nullptr));
        assert(frames==3&&play_bytes==4&&parser.used==0);
    }
    voice_relay_parser parser{};frames=0;
    for(auto byte:wire)assert(voice_relay_feed(&parser,&byte,1,frame,nullptr));
    assert(frames==3);
    const std::uint8_t oversized[]={'P',0,1,16};
    assert(!voice_relay_feed(&parser,oversized,sizeof oversized,frame,nullptr));
    // A caller that keeps feeding after the error must not write past the payload buffer.
    assert(parser.used==0&&parser.length==0);
    std::vector<std::uint8_t> more(VOICE_RELAY_MAX+16,0);
    voice_relay_feed(&parser,more.data(),more.size(),frame,nullptr);
    assert(parser.used<=4+VOICE_RELAY_MAX);
}
static std::vector<std::uint8_t> ramp(unsigned n){
    std::vector<std::uint8_t> bytes(n*4);
    for(unsigned i=0;i<n;i++)for(unsigned c=0;c<2;c++){
        const auto v=std::uint16_t(c?-(int)i:(int)i);
        bytes[4*i+2*c]=v&255;bytes[4*i+2*c+1]=v>>8;
    }
    return bytes;
}
static void drift(){
    overlay::RelayAudio audio;
    auto bytes=ramp(12000);std::int16_t out[512];
    audio.push(bytes.data(),2560*4);
    assert(audio.render(out)&&audio.ratio()==65536&&audio.count==2304);
    for(unsigned i=0;i<256;i++){assert(out[2*i]==int(i));assert(out[2*i+1]==-int(i));}
    audio.clear();audio.push(bytes.data(),6000*4);
    std::int16_t previous=-1;bool fractional=false;
    for(unsigned grain=0;grain<10;grain++){
        const unsigned head=audio.head,phase=audio.phase;
        assert(audio.render(out));
        // First sample retains the previous grain's fractional source position.
        assert(out[0]==int(head+(phase>>16)));
        assert(out[0]>previous&&out[0]<=previous+2);
        for(unsigned i=1;i<256;i++){
            assert(out[2*i]>=out[2*i-2]&&out[2*i]<=out[2*i-2]+2);
            assert(out[2*i+1]==-out[2*i]||out[2*i+1]==-out[2*i]-1);
        }
        previous=out[510];fractional|=audio.phase!=0;
    }
    assert(fractional&&audio.count<6000-2560&&audio.ratio()<65536);
    // Returning below target switches to 1:1, preserving fractional phase.
    while(audio.count>overlay::RelayAudio::target)audio.render(out);
    unsigned phase=audio.phase;audio.render(out);
    assert(audio.ratio()==65536&&audio.phase==phase);
    audio.clear();audio.push(bytes.data(),unsigned(bytes.size()));
    assert(audio.count==audio.capacity);
    audio.render(out);assert(out[0]==2400); // Oldest 50 ms discarded at cap.
    audio.clear();assert(audio.render(out)&&!audio.primed);
    for(auto sample:out)assert(sample==0);
}
static void priming(){
    overlay::RelayAudio audio;auto bytes=ramp(3000);std::int16_t out[512]; // ramp covers the 2560-frame prime
    audio.push(bytes.data(),2559*4);
    assert(audio.render(out)&&!audio.primed&&audio.count==2559);
    for(auto sample:out)assert(sample==0);
    audio.push(bytes.data(),4);
    assert(audio.render(out)&&audio.primed&&audio.count==2304);
    assert(out[2]==1);
    for(unsigned i=0;i<9;i++)assert(audio.render(out));
    assert(!audio.count&&!audio.primed); // Exact grain boundary: no dropout.
    audio.push(bytes.data(),960*4);
    assert(audio.render(out)&&!audio.primed&&audio.count==960);
    for(auto sample:out)assert(sample==0);
    audio.push(bytes.data(),1700*4);
    for(unsigned i=0;i<10;i++)assert(audio.render(out));
    assert(!audio.render(out)&&!audio.primed&&!audio.count); // One mid-grain dropout.
    assert(audio.render(out)); // Idle silence does not count again.
    audio.push(bytes.data(),2560*4);assert(audio.render(out)&&audio.primed);
    audio.clear();assert(!audio.primed);
    // Fractional drift phase must not strand the last frame and prevent re-priming.
    audio.push(bytes.data(),2560*4);audio.phase=32768;
    for(unsigned i=0;i<11;i++)assert(audio.render(out));
    assert(!audio.count&&!audio.primed);
}
namespace relay_test {
static unsigned output_grains;
static std::uint64_t output_nonzero_frames;
static int output_audio(int handle,const void* data){
    assert(handle==18);
    const auto* samples=static_cast<const std::int16_t*>(data);
    for(unsigned i=0;i<256;i++)if(samples[2*i]||samples[2*i+1])++output_nonzero_frames;
    ++output_grains;return 0;
}
static void worker_full_track_drain(){
    // Exercise the production RelayWorker::frame(), RelayAudio::push/render(),
    // update_audio() and AudioOutOutput call shape with the exact 3 s test size.
    auto& r=relay_worker;
    r.fd=42;r.out=-1;r.in=-1;r.stop=false;r.wanted=0;r.drain_pending=false;
    r.audio.clear();r.unavailable=false;r.mic_ack_pending=false;r.tx_len=0;
    output_grains=0;output_nonzero_frames=0;main_rc=18;main_opens=closes=0;sent.clear();
    request.functions[AudioOutInit]=reinterpret_cast<std::uintptr_t>(init);
    request.functions[AudioOutOpen]=reinterpret_cast<std::uintptr_t>(open);
    request.functions[AudioOutClose]=reinterpret_cast<std::uintptr_t>(close);
    request.functions[AudioOutOutput]=reinterpret_cast<std::uintptr_t>(output_audio);
    request.functions[RelaySend]=reinterpret_cast<std::uintptr_t>(send);
    const std::uint8_t generation[]={1,0,0,0};
    assert(RelayWorker::frame(&r,'C',vintendo::music::relay::control_play,generation,4));
    constexpr unsigned total_real_frames=144000, grain_frames=256;
    unsigned sent_real_frames=0, packets=0;
    std::uint8_t packet[grain_frames*4]{};
    while(sent_real_frames<total_real_frames){
        const unsigned valid=std::min(grain_frames,total_real_frames-sent_real_frames);
        std::memset(packet,0,sizeof packet);
        for(unsigned i=0;i<valid;i++)for(unsigned c=0;c<2;c++){
            packet[i*4+c*2]=0xe8;packet[i*4+c*2+1]=0x03; // S16 1000
        }
        assert(RelayWorker::frame(&r,'P',0,packet,sizeof packet));
        sent_real_frames+=valid;++packets;
        assert(r.update_audio()&&r.out==18);
        std::int16_t output[512];
        assert(r.audio.render(output));
        assert(fn<RelayWorker::Output>(AudioOutOutput)(r.out,output)>=0);
    }
    assert(sent_real_frames==144000&&packets==563);
    assert(r.audio.count==2304); // Tail is still buffered when natural EOF arrives.
    assert(RelayWorker::frame(&r,'C',vintendo::music::relay::control_drain,generation,4));
    assert(r.update_audio()&&r.out==18&&r.drain_pending); // EOF must not close/drop it.
    unsigned guard=0;
    while(r.out>=0&&guard++<20){
        assert(r.update_audio());
        if(r.out>=0){std::int16_t output[512];assert(r.audio.render(output));
            assert(fn<RelayWorker::Output>(AudioOutOutput)(r.out,output)>=0);}
    }
    assert(guard==10&&r.out==-1&&!r.drain_pending&&!r.audio.count);
    assert(output_grains==572&&output_nonzero_frames==144000);

    // A pause remains immediate and discards buffered stale audio.
    assert(RelayWorker::frame(&r,'C',vintendo::music::relay::control_play,generation,4));
    assert(r.update_audio()&&r.out==18);
    assert(RelayWorker::frame(&r,'P',0,packet,sizeof packet)&&r.audio.count==256);
    assert(RelayWorker::frame(&r,'C',0,generation,4)&&!r.drain_pending&&!r.audio.count);
    assert(r.update_audio()&&r.out==-1);
    r.fd=-1;r.wanted=0;
}
}
static void jitter(){
    overlay::RelayAudio audio;auto bytes=ramp(960);std::int16_t out[512];
    // Fixed 20 ms source cadence; arrival offsets span -10..+10 ms.
    const int offsets[]={0,480,0,-480,0};
    unsigned burst=0,played=0,primes=0;
    for(int at=0;at<48000*10;at+=256){
        while(int(burst*960)+offsets[burst%5]<=at){
            audio.push(bytes.data(),unsigned(bytes.size()));++burst;
        }
        const bool primed=audio.primed;
        assert(audio.render(out));
        if(!primed&&audio.primed)++primes;
        if(audio.primed)++played;
    }
    assert(played>1800&&primes==1);
}
// R12-3: overlay::read_file and overlay::read_regular must reject FIFOs without blocking.
static void protocol_fifo_nonblocking(){
    char dir[]="/tmp/overlay-proto-fifo-XXXXXX";
    assert(mkdtemp(dir));
    char fifo[256];
    assert(overlay::path(fifo,sizeof fifo,dir,"status.bin"));
    assert(mkfifo(fifo,0600)==0);
    overlay::Status st{};
    char raw[64];
    std::size_t got=0;
    alarm(2);
    assert(!overlay::read_file(dir,"status.bin",st));
    assert(!overlay::read_regular(fifo,raw,sizeof raw,got,false));
    alarm(0);
    assert(unlink(fifo)==0&&rmdir(dir)==0);
}
int main(){relay_test::hook_diagnostics();relay_test::ports();relay_test::controller_output();relay_test::haptic_filter();relay_test::music_vibration();relay_test::music_lights();relay_test::mic_ownership();relay_test::bounded_connect();relay_test::teardown_result();framing();drift();priming();relay_test::worker_full_track_drain();jitter();protocol_fifo_nonblocking();puts("PASS: relay default MAIN safety, failure and reopen, fragmented/unknown/oversize frames, Q16 drift, phase continuity, queue cap, priming, 144000-frame worker playback and EOF drain, jitter, dropout-only underruns");}
