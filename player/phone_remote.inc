// SPDX-License-Identifier: AGPL-3.0-or-later
// Phone remote: a small LAN web page that controls this player. Included by
// musicd.cpp inside its anonymous namespace, after the command code it reuses.
//
//  - Runs on its own thread, so a slow phone never delays VMT1 or the audio.
//  - Only private/loopback peers are accepted, and every /api call needs the
//    key that is in the QR code (after '#', so browsers never send it in a URL).
//  - Optional: if it cannot start, the player works exactly as before.

constexpr std::size_t kPhoneRequestMax=8192,kPhonePictureMax=8u*1024u*1024u;
constexpr unsigned kPhonePage=60;
char g_phone_key[17]{};
std::atomic<bool> g_cc_lyrics{true};

bool load_phone_key(){
    char path[320];std::snprintf(path,sizeof path,"%s/phone.key",g_runtime_root);
    char key[17]{};
    int fd=::open(path,O_RDONLY|O_NOFOLLOW);
    if(fd>=0){
        const bool ok=::read(fd,key,16)==16&&std::strspn(key,"0123456789abcdef")==16;::close(fd);
        if(ok){std::memcpy(g_phone_key,key,sizeof key);return true;}
        (void)::unlink(path);
    }
    std::uint8_t raw[8];::arc4random_buf(raw,sizeof raw);
    for(unsigned i=0;i<8;i++)std::snprintf(key+i*2,3,"%02x",raw[i]);
    fd=::open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(fd<0)return false;
    const bool ok=write_file_all(fd,key,16);
    if(::close(fd)!=0||!ok){(void)::unlink(path);return false;}
    std::memcpy(g_phone_key,key,sizeof key);return true;
}
bool phone_write_file(const char* path,const std::string& data){
    char part[400];std::snprintf(part,sizeof part,"%s.part",path);
    FILE* file=std::fopen(part,"wb");if(!file)return false;
    const bool written=std::fwrite(data.data(),1,data.size(),file)==data.size();
    if(std::fclose(file)!=0||!written||std::rename(part,path)!=0){(void)::unlink(part);return false;}
    (void)::chmod(path,0644);return true;
}
// The PS5's LAN address: connecting a UDP socket picks the route and sends nothing.
bool phone_lan_ip(char out[16]){
    const int fd=::socket(AF_INET,SOCK_DGRAM,0);if(fd<0)return false;
    sockaddr_in to{};to.sin_family=AF_INET;to.sin_port=htons(9);(void)::inet_pton(AF_INET,"192.0.2.1",&to.sin_addr);
    sockaddr_in mine{};socklen_t size=sizeof mine;
    const bool ok=::connect(fd,reinterpret_cast<sockaddr*>(&to),sizeof to)==0&&
        ::getsockname(fd,reinterpret_cast<sockaddr*>(&mine),&size)==0&&mine.sin_addr.s_addr!=0&&
        ::inet_ntop(AF_INET,&mine.sin_addr,out,16);
    ::close(fd);return ok;
}
// Publishes <runtime>/art/phone.txt (address, then QR picture) for the card.
void phone_announce(char last[16]){
    char ip[16]{};if(!phone_lan_ip(ip))ip[0]=0;
    if(!std::strcmp(ip,last))return;
    std::snprintf(last,16,"%s",ip);
    char dir[320],info[340];std::snprintf(dir,sizeof dir,"%s/art",g_runtime_root);(void)::mkdir(dir,0755);
    std::snprintf(info,sizeof info,"%s/phone.txt",dir);
    if(!ip[0]){(void)::unlink(info);log_line("phone remote: no network address");return;}
    char address[48],url[80],picture[360];
    std::snprintf(address,sizeof address,"http://%s:%u",ip,unsigned(g_phone_port));
    std::snprintf(url,sizeof url,"%s/#%s",address,g_phone_key);
    std::snprintf(picture,sizeof picture,"%s/phone-%08x.png",dir,track_hash(url));
    vintendo::qr::Code code;
    if(!vintendo::qr::encode(url,code)||!phone_write_file(picture,vintendo::qr::png(code))||
       !phone_write_file(info,std::string(address)+"\n"+picture+"\n")){
        (void)::unlink(info);last[0]=0;log_line("phone remote: QR picture failed");return;}
    char line[128];std::snprintf(line,sizeof line,"phone remote ready at %s",address);log_line(line);
}
bool phone_peer_allowed(const sockaddr_in& peer){
    const std::uint32_t a=ntohl(peer.sin_addr.s_addr);
    return (a>>24)==127||(a>>24)==10||(a>>20)==0xAC1||(a>>16)==0xC0A8||(a>>16)==0xA9FE;
}

// ---- JSON / HTTP helpers ----
void json_text(std::string& out,const char* value){
    out.push_back('"');
    for(const char* s=value;*s;++s){
        const unsigned char c=static_cast<unsigned char>(*s);
        if(c=='"'||c=='\\'){out.push_back('\\');out.push_back(*s);}
        else if(c<0x20){char code[8];std::snprintf(code,sizeof code,"\\u%04x",c);out+=code;}
        else out.push_back(*s);
    }
    out.push_back('"');
}
void json_field(std::string& out,const char* name,const char* value){
    out+=out.empty()||out.back()=='{'?"\"":",\"";out+=name;out+="\":";json_text(out,value);
}
void json_field(std::string& out,const char* name,std::uint64_t value){
    out+=out.empty()||out.back()=='{'?"\"":",\"";out+=name;out+="\":";out+=std::to_string(value);
}
int hex_value(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
std::string phone_param(const std::string& query,const char* name){
    const std::string want=std::string(name)+"=";
    for(std::size_t at=0;at<query.size();){
        std::size_t end=query.find('&',at);if(end==std::string::npos)end=query.size();
        if(query.compare(at,want.size(),want)==0){
            std::string out;
            for(std::size_t i=at+want.size();i<end;i++){
                if(query[i]=='%'&&i+2<end&&hex_value(query[i+1])>=0&&hex_value(query[i+2])>=0){
                    const char c=static_cast<char>(hex_value(query[i+1])*16+hex_value(query[i+2]));i+=2;
                    if(c)out.push_back(c);
                }else out.push_back(query[i]=='+'?' ':query[i]);
            }
            return out;
        }
        at=end+1;
    }
    return {};
}
void phone_reply_cached(int fd,const char* status,const char* type,const std::string& body,bool cache){
    char head[640];
    const int n=std::snprintf(head,sizeof head,
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: %s\r\n"
        "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
        "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
        "connect-src 'self'; img-src 'self' blob: data:\r\nConnection: close\r\n\r\n",
        status,type,body.size(),cache?"private, max-age=3600":"no-store");
    if(n>0&&std::size_t(n)<sizeof head&&write_all(fd,head,std::size_t(n)))(void)write_all(fd,body.data(),body.size());
    (void)::shutdown(fd,SHUT_WR);
}
void phone_reply(int fd,const char* status,const char* type,const std::string& body){
    phone_reply_cached(fd,status,type,body,false);
}
void phone_json(int fd,const std::string& body){phone_reply(fd,"200 OK","application/json; charset=utf-8",body);}
void phone_fail(int fd,const char* status,const char* message){
    std::string body="{";json_field(body,"error",message);body+="}";
    phone_reply(fd,status,"application/json; charset=utf-8",body);
}
bool phone_send_picture(int fd,const char* path,bool cache){
    struct stat st{};std::string data;bool png=false;
    const int in=::open(path,O_RDONLY);
    if(in>=0&&::fstat(in,&st)==0&&S_ISREG(st.st_mode)&&st.st_size>0&&std::size_t(st.st_size)<=kPhonePictureMax){
        data.resize(std::size_t(st.st_size));std::size_t got=0;
        while(got<data.size()){const ssize_t n=::read(in,&data[got],data.size()-got);if(n<=0)break;got+=std::size_t(n);}
        data.resize(got);
    }
    if(in>=0)::close(in);
    if(data.empty()||!vintendo::music::art::picture_magic(reinterpret_cast<const std::uint8_t*>(data.data()),data.size(),&png))
        return false;
    phone_reply_cached(fd,"200 OK",png?"image/png":"image/jpeg",data,cache);
    return true;
}
void phone_picture(int fd,const char* path){
    if(!phone_send_picture(fd,path,false))phone_fail(fd,"404 Not Found","No picture");
}

// ---- API ----
void phone_status(int fd){
    ipc::Status s{};pthread_mutex_lock(&g_mutex);s=g_status;pthread_mutex_unlock(&g_mutex);
    static constexpr const char* states[]{"unavailable","stopped","loading","playing","paused","error"};
    const auto state=static_cast<unsigned>(s.playback);
    std::string out="{";
    json_field(out,"state",states[state<6?state:0]);
    json_field(out,"id",s.track_id);json_field(out,"title",s.title);json_field(out,"artist",s.artist);json_field(out,"album",s.album);
    json_field(out,"error",s.error);json_field(out,"line",s.lyric_line);json_field(out,"prev",s.lyric_previous);json_field(out,"next",s.lyric_next);
    json_field(out,"pos",s.position_ms);json_field(out,"dur",s.duration_ms);
    json_field(out,"vol",s.independent_volume);json_field(out,"shuffle",s.shuffle);
    json_field(out,"repeat",static_cast<unsigned>(s.repeat));json_field(out,"lyrics",static_cast<unsigned>(s.lyrics_state));
    char cover[12]{};if(s.artwork_path[0])std::snprintf(cover,sizeof cover,"%08x",track_hash(s.artwork_path));
    json_field(out,"cover",cover);json_field(out,"queue",s.queue_count);out+="}";phone_json(fd,out);
}
void phone_result(int fd,const ipc::Result& result){
    if(result.code){phone_fail(fd,"409 Conflict",result.message);return;}
    phone_json(fd,"{\"ok\":1}");
}
void phone_command(int fd,const std::string& query){
    const std::string op=phone_param(query,"op");
    const unsigned long long value=std::strtoull(phone_param(query,"v").c_str(),nullptr,10);
    ipc::Request payload{};payload.value=static_cast<std::uint32_t>(value>0xffffffffULL?0xffffffffULL:value);
    ipc::Operation operation;
    if(op=="play")operation=ipc::Operation::Play;
    else if(op=="pause")operation=ipc::Operation::Pause;
    else if(op=="toggle")operation=ipc::Operation::TogglePlayback;
    else if(op=="next")operation=ipc::Operation::Next;
    else if(op=="previous")operation=ipc::Operation::Previous;
    else if(op=="volume")operation=ipc::Operation::SetVolume;
    else if(op=="shuffle")operation=ipc::Operation::SetShuffle;
    else if(op=="repeat")operation=ipc::Operation::SetRepeat;
    else if(op=="refresh")operation=ipc::Operation::RefreshLibrary;
    else if(op=="cc_lyrics"){g_cc_lyrics.store(value!=0,std::memory_order_release);phone_json(fd,"{\"ok\":1}");return;}
    else if(op=="seek"){operation=ipc::Operation::Seek;payload.position_ms=value>86400000ULL?86400000ULL:value;}
    else{phone_fail(fd,"400 Bad Request","Unknown command");return;}
    phone_result(fd,apply_command(operation,payload));
}
// One folder listing is kept so scrolling and playing do not re-read the share.
struct PhoneFolder { bool valid=false;std::string path;std::uint64_t at_ms=0;
    std::vector<SmbBrowseEntry> entries;std::vector<LibraryTrack> tracks; };
bool phone_folder(PhoneFolder& cache,const std::string& path,std::uint64_t max_age_ms){
    if(cache.valid&&cache.path==path&&mono_ms()-cache.at_ms<max_age_ms)return true;
    cache=PhoneFolder{};
    if(!list_smb_folder(path.c_str(),path.size(),cache.entries,cache.tracks))return false;
    cache.valid=true;cache.path=path;cache.at_ms=mono_ms();return true;
}
void phone_browse(int fd,const std::string& query,PhoneFolder& cache){
    const std::string kind=phone_param(query,"kind"),q=phone_param(query,"q"),filter=phone_param(query,"f");
    const unsigned long page=std::strtoul(phone_param(query,"page").c_str(),nullptr,10);
    if(q.size()>=256||page>100000){phone_fail(fd,"400 Bad Request","Bad request");return;}
    std::string out="{";
    if(kind=="folders"){
        // Page 0 re-reads the share; later pages continue the same listing.
        if(!phone_folder(cache,q,page||!filter.empty()?120000:3000)){phone_fail(fd,"502 Bad Gateway","The music share did not answer");return;}
        std::vector<const SmbBrowseEntry*> shown;
        for(const auto& e:cache.entries)if(text_matches(e.title,filter.c_str()))shown.push_back(&e);
        json_field(out,"total",shown.size());out+=",\"items\":[";
        std::vector<std::string> wanted;
        const std::size_t start=std::size_t(page)*kPhonePage;
        for(std::size_t i=start;i<shown.size()&&i<start+kPhonePage;i++){
            const auto& e=*shown[i];
            if(i>start)out+=",";
            out+="{";json_field(out,"t",e.folder?e.title:e.track.title);
            if(e.folder){
                const auto key=ipc::folder_art_key(e.path);
                char art[20];std::snprintf(art,sizeof art,"%016llx",static_cast<unsigned long long>(key));
                json_field(out,"q",e.path);json_field(out,"art",art);
                if(!folder_art_cached(key))wanted.emplace_back(e.path);
            }else{json_field(out,"id",e.track.id);json_field(out,"s",e.track.artist);}
            out+="}";
        }
        out+="]";
        json_field(out,"more",std::uint64_t(start+kPhonePage<shown.size()));out+="}";
        queue_folder_art(wanted,false);
        phone_json(fd,out);return;
    }
    ipc::Header request{};ipc::Request payload{};ipc::Page result{};
    ipc::Operation op=kind=="artists"?ipc::Operation::BrowseArtists:kind=="albums"?ipc::Operation::BrowseAlbums:
        kind=="playlists"?ipc::Operation::BrowsePlaylists:ipc::Operation::BrowseTracks;
    request.operation=static_cast<std::uint16_t>(op);payload.page=static_cast<std::uint32_t>(page);
    std::snprintf(payload.query,sizeof payload.query,"%s",(q.empty()?filter:q).c_str());
    make_browse_page(request,payload,result);
    json_field(out,"total",result.header.total);out+=",\"items\":[";
    for(unsigned i=0;i<result.header.count;i++){
        const auto& item=result.items[i];if(i)out+=",";
        out+="{";json_field(out,"t",item.title);json_field(out,"s",item.subtitle);
        if(op==ipc::Operation::BrowseTracks)json_field(out,"id",item.id);
        else if(op==ipc::Operation::BrowsePlaylists)json_field(out,"q",(std::string("p:")+item.id).c_str());
        else json_field(out,"q",item.title);
        out+="}";
    }
    out+="]";
    json_field(out,"more",std::uint64_t(result.header.offset+result.header.count<result.header.total&&result.header.count));
    out+="}";phone_json(fd,out);
}
void phone_play(int fd,const std::string& query,PhoneFolder& cache){
    const std::string q=phone_param(query,"q"),id=phone_param(query,"id");
    ipc::Result result{};
    if(phone_param(query,"kind")=="folders"){
        if(q.size()>=256||!phone_folder(cache,q,600000)){phone_fail(fd,"502 Bad Gateway","The music share did not answer");return;}
        if(cache.tracks.empty()){phone_fail(fd,"409 Conflict","No tracks in this folder");return;}
        pthread_mutex_lock(&g_mutex);
        result.code=queue_folder_tracks(cache.tracks,id.empty()?cache.tracks[0].id:id.c_str());
        pthread_cond_broadcast(&g_changed);pthread_mutex_unlock(&g_mutex);
        std::snprintf(result.message,sizeof result.message,"Track was not found");
    }else{
        ipc::Request payload{};
        if(id.empty()||id.size()>=sizeof payload.item_id){phone_fail(fd,"400 Bad Request","Bad track");return;}
        std::snprintf(payload.item_id,sizeof payload.item_id,"%s",id.c_str());
        if(q.compare(0,2,"p:")==0)std::snprintf(payload.query,sizeof payload.query,"%s",q.c_str());
        result=apply_command(ipc::Operation::PlayTrack,payload);
    }
    phone_result(fd,result);
}
bool phone_key_equals(const char* value,std::size_t len){
    if(len!=16)return false;
    unsigned diff=0;
    for(unsigned i=0;i<16;i++)diff|=static_cast<unsigned char>(value[i])^static_cast<unsigned char>(g_phone_key[i]);
    return diff==0;
}
bool phone_header_key_ok(const std::string& head,const char* header_line,std::size_t header_len){
    for(std::size_t at=0;(at=head.find("\r\n",at))!=std::string::npos;at+=2){
        if(::strncasecmp(head.c_str()+at,header_line,header_len))continue;
        std::size_t v=at+header_len;while(v<head.size()&&head[v]==' ')++v;
        return v+18<=head.size()&&phone_key_equals(head.c_str()+v,16)&&head.compare(v+16,2,"\r\n")==0;
    }
    return false;
}
bool phone_authorized(const std::string& head){
    static constexpr char name[]="\r\nx-vintendo-key:";
    return phone_header_key_ok(head,name,sizeof name-1);
}
bool card_authorized(const std::string& head){
    static constexpr char name[]="\r\nx-playpod-card:";
    return phone_header_key_ok(head,name,sizeof name-1);
}
std::size_t phone_content_length(const std::string& head){
    static constexpr char name[]="\r\ncontent-length:";
    for(std::size_t at=0;(at=head.find("\r\n",at))!=std::string::npos;at+=2){
        if(::strncasecmp(head.c_str()+at,name,sizeof name-1))continue;
        std::size_t v=at+sizeof name-1;while(v<head.size()&&head[v]==' ')++v;
        const unsigned long len=std::strtoul(head.c_str()+v,nullptr,10);
        return len>4096?4096:std::size_t(len);
    }
    return 0;
}
void card_status(int fd){
    ipc::Status s{};pthread_mutex_lock(&g_mutex);s=g_status;pthread_mutex_unlock(&g_mutex);
    static constexpr const char* states[]{"unavailable","stopped","loading","playing","paused","error"};
    static constexpr const char* sources[]{"none","internal","usb","smb","airplay"};
    const auto state=static_cast<unsigned>(s.playback),src=static_cast<unsigned>(s.source);
    std::string out="{";
    json_field(out,"state",states[state<6?state:0]);
    json_field(out,"source",sources[src<5?src:0]);
    json_field(out,"id",s.track_id);json_field(out,"title",s.title);json_field(out,"artist",s.artist);json_field(out,"album",s.album);
    json_field(out,"line",s.lyric_line);json_field(out,"prev",s.lyric_previous);json_field(out,"next",s.lyric_next);
    json_field(out,"lyrics",static_cast<unsigned>(s.lyrics_state));
    json_field(out,"cc_lyrics",static_cast<std::uint64_t>(g_cc_lyrics.load(std::memory_order_acquire)?1:0));
    json_field(out,"pos",s.position_ms);json_field(out,"dur",s.duration_ms);
    json_field(out,"vol",s.independent_volume);json_field(out,"shuffle",s.shuffle);
    json_field(out,"repeat",static_cast<unsigned>(s.repeat));
    json_field(out,"airplay",static_cast<std::uint64_t>(s.airplay));
    json_field(out,"rev",s.status_revision);
    char cover[16]{};
    if(s.artwork_path[0])std::snprintf(cover,sizeof cover,"%08x",track_hash(s.artwork_path));
    else std::snprintf(cover,sizeof cover,"%s",s.source==ipc::Source::Stream?"airplay":"default");
    json_field(out,"cover",cover);
    json_field(out,"queue",s.queue_count);
    out+="}";
    phone_json(fd,out);
}
void card_icon(int fd){
    char icon_path[384];
    std::snprintf(icon_path,sizeof icon_path,"%s/music/assets/icon-playpod.png",g_runtime_root);
    if(phone_send_picture(fd,icon_path,true))return;
    std::snprintf(icon_path,sizeof icon_path,"%s/assets/icon-playpod.png",g_runtime_root);
    if(phone_send_picture(fd,icon_path,true))return;
    phone_fail(fd,"404 Not Found","No icon");
}
void card_bg(int fd){
    char bg_path[384];
    std::snprintf(bg_path,sizeof bg_path,"%s/music/assets/card-bg.png",g_runtime_root);
    if(phone_send_picture(fd,bg_path,true))return;
    std::snprintf(bg_path,sizeof bg_path,"%s/assets/card-bg.png",g_runtime_root);
    if(phone_send_picture(fd,bg_path,true))return;
    phone_fail(fd,"404 Not Found","No background");
}
void card_art(int fd){
    char art[sizeof g_status.artwork_path]{};ipc::Source src=ipc::Source::None;
    pthread_mutex_lock(&g_mutex);
    std::snprintf(art,sizeof art,"%s",g_status.artwork_path);src=g_status.source;
    pthread_mutex_unlock(&g_mutex);
    if(art[0]&&phone_send_picture(fd,art,true))return;
    char fallback[384];
    std::snprintf(fallback,sizeof fallback,"%s/music/assets/icon-playpod.png",g_runtime_root);
    if(phone_send_picture(fd,fallback,true))return;
    const char* icon=src==ipc::Source::Stream?"icon-airplay.png":"icon-note.png";
    std::snprintf(fallback,sizeof fallback,"%s/music/assets/%s",g_runtime_root,icon);
    if(phone_send_picture(fd,fallback,true))return;
    std::snprintf(fallback,sizeof fallback,"%s/assets/%s",g_runtime_root,icon);
    if(phone_send_picture(fd,fallback,true))return;
    phone_fail(fd,"404 Not Found","No picture");
}
void card_log_append(int fd,const std::string& body){
    char path[360];std::snprintf(path,sizeof path,"%s/cc-card.log",g_runtime_root);
    struct stat st{};
    if(::stat(path,&st)==0&&st.st_size>256*1024){
        char old[368];std::snprintf(old,sizeof old,"%s.old",path);
        (void)::rename(path,old);
    }
    FILE* f=std::fopen(path,"a");
    if(f){
        const std::size_t n=body.size()>2048?2048:body.size();
        std::fprintf(f,"[%llu] ",static_cast<unsigned long long>(mono_ms()));
        if(n)(void)std::fwrite(body.data(),1,n,f);
        if(!n||body[n-1]!='\n')std::fputc('\n',f);
        std::fclose(f);
    }
    phone_json(fd,"{\"ok\":1}");
}
void phone_handle(int fd,const std::string& head,const std::string& body,bool loopback,PhoneFolder& cache){
    const std::size_t a=head.find(' '),b=a==std::string::npos?a:head.find(' ',a+1);
    if(b==std::string::npos||b>head.find("\r\n")){phone_fail(fd,"400 Bad Request","Bad request");return;}
    const std::string method=head.substr(0,a),target=head.substr(a+1,b-a-1);
    const std::size_t mark=target.find('?');
    const std::string path=target.substr(0,mark),query=mark==std::string::npos?std::string():target.substr(mark+1);
    const bool get=method=="GET",post=method=="POST";
    if(get&&path=="/"){phone_reply(fd,"200 OK","text/html; charset=utf-8",kPhoneHtml);return;}
    if(get&&path=="/icon.png"){card_icon(fd);return;}
    if(path.compare(0,6,"/card/")==0){
        if(!loopback){phone_fail(fd,"403 Forbidden","Loopback only");return;}
        if(get&&(path=="/card/art"||path=="/card/icon"||path=="/card/bg")){
            const std::string key=phone_param(query,"k");
            if(!phone_key_equals(key.c_str(),key.size())){phone_fail(fd,"401 Unauthorized","Unauthorized");return;}
            if(path=="/card/icon")card_icon(fd);
            else if(path=="/card/bg")card_bg(fd);
            else card_art(fd);
            return;
        }
        if(!card_authorized(head)){phone_fail(fd,"401 Unauthorized","Unauthorized");return;}
        if(get&&path=="/card/status")card_status(fd);
        else if(post&&path=="/card/cmd")phone_command(fd,query);
        else if(post&&path=="/card/log")card_log_append(fd,body);
        else phone_fail(fd,"404 Not Found","Not found");
        return;
    }
    if(path.compare(0,5,"/api/")){phone_fail(fd,"404 Not Found","Not found");return;}
    if(!phone_authorized(head)){phone_fail(fd,"401 Unauthorized","Scan the QR code on the TV");return;}
    if(get&&path=="/api/status")phone_status(fd);
    else if(get&&path=="/api/browse")phone_browse(fd,query,cache);
    else if(get&&path=="/api/cover"){
        char art[sizeof g_status.artwork_path]{};
        pthread_mutex_lock(&g_mutex);std::snprintf(art,sizeof art,"%s",g_status.artwork_path);pthread_mutex_unlock(&g_mutex);
        phone_picture(fd,art);
    }else if(get&&path.compare(0,9,"/api/art/")==0&&path.size()==25&&path.find_first_not_of("0123456789abcdef",9)==std::string::npos){
        const std::uint64_t key=std::strtoull(path.c_str()+9,nullptr,16);char file[384];struct stat st{};
        folder_art_file(key,false,file,sizeof file);
        if(::stat(file,&st)!=0)folder_art_file(key,true,file,sizeof file);
        phone_picture(fd,file);
    }else if(post&&path=="/api/cmd")phone_command(fd,query);
    else if(post&&path=="/api/play")phone_play(fd,query,cache);
    else phone_fail(fd,"404 Not Found","Not found");
}

struct PhoneConn { int fd;std::uint64_t opened_ms;bool loopback;std::string in; };
int phone_listen(){
    const int fd=::socket(AF_INET,SOCK_STREAM,0);if(fd<0)return -1;
    int yes=1;(void)::setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(g_phone_port);address.sin_addr.s_addr=htonl(INADDR_ANY);
    if(::bind(fd,reinterpret_cast<sockaddr*>(&address),sizeof address)||::listen(fd,16)){
        char line[96];std::snprintf(line,sizeof line,"phone remote: port %u unavailable errno=%d",unsigned(g_phone_port),errno);
        log_line(line);::close(fd);return -1;}
    return fd;
}
void* phone_main(void*){
    if(!load_phone_key()){log_line("phone remote off: key unavailable");return nullptr;}
    int listener=-1;char ip[16]{"-"};
    std::uint64_t next_listen=0,next_announce=0;
    std::vector<PhoneConn> conns;PhoneFolder cache;std::vector<char> buffer(4096);
    while(!g_stop.load(std::memory_order_acquire)){
        const std::uint64_t now=mono_ms();
        if(listener<0&&now>=next_listen){next_listen=now+5000;listener=phone_listen();}
        if(listener>=0&&now>=next_announce){next_announce=now+10000;phone_announce(ip);}
        std::vector<pollfd> events;
        for(const auto& c:conns)events.push_back({c.fd,POLLIN,0});
        if(listener>=0)events.push_back({listener,POLLIN,0});
        if(events.empty()){timespec nap{0,200000000};(void)::nanosleep(&nap,nullptr);continue;}
        const int ready=::poll(events.data(),static_cast<nfds_t>(events.size()),200);
        if(ready<0&&errno!=EINTR){timespec nap{0,200000000};(void)::nanosleep(&nap,nullptr);}
        const std::size_t existing=conns.size();
        for(std::size_t i=0;i<existing;i++){
            auto& c=conns[i];bool done=mono_ms()-c.opened_ms>10000;
            if(ready>0&&events[i].revents){
                const ssize_t n=::recv(c.fd,buffer.data(),buffer.size(),MSG_DONTWAIT);
                if(n>0){
                    c.in.append(buffer.data(),std::size_t(n));
                    const std::size_t end=c.in.find("\r\n\r\n");
                    if(end!=std::string::npos){
                        const std::string head=c.in.substr(0,end+4);
                        const std::size_t want=phone_content_length(head);
                        if(c.in.size()>=end+4+want){
                            phone_handle(c.fd,head,c.in.substr(end+4,want),c.loopback,cache);done=true;
                        }else if(c.in.size()>kPhoneRequestMax+4096)done=true;
                    }else if(c.in.size()>kPhoneRequestMax)done=true;
                }else if(n==0||(errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR))done=true;
            }
            if(done){::close(c.fd);c.fd=-1;}
        }
        conns.erase(std::remove_if(conns.begin(),conns.end(),[](const PhoneConn& c){return c.fd<0;}),conns.end());
        if(listener>=0&&ready>0&&events.back().revents){
            if(events.back().revents&(POLLERR|POLLHUP|POLLNVAL)){::close(listener);listener=-1;continue;}
            sockaddr_in peer{};socklen_t size=sizeof peer;
            const int fd=::accept(listener,reinterpret_cast<sockaddr*>(&peer),&size);
            if(fd>=0){
                if(conns.size()>=24||!phone_peer_allowed(peer))::close(fd);
                else{
                    timeval timeout{3,0};(void)::setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof timeout);
                    int one=1;(void)::setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof one);
#ifdef SO_NOSIGPIPE
                    (void)::setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof one);
#endif
                    const bool loopback=(ntohl(peer.sin_addr.s_addr)>>24)==127;
                    conns.push_back({fd,mono_ms(),loopback,{}});
                }
            }else if(errno==EBADF||errno==EINVAL||errno==ENOTSOCK){::close(listener);listener=-1;}
        }
    }
    for(const auto& c:conns)::close(c.fd);
    if(listener>=0)::close(listener);
    char info[340];std::snprintf(info,sizeof info,"%s/art/phone.txt",g_runtime_root);(void)::unlink(info);
    return nullptr;
}
