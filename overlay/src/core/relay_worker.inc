// SPDX-License-Identifier: AGPL-3.0-or-later
// Included inside the worker namespace. No Mono, no strong socket/pthread imports.
// Controller calls stay on the service loop, outside blocking audio output.
struct PadLights {
    struct Color { std::uint8_t r,g,b,reserved; };
    std::atomic<std::uint64_t> frame{0};
    int handle=-1,user=-1;
    bool owned=false,changed=false;
    std::uint64_t last=0,retry=0,check_user=0;
    using Single=int(*)(int);
    void release(){
        if(handle>=0){
            if(changed)note("LIGHT reset rc=0x%x",unsigned(fn<Single>(PadResetLightBar)(handle)));
            if(owned)fn<Single>(PadClose)(handle);
        }
        handle=user=-1;owned=changed=false;last=retry=check_user=0;
        vintendo::music::relay::light_unavailable.store(false);
    }
    void fail(std::uint64_t now,int rc){
        release();retry=now+3000;
        vintendo::music::relay::light_unavailable.store(true);
        note("LIGHT unavailable rc=0x%x",unsigned(rc));
    }
    void pump(std::uint64_t now){
        const auto f=frame.load();
        const unsigned rgb=unsigned(f&0xffffff);
        if(!vintendo::music::relay::light_mode.load()||!rgb||now>(f>>24)+300){
            if(handle>=0||retry)release();
            return;
        }
        if(f==last||now<retry)return;
        if(!request.functions[PadGetHandle]||!request.functions[PadSetLightBar]||
           !request.functions[PadResetLightBar]||!request.functions[UserGetForegroundUser]){
            fail(now,-1);return;
        }
        if(handle<0||now>=check_user){
            int current=-1;
            const int rc=fn<int(*)(int*)>(UserGetForegroundUser)(&current);
            if(rc!=0||current<0){fail(now,rc);return;}
            if(current!=user)release();
            user=current;check_user=now+1000;
        }
        if(handle<0){
            handle=fn<int(*)(int,int,int)>(PadGetHandle)(user,0,0);
            if(handle<0&&request.functions[PadOpen]&&request.functions[PadClose]){
                handle=fn<int(*)(int,int,int,void*)>(PadOpen)(user,0,0,nullptr);
                owned=handle>=0;
            }
            if(handle<0){fail(now,handle);return;}
        }
        Color color{std::uint8_t(rgb>>16),std::uint8_t(rgb>>8),std::uint8_t(rgb),0};
        const int rc=fn<int(*)(int,Color*)>(PadSetLightBar)(handle,&color);
        if(rc<0){fail(now,rc);return;}
        if(!changed)note("LIGHT controller color accepted owned=%d",int(owned));
        vintendo::music::relay::light_unavailable.store(false);
        changed=true;last=f;
    }
};
static PadLights pad_lights;

struct RelayWorker {
    std::atomic<bool> stop{false},done{false};
    pthread_t thread{};
    bool started=false;
    int fd=-1,out=-1,in=-1;
    bool speaker=false;
    bool logged_speaker_audio=false;
    unsigned speaker_outputs=0;
    int vibration=-1, speaker_user=-1;
    unsigned attempted_level=0;
    bool logged_vibration=false;
    MusicHaptics haptics{};
    MusicLight lights{};
    unsigned lighting=0;
    void stop_lights(){
        pad_lights.frame.store(0);
        lights=MusicLight{};lighting=0;
    }
    std::int16_t motors[512]{};
    struct OutputBlock { int handle; int reserved; const void* samples; };
    static_assert(sizeof(OutputBlock)==16);
    using Outputs=int(*)(OutputBlock*,unsigned);
    // libSceAudioOut state layout used by SharpProspero's AudioOut.cs.
    struct PortState {
        std::uint16_t outputs;
        std::uint8_t channels,reserved;
        std::int16_t volume;
        std::uint16_t reroutes;
        std::uint64_t flags,padding[2];
    };
    static_assert(sizeof(PortState)==32);
    unsigned wanted=0;
    std::uint32_t mic_generation=0;
    bool mic_ack_pending=false;
    bool unavailable=false;
    bool drain_pending=false;
    std::uint64_t mic_retry_at=0;
    voice_relay_parser parser{};
    RelayAudio audio;
    std::uint8_t tx[8192]{};
    unsigned tx_len=0;
    std::uint64_t grains=0,underruns=0,primes=0,mic_grains=0,mic_errors=0,last_log=0;
    using Open=int(*)(int,int,int,unsigned,unsigned,unsigned);
    using Close=int(*)(int);
    using Output=int(*)(int,const void*);
    using Input=int(*)(int,void*);
    using Send=ssize_t(*)(int,const void*,size_t,int);
    using Recv=ssize_t(*)(int,void*,size_t,int);
    using Poll=int(*)(pollfd*,nfds_t,int);
    int error()const{return *fn<int*(*)()>(RelayError)();}
    bool flush(){
        while(tx_len){
            const auto n=fn<Send>(RelaySend)(fd,tx,tx_len,MSG_DONTWAIT);
            if(n<0&&error()==EINTR)continue;
            if(n<0&&(error()==EAGAIN||error()==EWOULDBLOCK))return true;
            if(n<=0)return false;
            std::memmove(tx,tx+n,tx_len-unsigned(n));tx_len-=unsigned(n);
        }
        return true;
    }
    bool send_frame(unsigned char type,unsigned flags,const void* bytes,unsigned n){
        if(tx_len+4+n>sizeof tx)return false;
        voice_relay_header(tx+tx_len,type,std::uint8_t(flags),n);
        if(n)std::memcpy(tx+tx_len+4,bytes,n);
        tx_len+=4+n;return flush();
    }
    unsigned status()const{return (out>=0?1:0)|(in>=0?2:0)|(unavailable?4:0);}
    bool report(){return send_frame('S',status(),nullptr,0);}
    void close_vibration(){
        if(vibration>=0){
            note("RELAY vibration close rc=0x%x",unsigned(fn<Close>(AudioOutClose)(vibration)));
            vibration=-1;
        }
        haptics=MusicHaptics{};attempted_level=0;logged_vibration=false;
        vintendo::music::relay::haptic_unavailable.store(false);
    }
    void vibration_failed(unsigned level){
        close_vibration();
        attempted_level=level; // retry on level change or a fresh playback session
        vintendo::music::relay::haptic_unavailable.store(true);
    }
    void prepare_vibration(const std::int16_t* stereo,unsigned level){
        if(!level){
            if(attempted_level)close_vibration();
            return;
        }
        if(vibration<0){
            if(attempted_level==level)return;
            int user=speaker?speaker_user:-1;
            if(!request.functions[AudioOutOutputs]||
               (!speaker&&fn<int(*)(int*)>(UserGetForegroundUser)(&user)!=0)||user<0){
                note("RELAY vibration unavailable: missing multi-output or foreground user");
                vibration_failed(level);return;
            }
            // DualSense vibration port. Match the music port's frame count and rate.
            vibration=fn<Open>(AudioOutOpen)(user,10,0,256,48000,1);
            note("RELAY vibration open rc=0x%x level=%u",unsigned(vibration),level);
            if(vibration<0){vibration_failed(level);return;}
            vintendo::music::relay::haptic_unavailable.store(false);
        }
        attempted_level=level;
        haptics.render(stereo,motors,level);
    }
    int submit_playback(const std::int16_t* samples,unsigned level){
        if(vibration>=0){
            // A single blocking call keeps the two ports on one clock.
            OutputBlock pair[]={{out,0,samples},{vibration,0,motors}};
            const int rc=fn<Outputs>(AudioOutOutputs)(pair,2);
            if(rc>=0){
                if(!logged_vibration)for(auto sample:motors)if(sample){
                    logged_vibration=true;note("RELAY vibration accepted nonzero PCM level=%u",level);break;
                }
                return rc;
            }
            note("RELAY paired output failed rc=0x%x, continuing music",unsigned(rc));
            vibration_failed(level);
        }
        return fn<Output>(AudioOutOutput)(out,samples);
    }
    bool speaker_lost(){
        // Drop queued music and wait for an explicit Play, even when the
        // controller reconnects. Never open the system port on failure.
        vintendo::music::relay::speaker_blocked.store(true);
        stop_lights();close_vibration();
        if(out>=0){fn<Close>(AudioOutClose)(out);out=-1;}
        wanted&=~1u;audio.clear();drain_pending=false;
        return send_frame('S',status()|vintendo::music::relay::status_speaker_lost,nullptr,0);
    }
    bool write_playback(std::int16_t* samples){
        // The card can change the selection after update_audio().
        if(speaker!=vintendo::music::relay::controller_only.load())return true;
        if(speaker){
            PortState state{};
            const auto query=fn<int(*)(int,PortState*)>(AudioOutGetPortState);
            const int rc=query?query(out,&state):-1;
            // FW 13.60 reports PADSPK plus the external flag even without
            // an active Remote Play session. Permit only these two mono
            // masks. Never admit primary, secondary, headset or unknown bits.
            constexpr unsigned pad=0x04,external=0x80;
            if(rc!=0||state.channels!=1||
               (state.outputs!=pad&&state.outputs!=(pad|external))){
                note("RELAY speaker unavailable rc=0x%x outputs=0x%x channels=%u",unsigned(rc),unsigned(state.outputs),unsigned(state.channels));
                return speaker_lost();
            }
            if(speaker_outputs!=state.outputs){
                speaker_outputs=state.outputs;
                note("RELAY PADSPK route outputs=0x%x channels=1 volume=%d reroutes=%u",
                     speaker_outputs,int(state.volume),unsigned(state.reroutes));
            }
        }
        const unsigned level=vintendo::music::relay::haptic_level.load();
        const unsigned mode=vintendo::music::relay::light_mode.load();
        if(lighting!=mode){stop_lights();lighting=mode;}
        unsigned rgb=0;
        const bool update_light=mode&&lights.render(samples,mode,rgb);
        prepare_vibration(samples,level);
        if(speaker)for(unsigned i=0;i<256;i++)
            samples[i]=std::int16_t((int(samples[2*i])+int(samples[2*i+1]))/2);
        if(speaker!=vintendo::music::relay::controller_only.load())return true;
        const int rc=submit_playback(samples,level);++grains;
        if(rc<0){
            note("RELAY AudioOut output rc=0x%x",unsigned(rc));
            return speaker&&speaker_lost();
        }
        if(update_light)pad_lights.frame.store((now_ms()<<24)|rgb);
        if(speaker&&!logged_speaker_audio){
            // Priming writes silence. Only confirm audio once a non-silent
            // mono block was actually accepted by AudioOut.
            for(unsigned i=0;i<256;i++)if(samples[i]){
                logged_speaker_audio=true;
                note("RELAY PADSPK accepted non-silent audio outputs=0x%x",speaker_outputs);
                break;
            }
        }
        if(speaker)vintendo::music::relay::speaker_blocked.store(false);
        return true;
    }
    void close_mic(){
        if(in<0)return;
        int rc=0;
        for(unsigned attempt=0;attempt<3;attempt++){
            rc=fn<Close>(AudioInClose)(in);
            if(rc>=0)break;
            if(attempt<2)usleep(5000);
        }
        if(rc<0)note("RELAY AudioIn close failed after 3 attempts rc=0x%x; treating as closed",unsigned(rc));
        else note("RELAY AudioIn close rc=0x%x",unsigned(rc));
        in=-1;
    }
    bool close_audio(){
        stop_lights();close_vibration();
        if(in>=0){close_mic();if(fd>=0)(void)report();}
        if(out>=0){note("RELAY AudioOut close rc=0x%x",unsigned(fn<Close>(AudioOutClose)(out)));out=-1;if(fd>=0)(void)report();}
        audio.clear();drain_pending=false;return true;
    }
    void reset_link(){
        wanted=0;unavailable=false;drain_pending=false;tx_len=0;parser={};
        mic_ack_pending=false;mic_generation=0;
    }
    bool update_audio(){
        const bool requested=vintendo::music::relay::controller_only.load();
        if(out>=0&&speaker!=requested){
            stop_lights();close_vibration();
            // Retain decoded stereo frames across a live switch. Never open
            // the new output until the previous handle has closed.
            if(fn<Close>(AudioOutClose)(out)<0)return false;
            out=-1;
            if(!(wanted&1)){audio.clear();drain_pending=false;}
        }
        if(drain_pending&&!audio.count)drain_pending=false;
        if(!(wanted&1)&&out>=0&&!drain_pending){
            stop_lights();close_vibration();
            note("RELAY AudioOut close rc=0x%x",unsigned(fn<Close>(AudioOutClose)(out)));out=-1;audio.clear();if(!report())return false;
        }
        if(!(wanted&2)&&in>=0){
            close_mic();if(!report())return false;
        }
        if(!(wanted&2)&&in<0&&mic_ack_pending){
            std::uint8_t generation[4];
            for(unsigned i=0;i<4;i++)generation[i]=std::uint8_t(mic_generation>>(8*i));
            if(!send_frame('A',0,generation,4))return false;
            mic_ack_pending=false;
        }
        if((wanted&1)&&out<0){
            int rc=fn<int(*)()>(AudioOutInit)();note("RELAY AudioOut init rc=0x%x",unsigned(rc));
            speaker=requested;
            if(speaker){
                speaker_outputs=0;logged_speaker_audio=false;
                int user=-1;
                if(!request.functions[AudioOutGetPortState]||
                   fn<int(*)(int*)>(UserGetForegroundUser)(&user)!=0||user<0)
                    return speaker_lost();
                // PADSPK, index 0, 256 frames of signed 16-bit mono PCM.
                speaker_user=user;
                out=fn<Open>(AudioOutOpen)(user,4,0,256,48000,0);
                note("RELAY AudioOut open PADSPK rc=0x%x",unsigned(out));
                if(out<0)return speaker_lost();
            }else{
                out=fn<Open>(AudioOutOpen)(0xff,0,0,256,48000,1);
                note("RELAY AudioOut open MAIN rc=0x%x",unsigned(out));
            }
            if(!report()||out<0)return false;
        }
        // Probe availability even after the core revoked the failed input.
        // No AudioIn is opened without a new exclusive grant.
        if(unavailable&&now_ms()>=mic_retry_at){unavailable=false;if(!report())return false;}
        if((wanted&2)&&in<0&&!unavailable){
            int user=-1;int rc=fn<int(*)(int*)>(UserGetForegroundUser)(&user);
            in=rc==0?fn<Open>(AudioInOpen)(user,0,0,256,48000,1):-1;
            note("RELAY AudioIn open user=0x%x user_rc=0x%x rc=0x%x",unsigned(user),unsigned(rc),unsigned(in));
            if(in<0){wanted&=~2u;unavailable=true;mic_retry_at=now_ms()+2000;}
            if(!report())return false;
        }
        return true;
    }
    static int frame(void* context,std::uint8_t type,std::uint8_t flags,const std::uint8_t* data,unsigned n){
        auto& r=*static_cast<RelayWorker*>(context);
        if(type=='C'){
            if(n!=4)return 0;
            r.mic_generation=std::uint32_t(data[0])|(std::uint32_t(data[1])<<8)|
                             (std::uint32_t(data[2])<<16)|(std::uint32_t(data[3])<<24);
            r.mic_ack_pending=!(flags&2);
            r.wanted=flags&3;note("RELAY C play=%u mic=%u drain=%u",flags&1,(flags>>1)&1,(flags&vintendo::music::relay::control_drain)!=0);
            if(r.wanted&1)r.drain_pending=false;
            else if(flags&vintendo::music::relay::control_drain)r.drain_pending=true;
            else {r.drain_pending=false;r.audio.clear();}
        }else if(type=='P'){
            if(n&3)return 0;
            if(r.wanted&1)r.audio.push(data,n);
        }
        return 1;
    }
    bool read_frames(){
        std::uint8_t bytes[4096];
        for(unsigned budget=0;budget<16;budget++){
            const auto n=fn<Recv>(RelayRecv)(fd,bytes,sizeof bytes,MSG_DONTWAIT);
            if(n>0){if(!voice_relay_feed(&parser,bytes,size_t(n),frame,this))return false;}
            else if(n<0&&error()==EINTR)continue;
            else return n<0&&(error()==EAGAIN||error()==EWOULDBLOCK);
        }
        return true;
    }
    bool connect_socket(const sockaddr* address,socklen_t size,std::uint64_t deadline){
        auto control=fn<int(*)(int,int,...)>(RelayFcntl);
        const int flags=control(fd,F_GETFL,0);
        if(flags>=0)(void)control(fd,F_SETFL,flags|O_NONBLOCK);
        const int rc=fn<int(*)(int,const sockaddr*,socklen_t)>(RelayConnect)(fd,address,size);
        if(rc==0)return !stop.load()&&now_ms()<deadline;
        if(error()!=EINPROGRESS&&error()!=EINTR)return false;
        while(!stop.load()&&now_ms()<deadline){
            pollfd p{fd,POLLOUT,0};
            const int ready=fn<Poll>(RelayPoll)(&p,1,20);
            if(ready<0){if(error()==EINTR)continue;return false;}
            if(!ready)continue;
            if(p.revents&(POLLERR|POLLHUP|POLLNVAL))return false;
            if(!(p.revents&POLLOUT))continue;
            int error_code=0;socklen_t n=sizeof error_code;
            return fn<int(*)(int,int,int,void*,socklen_t*)>(RelayGetSockOpt)(fd,SOL_SOCKET,SO_ERROR,&error_code,&n)==0
                &&!error_code&&!stop.load()&&now_ms()<deadline;
        }
        return false;
    }
    bool connect_core(){
        const auto deadline=now_ms()+2000;
        reset_link(); // No previous connection's ACK or generation can escape.
        char key[64];std::size_t got=0;
        if(!read_regular(vintendo::music::relay::key_path,key,sizeof key,got,true)||got!=sizeof key)return false;
        fd=fn<int(*)(int,int,int)>(RelaySocket)(AF_INET,SOCK_STREAM,0);if(fd<0)return false;
        const int one=1;
        auto option=fn<int(*)(int,int,int,const void*,socklen_t)>(RelaySetSockOpt);
#ifdef SO_NOSIGPIPE
        if(option(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof one))return false;
#endif
        if(option(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof one))return false;
        sockaddr_in address{};address.sin_family=AF_INET;
        // Network order constants, avoiding new htons/htonl imports in the blob.
        auto* port=reinterpret_cast<unsigned char*>(&address.sin_port);
        port[0]=vintendo::music::relay::port>>8;port[1]=vintendo::music::relay::port&255;
        auto* ip=reinterpret_cast<unsigned char*>(&address.sin_addr);ip[0]=127;ip[3]=1;
        if(!connect_socket(reinterpret_cast<sockaddr*>(&address),sizeof address,deadline))return false;
        std::uint8_t hello[vintendo::music::relay::hello_size]{};
        vintendo::music::relay::make_hello(key,hello);
        std::memcpy(tx,hello,sizeof hello);tx_len=sizeof hello;
        char ack[2]{};unsigned have=0;
        while(!stop.load()&&now_ms()<deadline&&(have<2||tx_len)){
            if(!flush())return false;
            auto n=fn<Recv>(RelayRecv)(fd,ack+have,2-have,MSG_DONTWAIT);
            if(n>0)have+=unsigned(n);
            else if(!n)return false;
            else if(error()!=EAGAIN&&error()!=EWOULDBLOCK&&error()!=EINTR)return false;
            if(have<2){pollfd p{fd,short(POLLIN|(tx_len?POLLOUT:0)),0};fn<Poll>(RelayPoll)(&p,1,20);}
        }
        if(have!=2||!vintendo::music::relay::valid_ack(ack)||stop.load())return false;
        note("RELAY connected");return report();
    }
    void pump_intro_audio(){
        static constexpr const char* kIntroPcm="/user/data/vintendo-native-ui/music/assets/intro.pcm";
        int pfd=open(kIntroPcm,O_RDONLY);
        if(pfd<0){vintendo::music::relay::intro_audio_active.store(false,std::memory_order_release);return;}
        (void)fn<int(*)()>(AudioOutInit)();
        int handle=fn<Open>(AudioOutOpen)(0xff,0,0,256,48000,1);
        if(handle<0){close(pfd);vintendo::music::relay::intro_audio_active.store(false,std::memory_order_release);return;}
        std::int16_t buf[512];
        while(!stop.load()&&vintendo::music::relay::intro_audio_active.load(std::memory_order_acquire)&&!(wanted&1)){
            std::size_t got=0;
            while(got<sizeof buf){
                const ssize_t n=read(pfd,reinterpret_cast<char*>(buf)+got,sizeof buf-got);
                if(n<=0)break;
                got+=std::size_t(n);
            }
            if(!got)break;
            if(got<sizeof buf)std::memset(reinterpret_cast<char*>(buf)+got,0,sizeof buf-got);
            if(fn<Output>(AudioOutOutput)(handle,buf)<0)break;
        }
        (void)fn<Close>(AudioOutClose)(handle);
        close(pfd);
        vintendo::music::relay::intro_audio_active.store(false,std::memory_order_release);
    }
    void run(){
        note("RELAY thread start");last_log=now_ms();
        while(!stop.load()){
            if(fd<0){
                if(!connect_core()){
                    if(fd>=0)close(fd);fd=-1;tx_len=0;
                    for(unsigned i=0;i<50&&!stop.load();i++)usleep(20000);
                    continue;
                }
            }
            bool ok=read_frames()&&update_audio()&&flush();
            if(ok){
                if(out<0&&!(wanted&1)&&vintendo::music::relay::intro_audio_active.load(std::memory_order_acquire)){
                    pump_intro_audio();
                    continue;
                }
                // Exactly one playback and one capture grain per pass.
                std::int16_t playback[512],mic[256];
                if(out>=0){const bool primed=audio.primed;
                    if(!audio.render(playback))++underruns;
                    if(!primed&&audio.primed)++primes;
#if defined(OVERLAY_APP_VINTENDO)
                    // Analyze the same decoded PCM frames that are handed to
                    // AudioOut; the callback publishes bounded levels only.
                    oui::app::on_audio_pcm(playback,256);
#endif
                    ok=write_playback(playback);}
                if(in>=0&&(wanted&2)){int rc=fn<Input>(AudioInInput)(in,mic);
                    if(rc<0){++mic_errors;unavailable=true;mic_retry_at=now_ms()+2000;note("RELAY AudioIn read rc=0x%x",unsigned(rc));
                        close_mic();
                        wanted&=~2u;ok=report()&&ok;}
                    else{++mic_grains;ok=send_frame('M',0,mic,sizeof mic)&&ok;}}
                if(out<0&&in<0){pollfd p{fd,short(POLLIN|(tx_len?POLLOUT:0)),0};if(fn<Poll>(RelayPoll)(&p,1,20)<0&&error()!=EINTR)ok=false;}
            }
            if(now_ms()-last_log>=5000){
                note("RELAY grains=%llu underruns=%llu primes=%llu queue=%u ratio_q16=%u mic=%llu errors=%llu",
                    (unsigned long long)grains,(unsigned long long)underruns,(unsigned long long)primes,audio.count,audio.ratio(),
                    (unsigned long long)mic_grains,(unsigned long long)mic_errors);
                std::uint8_t telemetry[12];
                const std::uint32_t values[]={std::uint32_t(underruns),std::uint32_t(primes),audio.count};
                for(unsigned i=0;i<3;i++)for(unsigned b=0;b<4;b++)telemetry[4*i+b]=std::uint8_t(values[i]>>(8*b));
                ok=send_frame('T',0,telemetry,sizeof telemetry)&&ok;
                hook_diag::report(note); // relay thread only; hooks never log diagnostics
                grains=underruns=primes=mic_grains=mic_errors=0;last_log=now_ms();
            }
            if(!ok){close_audio();close(fd);fd=-1;reset_link();note("RELAY disconnected");
                for(unsigned i=0;i<50&&!stop.load();i++)usleep(20000);}
        }
        close_audio();
        if(fd>=0)close(fd);fd=-1;done.store(true,std::memory_order_release);
    }
    static void* entry(void* context){static_cast<RelayWorker*>(context)->run();return nullptr;}
    void start(){
        if(started)return; // A timed-out worker still owns this static context.
        for(unsigned i=AudioOutInit;i<PadGetHandle;i++)if(i!=AudioOutGetPortState&&i!=AudioOutOutputs&&!request.functions[i]){
            note("RELAY thread skipped missing %s",symbols[i]);return;}
        int rc=fn<int(*)(pthread_t*,const pthread_attr_t*,void*(*)(void*),void*)>(RelayThreadCreate)(&thread,nullptr,entry,this);
        started=rc==0;note("RELAY thread create rc=%d",rc);
    }
    bool finish(){
        if(!started)return true;
        stop.store(true);
        for(unsigned i=0;i<100&&!done.load(std::memory_order_acquire);i++)usleep(20000);
        if(done.load(std::memory_order_acquire)){
            const int rc=fn<int(*)(pthread_t,void**)>(RelayThreadJoin)(thread,nullptr);
            note("RELAY thread join rc=%d",rc);if(rc==0)started=false;return rc==0;
        }
        note("RELAY thread stop timed out; static context retained until ShellUI restart");
        return false;
    }
};
static RelayWorker relay_worker;
