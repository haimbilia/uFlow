#include "media_plugin_vm.hpp"
#include "saved_file.hpp"
#include "../vendor/picojson/picojson.h"
#include <curl/curl.h>
#include "plugin_artwork.hpp"
#ifdef __WIIU__
#include "plugin_dns.hpp"
#include <nn/ac/ac_cpp.h>
#endif
#include <zlib.h>
#include <chrono>
#include <cctype>
#include <fcntl.h>
#include <unistd.h>

namespace UFlowPlugins {
namespace fs=std::filesystem;
static std::vector<fs::path> Packages(const fs::path &dir) {
    std::vector<fs::path> paths;std::error_code ec;
    for(fs::directory_iterator it(dir,ec),end;!ec && it!=end;it.increment(ec)){
        const auto &entry=*it;
        if(entry.path().extension()==".ufplugin" && fs::is_regular_file(entry.symlink_status(ec)))paths.push_back(entry.path());
    }
    std::sort(paths.begin(),paths.end());return paths;
}
static bool Write(const fs::path &dest,const std::string &data,bool replace) {
    fs::create_directories(dest.parent_path());const auto tmp=dest.string()+".plugin-part";
    std::ofstream out(tmp,std::ios::binary|std::ios::trunc);out.write(data.data(),data.size());out.close();
    if(!out){std::remove(tmp.c_str());throw std::runtime_error("Could not write to SD");}
    if(replace){
        if(SavedFile::Commit(tmp,dest.string()))return true;
    }else{
        // Reserve a missing filename. Another provider or user file always wins.
        int fd=::open(dest.string().c_str(),O_CREAT|O_EXCL|O_WRONLY,0666);
        if(fd<0 && errno==EEXIST){std::remove(tmp.c_str());return false;}
        if(fd>=0){
            ::close(fd);
            if(SavedFile::Commit(tmp,dest.string()))return true;
            std::remove(dest.string().c_str());
        }
    }
    std::remove(tmp.c_str());throw std::runtime_error("Could not publish SD file");
}
Store::Store(fs::path app):root(app/"plugins"),inbox(app/"plugin-inbox") {}
std::vector<Package> Store::Installed()const {
    std::vector<Package> result;
    for(const auto &path:Packages(root)){
        try {
            VM vm(ReadPackage(path));auto p=vm.info;if(path.stem()!=p.id)continue;p.path=path;
            auto in=SavedFile::Open((root/(p.id+".cfg")).string());std::string line;
            while(std::getline(in,line))for(auto &t:p.settings){
                if(line==t.id+"=1")t.enabled=true;
                if(line==t.id+"=0")t.enabled=false;
            }
            result.push_back(std::move(p));
        }catch(const std::exception&){/* An invalid package cannot register actions. */}
    }
    return result;
}
std::vector<fs::path> Store::Inbox()const {fs::create_directories(inbox);return Packages(inbox);}
Package Store::Install(const fs::path &source) {
    Require(source.parent_path()==inbox && source.extension()==".ufplugin" && fs::is_regular_file(fs::symlink_status(source)),"Select a plugin from the inbox");
    auto data=ReadPackage(source);VM vm(data);auto p=vm.info;p.path=root/(p.id+".ufplugin");
    Write(p.path,data,true);return p;
}
void Store::Set(const Package &p,const std::string &key,bool value) {
    auto current=Installed();
    for(auto &pkg:current)if(pkg.id==p.id){
        std::string data;bool found=false;
        for(auto &t:pkg.settings){if(t.id==key){t.enabled=value;found=true;}data+=t.id+(t.enabled?"=1\n":"=0\n");}
        Require(found,"Unknown plugin setting");Write(root/(p.id+".cfg"),data,true);return;
    }
    throw std::runtime_error("Plugin is not installed");
}
void Store::Uninstall(const Package &p) {
    Require(p.path==root/(p.id+".ufplugin") && p.path.parent_path()==root,"Invalid plugin path");
    Require(fs::remove(p.path),"Plugin is not installed");
}
static PluginState ReadState(const fs::path &path) {
    PluginState state;
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    Require(in.is_open(),"Cannot open plugin state");
    const auto length=in.tellg();
    Require(length>=0 && length<=128*1024,"Invalid plugin state file");
    in.seekg(0);
    picojson::value data;
    Require(picojson::parse(data,in).empty() && data.is<picojson::object>(),"Invalid saved plugin state");
    const auto &fields=data.get<picojson::object>();
    Require(fields.size()<=48,"Invalid saved plugin state");
    size_t total=0;
    for(const auto &[key,value]:fields){
        Require(!key.empty() && key.size()<=48 && key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")==key.npos && value.is<std::string>(),"Invalid saved plugin field");
        const auto &text=value.get<std::string>();total+=key.size()+text.size();
        Require(text.size()<=2048 && total<=16384,"Invalid saved plugin value");
        state[key]=text;
    }
    return state;
}
static PluginState LoadState(const fs::path &file) {
    if(fs::exists(file))return ReadState(file);
    const fs::path staged=file.string()+".plugin-part",backup=file.string()+".bak";
    // On FAT the old file can already be in .bak when the process loses foreground.
    // A complete, validated staged record was written after the job claimed its commit.
    if(fs::is_regular_file(staged)){
        PluginState pending;
        bool valid=true;
        try{pending=ReadState(staged);}catch(const std::runtime_error&){valid=false;}
        if(valid){
            fs::rename(staged,file);
            return pending;
        }
    }
    return fs::is_regular_file(backup)?ReadState(backup):PluginState{};
}
ActionResult Store::RunAction(const Package &p,const std::string &id,const ActionContext &ctx,const std::string &choice,UtilityControl *job) const {
    Require(p.path==root/(p.id+".ufplugin") && p.path.parent_path()==root,"Invalid plugin path");
    VM vm(ReadPackage(p.path),std::chrono::steady_clock::time_point::max(),job?&job->cancel:nullptr);
    Require(vm.info.id==p.id,"Installed plugin changed");
    vm.info.settings=p.settings;
    const auto file=root/(p.id+".state.json");
    PluginState state=LoadState(file);
    const auto original=state;
    auto result=vm.Invoke(id,ctx,state,choice,job);
    if(job){
        auto phase=UtilityControl::Phase::Working;
        Require(job->phase.compare_exchange_strong(phase,UtilityControl::Phase::Committing),"Job cancelled");
    }
    if(state!=original){
        picojson::object fields;
        for(const auto &[key,value]:state)fields[key]=picojson::value(value);
        Write(file,picojson::value(fields).serialize(),true);
    }
    return result;
}
void ApplyLibraryRule(const Package &pkg,const std::string &id,bool filter,
                      const std::vector<GameEntry> &games,std::vector<size_t> &indices,
                      std::chrono::steady_clock::time_point deadline) {
    using Clock=std::chrono::steady_clock;
    deadline=std::min(deadline,Clock::now()+std::chrono::milliseconds(80));
    auto check=[&]{Require(Clock::now()<deadline,"Library refresh time limit");};
    check();VM vm(ReadPackage(pkg.path),deadline);Require(vm.info.id==pkg.id,"Installed plugin changed");
    vm.info.settings=pkg.settings;vm.PushRule(id,filter?"filters":"sorts",filter?"match":"key",filter?vm.info.filters:vm.info.sorts);
    std::vector<size_t> result;result.reserve(indices.size());
    if(filter){
        for(auto i:indices){vm.Evaluate(games.at(i));if(vm.Matches())result.push_back(i);}
    }else{
        using Key=decltype(vm.SortKey());
        std::vector<std::pair<Key,size_t>> keys;keys.reserve(indices.size());
        for(auto i:indices){
            vm.Evaluate(games.at(i));auto key=vm.SortKey();
            Require(keys.empty() || key.index()==keys.front().first.index(),"Sort keys must use one type");
            keys.emplace_back(std::move(key),i);
        }
        std::stable_sort(keys.begin(),keys.end(),[&](const auto &a,const auto &b){check();return a.first<b.first;});
        for(const auto &entry:keys)result.push_back(entry.second);
    }
    check();indices.swap(result);
}
std::string SubtitleRenderer::Render(const Package &p,const std::string &id,const GameEntry &game) {
    if(!vm){
        auto next=std::make_shared<VM>(ReadPackage(p.path));Require(next->info.id==p.id,"Installed plugin changed");
        next->info.settings=p.settings;next->PushRule(id,"subtitles","text",next->info.subtitles);
        vm=std::move(next);
    }
    vm->Evaluate(game);return vm->Subtitle();
}
UtilityJob::~UtilityJob(){Cancel();if(thread.joinable())thread.join();}
void UtilityJob::Cancel(){
    auto phase=UtilityControl::Phase::Working;
    if(control.phase.compare_exchange_strong(phase,UtilityControl::Phase::Cancelled))control.cancel=true;
}
bool UtilityJob::Retired(){
    if(Poll().busy)return false;
    if(thread.joinable())thread.join();
    return true;
}
UtilityJob::Status UtilityJob::Poll() const {std::lock_guard guard(mutex);return status;}
void UtilityJob::Start(Store store,Package pkg,std::string id,const ActionContext &ctx,std::string choice){
    Require(!Poll().busy,"Another utility job is running");
    if(thread.joinable())thread.join();
    std::vector<GameEntry> games;games.reserve(ctx.visible.size());
    for(auto i:ctx.visible){
        const auto &g=ctx.games.at(i);
        auto &copy=games.emplace_back();copy.name=g.name;copy.titleId=g.titleId;copy.libraryId=g.libraryId;
        copy.absolutePath=g.absolutePath;copy.folder=g.folder;copy.installedTitleId=g.installedTitleId;
        copy.publisher=g.publisher;copy.developer=g.developer;copy.genre=g.genre;copy.releaseYear=g.releaseYear;
        copy.players=g.players;copy.region=g.region;copy.favorite=g.favorite;copy.installed=g.installed;
    }
    control.cancel=false;control.phase=UtilityControl::Phase::Working;
    control.report=[this](int value,const std::string &message){
        std::lock_guard guard(mutex);status.percent=value;status.message=message;
    };
    {std::lock_guard guard(mutex);status={true,pkg.id,id,"Starting",0};}
    try{
        thread=std::thread([this,store=std::move(store),pkg=std::move(pkg),id=std::move(id),games=std::move(games),
                           selected=ctx.selected,language=ctx.language,choice=std::move(choice)](){
            std::string message;bool success=false;
            try{
                std::vector<size_t> indices(games.size());
                for(size_t i=0;i<indices.size();++i)indices[i]=i;
                auto result=store.RunAction(pkg,id,{games,indices,selected,language},choice,&control);
                message=result.message.empty()?"Job finished.":std::move(result.message);success=true;
            }catch(const std::exception &err){message=control.cancel?"Job cancelled.":err.what();}
            std::lock_guard guard(mutex);status.message=std::move(message);if(success)status.percent=100;status.busy=false;
        });
    }catch(...){std::lock_guard guard(mutex);status={};throw;}
}
std::vector<Title> Titles(const std::vector<GameEntry> &games) {
    std::vector<Title> out;
    for(const auto &g:games){
        if(g.platform==Platform::Files || !g.installPackages.empty() || (!g.vcSystem.empty() && g.vcSystem!="wiiu"))continue;
        auto stem=g.titleId;
        if(stem.empty() || stem.size()>64 || stem.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789")!=stem.npos)continue;
        std::transform(stem.begin(),stem.end(),stem.begin(),[](unsigned char c){return std::tolower(c);});
        auto front=g.coverPath;
        if(front.ends_with("/meta/iconTex.tga") || front.ends_with("/meta/icon.tga") || front.find("/wiiu/apps/uFlow/cache/icons/")!=front.npos)front.clear();
        out.push_back({g.platform==Platform::WiiU?"wiiu":g.platform==Platform::Wii?"wii":"gamecube",stem,g.absolutePath,g.libraryId,g.mediaLibraryId,front,g.fullCoverPath,g.metadataPath,g.platform});
    }
    return out;
}
static const MediaSource *Destination(const std::vector<MediaSource> &sources,const Title &t,MediaType type) {
    int best=-1;
    const MediaSource *source=nullptr;
    for(const auto &s:sources){
        if(!s.enabled || s.type!=type || s.path.empty())continue;
        int score=s.libraryId.empty()?(s.library==int(t.parser)?2:s.library==-1?1:-1):s.libraryId==t.mediaLibrary?4:s.libraryId==t.library?3:-1;
        if(score>best){best=score;source=&s;}
    }
    return source;
}
static bool InSource(const fs::path &file,const MediaSource &source) {
    const auto relative=file.lexically_normal().lexically_relative(fs::path(source.path).lexically_normal());
    if(relative.empty() || *relative.begin()==".." || relative==".")return false;
    return std::distance(relative.begin(),relative.end())-1<=source.depth;
}
static fs::path Existing(const std::string &assigned,const MediaSource &dest,const std::string &stem,bool metadata) {
    const bool shared=dest.libraryId.empty() && dest.library==-1;
    if(!assigned.empty() && (metadata || shared || InSource(assigned,dest)) &&
       fs::is_regular_file(assigned) && (metadata || Artwork::Usable(assigned)))return assigned;
    static constexpr const char *metaSuffix[]={".ini",".json",nullptr},*imageSuffix[]={".jpg",".jpeg",".png",".tga",nullptr};
    for(auto suffix=metadata?metaSuffix:imageSuffix;*suffix;++suffix){
        const auto file=fs::path(dest.path)/(stem+*suffix);
        if(fs::is_regular_file(file) && (metadata || Artwork::Usable(file)))return file;
    }
    return {};
}
struct Transfer {
    std::string body;
    size_t max;
    std::atomic<bool> &cancel;
    static size_t Receive(char *data,size_t size,size_t count,void *ctx){
        auto &t=*static_cast<Transfer*>(ctx);const size_t n=size*count;
        if(t.cancel || n>t.max-t.body.size())return 0;
        try{t.body.append(data,n);return n;}catch(...){return 0;}
    }
    static int Progress(void *ctx,curl_off_t,curl_off_t,curl_off_t,curl_off_t){return static_cast<Transfer*>(ctx)->cancel?1:0;}
};
static std::string Fetch(VM &vm,CURL *curl,const std::string &url,size_t max,std::atomic<bool> &cancel) {
    Require(vm.Allows(url),"URL outside plugin domains");
#ifdef __WIIU__
    const auto host=url.substr(8,url.find('/',8)-8);
    std::vector<sockaddr_in> servers;
    for(auto get:{nn::ac::GetAssignedPreferedDns,nn::ac::GetAssignedAlternativeDns}){
        uint32_t ip=0;get(&ip);
        if(ip && (servers.empty() || servers.front().sin_addr.s_addr!=ip)){
            sockaddr_in server{};server.sin_family=AF_INET;server.sin_port=htons(53);server.sin_addr.s_addr=ip;
            servers.push_back(server);
        }
    }
    const auto address=Dns::Lookup(host,servers,cancel);
    Require(!address.empty(),cancel?"Download cancelled":"Plugin domain lookup failed");
    const auto entry=host+":443:"+address;
    std::unique_ptr<curl_slist,decltype(&curl_slist_free_all)> pins(curl_slist_append(nullptr,entry.c_str()),curl_slist_free_all);
    Require(pins && curl_easy_setopt(curl,CURLOPT_RESOLVE,pins.get())==CURLE_OK,"Could not configure plugin DNS");
    struct ResetDns { CURL *easy; ~ResetDns(){curl_easy_setopt(easy,CURLOPT_RESOLVE,nullptr);} } resetDns{curl};
    curl_easy_setopt(curl,CURLOPT_PROXY,"");
#endif
    Transfer t{{},max,cancel};curl_easy_setopt(curl,CURLOPT_URL,url.c_str());
    curl_easy_setopt(curl,CURLOPT_WRITEDATA,&t);curl_easy_setopt(curl,CURLOPT_XFERINFODATA,&t);
    std::unique_ptr<CURLM,decltype(&curl_multi_cleanup)> multi(curl_multi_init(),curl_multi_cleanup);
    Require(bool(multi),"Cannot initialize plugin download");
    for(int attempt=0;attempt<2;++attempt){
        t.body.clear();
        Require(curl_multi_add_handle(multi.get(),curl)==CURLM_OK,"Cannot start plugin download");
        struct Detach { CURLM *multi;CURL *easy;~Detach(){curl_multi_remove_handle(multi,easy);} } detach{multi.get(),curl};
        int active=0;
        do{
            if(cancel)throw std::runtime_error("Download cancelled");
            Require(curl_multi_perform(multi.get(),&active)==CURLM_OK,"Plugin download failed");
            if(active)Require(curl_multi_poll(multi.get(),nullptr,0,50,nullptr)==CURLM_OK,"Download wait failed");
        }while(active);
        int pending=0;const auto *msg=curl_multi_info_read(multi.get(),&pending);
        const auto result=msg && msg->msg==CURLMSG_DONE?msg->data.result:CURLE_RECV_ERROR;long status=0;curl_easy_getinfo(curl,CURLINFO_RESPONSE_CODE,&status);
        if(cancel)throw std::runtime_error("Download cancelled");
        if(result==CURLE_OK && status==200)return std::move(t.body);
        if(result==CURLE_OK && (status==404 || status==410))return {};
        if(attempt || (result==CURLE_OK && status<500))throw std::runtime_error(result==CURLE_OK?"HTTP "+std::to_string(status):curl_easy_strerror(result));
    }
    return {};
}
// GameTDB PR #5 uses a streamed XML pass over a zipped catalog. The plugin
// supplies the record/ID names and interprets each matching XML element.
template<class F> static void Records(const std::string &zip,const std::string &tag,std::atomic<bool> &cancel,F consume) {
    auto le=[&](size_t at,unsigned count)->uint32_t{
        Require(at<=zip.size() && count<=zip.size()-at,"Invalid ZIP header");uint32_t value=0;
        for(unsigned i=0;i<count;++i)value|=uint32_t(uint8_t(zip[at+i]))<<(8*i);
        return value;
    };
    Require(zip.size()>=22,"Invalid database ZIP");
    size_t end=zip.size()-22;
    while(le(end,4)!=0x06054b50){Require(end && zip.size()-end<65558,"ZIP directory missing");--end;}
    const size_t central=le(end+16,4);Require(central<=zip.size() && zip.size()-central>=46 && le(central,4)==0x02014b50,"Invalid ZIP directory");
    const size_t local=le(central+42,4);Require(local<=zip.size() && zip.size()-local>=30 && le(local,4)==0x04034b50,"Invalid ZIP entry");
    const auto packed=le(central+20,4),expected=le(central+24,4),method=le(central+10,2);
    const auto offset=uint64_t(local)+30+le(local+26,2)+le(local+28,2);
    Require(offset<=zip.size() && packed<=zip.size()-offset && expected<=160*1024*1024 && (method==0 || method==8),"Unsupported database ZIP");
    std::string pending;const auto open="<"+tag,close="</"+tag+">";size_t inflated=0;
    auto feed=[&](const char *data,size_t n){
        inflated+=n;Require(inflated<=expected,"Invalid database size");pending.append(data,n);
        size_t used=0;
        while(!cancel){
            auto a=pending.find(open,used);
            if(a==pending.npos){used=std::max(used,pending.size()>open.size()?pending.size()-open.size():size_t(0));break;}
            if(a+open.size()>=pending.size()){used=a;break;}
            const char next=pending[a+open.size()];
            if(next!='>' && !std::isspace(static_cast<unsigned char>(next))){used=a+open.size();continue;}
            const auto b=pending.find(close,a+open.size());if(b==pending.npos){used=a;break;}
            const auto length=b+close.size()-a;
            if(!consume(pending.data()+a,length))return false;
            used=b+close.size();
        }
        pending.erase(0,used);Require(pending.size()<1024*1024,"XML record too large");return !cancel;
    };
    if(!method){for(size_t i=0;i<packed;i+=32768)if(!feed(zip.data()+offset+i,std::min<size_t>(32768,packed-i)))return;}
    else{
        z_stream stream{};Require(inflateInit2(&stream,-MAX_WBITS)==Z_OK,"Could not open database");
        struct End{z_stream *p;~End(){inflateEnd(p);}} cleanup{&stream};
        stream.next_in=(Bytef*)(zip.data()+offset);stream.avail_in=packed;
        std::vector<char> buf(32768);int status=Z_OK;
        while(status==Z_OK && !cancel){
            stream.next_out=(Bytef*)buf.data();stream.avail_out=buf.size();status=inflate(&stream,Z_NO_FLUSH);
            Require(status==Z_OK || status==Z_STREAM_END,"Damaged database");
            if(!feed(buf.data(),buf.size()-stream.avail_out))return;
        }
    }
    Require(cancel || inflated==expected,"Incomplete database");
}
Job::~Job(){Cancel();if(worker.joinable())worker.join();}
void Job::Cancel(){cancel=true;}
bool Job::Retired(){
    if(Poll().busy)return false;
    if(worker.joinable())worker.join();
    return true;
}
Status Job::Poll()const {std::lock_guard guard(mutex);return state;}
bool Job::TakeRefresh(){std::lock_guard guard(mutex);if(state.busy || !refresh)return false;refresh=false;return true;}
void Job::Start(Package plugin,std::vector<Title> titles,std::vector<MediaSource> sources,std::string language) {
    Require(plugin.HasMedia(),"Plugin has no media capability");
    Require(!Poll().busy,"A plugin is already running");if(worker.joinable())worker.join();cancel=false;
    {std::lock_guard guard(mutex);state={};state.busy=true;state.total=titles.size();state.current="Reading library";}
    try{worker=std::thread([this,plugin=std::move(plugin),titles=std::move(titles),sources=std::move(sources),language=std::move(language)]{
        std::string message;
        try{Run(plugin,titles,sources,language);}catch(const std::exception &e){message=e.what();}
        std::lock_guard guard(mutex);state.busy=false;
        state.message=cancel?"Cancelled":!message.empty()?message:"Finished";
        state.message+=" - "+std::to_string(state.images)+" images, "+std::to_string(state.metadata)+" metadata, "+std::to_string(state.failures)+" failed";
    });}catch(...){std::lock_guard guard(mutex);state.busy=false;throw;}
}
void Job::Run(const Package &package,const std::vector<Title> &titles,const std::vector<MediaSource> &sources,const std::string &lang) {
    VM vm(ReadPackage(package.path),std::chrono::steady_clock::time_point::max(),&cancel);Require(vm.info.id==package.id,"Plugin changed during launch");vm.info.settings=package.settings;
    std::unique_ptr<CURL,decltype(&curl_easy_cleanup)> handle(curl_easy_init(),curl_easy_cleanup);
    Require(bool(handle),"Could not initialize HTTPS");auto *curl=handle.get();
#ifndef UFLOW_PLUGIN_CA
#define UFLOW_PLUGIN_CA "fs:/vol/content/updates/cacert.pem"
#endif
    std::string agent="uFlow-"+package.name+"/1";
    curl_easy_setopt(curl,CURLOPT_USERAGENT,agent.c_str());curl_easy_setopt(curl,CURLOPT_CAINFO,UFLOW_PLUGIN_CA);
    curl_easy_setopt(curl,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(curl,CURLOPT_SSL_VERIFYHOST,2L);
    curl_easy_setopt(curl,CURLOPT_PROTOCOLS_STR,"https");curl_easy_setopt(curl,CURLOPT_FOLLOWLOCATION,0L);
    curl_easy_setopt(curl,CURLOPT_IPRESOLVE,CURL_IPRESOLVE_V4);curl_easy_setopt(curl,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(curl,CURLOPT_CONNECTTIMEOUT,10L);curl_easy_setopt(curl,CURLOPT_TIMEOUT,60L);
    curl_easy_setopt(curl,CURLOPT_WRITEFUNCTION,Transfer::Receive);curl_easy_setopt(curl,CURLOPT_XFERINFOFUNCTION,Transfer::Progress);curl_easy_setopt(curl,CURLOPT_NOPROGRESS,0L);
    using Requests=std::map<std::string,std::set<fs::path>>;
    std::map<std::string,Requests> databases;
    int consecutiveErrors=0;
    for(const auto &t:titles){
        if(cancel)return;
        {std::lock_guard guard(mutex);state.current=t.titleId;}
        std::string product,company;
        if(t.platform=="wiiu" && !t.directory.empty()){
            tinyxml2::XMLDocument doc;const auto file=fs::path(t.directory)/"meta/meta.xml";
            std::error_code ec;
            if(fs::file_size(file,ec)<=512*1024 && !ec && doc.LoadFile(file.string().c_str())==tinyxml2::XML_SUCCESS && doc.RootElement()){
                auto text=[&](const char *name){auto *e=doc.RootElement()->FirstChildElement(name);return e && e->GetText()?e->GetText():"";};
                product=text("product_code");company=text("company_code");
            }
        }
        auto id=vm.Text("identify",{t.platform,t.titleId,product,company});
        if(!id.empty()){
            const auto *meta=Destination(sources,t,MediaType::Metadata);
            if(meta && Existing(t.existingMetadata,*meta,t.titleId,true).empty()){
                const auto url=vm.Text("database",{t.platform});
                if(!url.empty())databases[url][id].insert(fs::path(meta->path)/(t.titleId+".json"));
            }
            try{
                for(const auto type:{MediaType::Cover,MediaType::FullCover}){
                    const auto *destSource=Destination(sources,t,type);
                    if(!destSource)continue;
                    const bool front=type==MediaType::Cover;
                    const auto &assigned=front?t.existingFront:t.existingSleeve;
                    const auto existing=Existing(assigned,*destSource,t.titleId,false);
                    if(!existing.empty()){
                        // A previous build may have cached a broken or shared path before the repair.
                        if(existing!=fs::path(assigned)){std::lock_guard guard(mutex);refresh=true;}
                        continue;
                    }
                    const auto urls=vm.Art({t.platform,id,front?"front":"sleeve",lang});
                    bool saved=false;
                    for(const auto &url:urls){
                        if(cancel)return;
                        auto bytes=Fetch(vm,curl,url,8*1024*1024,cancel);
                        const auto suffix=Artwork::Extension(bytes);
                        if(!suffix)continue;
                        const auto dest=fs::path(destSource->path)/(t.titleId+suffix);
                        if(cancel)return;
                        const bool repair=fs::is_regular_file(dest) && !Artwork::Usable(dest);
                        if(cancel)return;
                        const bool wrote=Write(dest,bytes,repair);
                        if(wrote){std::lock_guard guard(mutex);++state.images;refresh=true;}
                        saved=true;break;
                    }
                    if(!urls.empty() && !saved){std::lock_guard guard(mutex);++state.missing;}
                }
                consecutiveErrors=0;
            }catch(const std::exception &){
                if(cancel)return;
                {std::lock_guard guard(mutex);++state.failures;}
                if(++consecutiveErrors>=3)throw;
            }
        }
        std::lock_guard guard(mutex);++state.done;
    }
    for(auto &[url,requests]:databases){
        if(cancel)return;
        {std::lock_guard guard(mutex);state.current="Game metadata";}
        auto data=Fetch(vm,curl,url,32*1024*1024,cancel);Require(!data.empty(),"Metadata database unavailable");
        Records(data,vm.record,cancel,[&](const char *bytes,size_t size){
            tinyxml2::XMLDocument doc;
            if(doc.Parse(bytes,size)!=tinyxml2::XML_SUCCESS || !doc.RootElement())return true;
            const auto *node=doc.RootElement()->FirstChildElement(vm.key.c_str());
            if(!node || !node->GetText())return true;
            auto it=requests.find(node->GetText());if(it==requests.end())return true;
            picojson::object root,details;
            for(auto &[key,value]:vm.Metadata(doc.RootElement(),lang))(key=="title"?root:details)[key]=picojson::value(value);
            if(!root.empty() || !details.empty()){
                root["details"]=picojson::value(details);auto json=picojson::value(root).serialize(true);
                for(const auto &path:it->second){
                    if(cancel)return false;
                    if(!Write(path,json,false))continue;
                    std::lock_guard guard(mutex);++state.metadata;refresh=true;
                }
            }
            requests.erase(it);return !requests.empty();
        });
    }
}
} // namespace UFlowPlugins
