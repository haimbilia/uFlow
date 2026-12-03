#pragma once
#include "media_plugins.hpp"
#include <climits>
#if defined(__WIIU__) && !defined(LLONG_MAX)
// devkitPPC newlib omits the C99 spelling from its C++ headers.
#define LLONG_MAX __LONG_LONG_MAX__
#define LLONG_MIN (-LLONG_MAX - 1LL)
#define ULLONG_MAX (2ULL * LLONG_MAX + 1ULL)
#endif
#include "../vendor/lua/lua.hpp"
#include "../vendor/tinyxml2/tinyxml2.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <fstream>
#include <map>
#include <set>
#include <variant>
#include <chrono>
#include <stdexcept>
#include <string_view>

namespace UFlowPlugins {
inline void Require(bool condition,const std::string &message) {
    if(!condition)throw std::runtime_error(message);
}
inline std::string ReadPackage(const std::filesystem::path &path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    const auto size=in.tellg();
    Require(size>0 && size<=256*1024,"Invalid plugin file size");
    std::string data(static_cast<size_t>(size),'\0');
    in.seekg(0);Require(bool(in.read(data.data(),size)), "Cannot read plugin file");
    const auto end=data.find('\n');
    Require(end!=data.npos,"Missing plugin header");
    auto header=data.substr(0,end);
    if(header.ends_with('\r'))header.pop_back();
    Require(header=="-- uFlow plugin 1" || header=="-- uFlow media plugin 1","Unsupported plugin file");
    return data;
}
class VM {
    static constexpr size_t Budget=4*1024*1024;
    size_t bytes=0;
    bool executing=false;
    const tinyxml2::XMLElement *xml=nullptr;
    bool nestedMedia=false;
    static bool ValidId(const std::string &id) {
        return !id.empty() && id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")==id.npos;
    }
    static int GameAt(lua_State *s) {
        const auto *ctx=static_cast<const ActionContext*>(lua_touserdata(s,lua_upvalueindex(1)));
        const auto index=luaL_checkinteger(s,1);
        if(index<1 || static_cast<size_t>(index)>ctx->visible.size()){lua_pushnil(s);return 1;}
        const auto &game=ctx->games[ctx->visible[static_cast<size_t>(index)-1]];
        PushGame(s,game);
        return 1;
    }
    static void PushGame(lua_State *s,const GameEntry &game) {
        lua_createtable(s,0,12);
        auto field=[&](const char *name,const std::string &value){
            lua_pushlstring(s,value.data(),value.size());lua_setfield(s,-2,name);
        };
        field("name",game.name);field("titleId",game.titleId);field("libraryId",game.libraryId);
        field("publisher",game.publisher);field("developer",game.developer);field("genre",game.genre);
        field("region",game.region);field("year",game.releaseYear);field("players",game.players);
        lua_pushboolean(s,game.favorite);lua_setfield(s,-2,"favorite");
        lua_pushboolean(s,game.installed);lua_setfield(s,-2,"installed");
    }
    struct Lookup { const ActionContext &ctx; size_t remaining; };
    static int FindGame(lua_State *s) {
        auto &lookup=*static_cast<Lookup*>(lua_touserdata(s,lua_upvalueindex(1)));
        const auto &ctx=lookup.ctx;
        size_t titleSize=0,librarySize=0;
        const char *title=luaL_checklstring(s,1,&titleSize);
        const char *library=luaL_checklstring(s,2,&librarySize);
        for(size_t i=0;i<ctx.visible.size();++i){
            if(!lookup.remaining)return luaL_error(s,"Plugin library lookup limit");
            --lookup.remaining;
            const auto &game=ctx.games[ctx.visible[i]];
            if(game.titleId==std::string_view(title,titleSize) && game.libraryId==std::string_view(library,librarySize)){
                lua_pushinteger(s,i+1);return 1;
            }
        }
        lua_pushnil(s);return 1;
    }
    UtilityControl *utility=nullptr;
    std::chrono::steady_clock::time_point lastReport;
    static void UtilityHook(lua_State *s,lua_Debug*) {
        void *owner=nullptr;lua_getallocf(s,&owner);auto &vm=*static_cast<VM*>(owner);
        if(vm.utility->cancel.load())luaL_error(s,"Job cancelled");
        if(std::chrono::steady_clock::now()-vm.lastReport>std::chrono::seconds(60))luaL_error(s,"Job stopped reporting progress");
    }
    static int Report(lua_State *s) {
        auto &vm=*static_cast<VM*>(lua_touserdata(s,lua_upvalueindex(1)));
        if(vm.utility->cancel.load())return luaL_error(s,"Job cancelled");
        const auto percent=luaL_checkinteger(s,1);size_t n=0;const char *msg=luaL_optlstring(s,2,"",&n);
        if(percent<0 || percent>100 || n>160 || std::memchr(msg,0,n))return luaL_error(s,"Invalid job progress");
        vm.lastReport=std::chrono::steady_clock::now();
        vm.utility->report(static_cast<int>(percent),std::string(msg,n));return 0;
    }
    void ProtectedCall(int nargs) {
        lua_sethook(L,utility?UtilityHook:Limit,LUA_MASKCOUNT,utility?4096:200000);
        executing=true;const int status=lua_pcall(L,nargs,1,0);executing=false;Checked(status);
    }
    static void *Allocate(void *ctx,void *ptr,size_t old,size_t size) {
        auto &used=static_cast<VM*>(ctx)->bytes;
        if(!ptr)old=0;
        if(!size){std::free(ptr);used-=old;return nullptr;}
        const size_t limit=static_cast<VM*>(ctx)->executing?Budget/2:Budget;
        if(size>limit || used-old>limit-size)return nullptr;
        void *out=std::realloc(ptr,size);if(out)used=used-old+size;return out;
    }
    struct Close { void operator()(lua_State *s)const {lua_close(s);} };
    std::unique_ptr<lua_State,Close> owner;
    lua_State *L;
    static int Enabled(lua_State *s){
        auto *self=static_cast<VM*>(lua_touserdata(s,lua_upvalueindex(1)));
        const char *key=luaL_checkstring(s,1);
        for(const auto &item:self->info.settings)if(item.id==key){lua_pushboolean(s,item.enabled);return 1;}
        lua_pushboolean(s,0);return 1;
    }
    static int Xml(lua_State *s) {
        auto *self=static_cast<VM*>(lua_touserdata(s,lua_upvalueindex(1)));
        const auto *record=self->xml;
        const int mode=int(lua_tointeger(s,lua_upvalueindex(2)));
        const char *key=luaL_checkstring(s,1);
        auto *node=record?record->FirstChildElement(key):nullptr;
        const char *value=nullptr;
        if(mode==0 && node)value=node->GetText();
        if(mode==1){const char *attr=luaL_checkstring(s,2);if(node)value=node->Attribute(attr);}
        if(mode==2){
            const char *attr=luaL_checkstring(s,2),*lang=luaL_checkstring(s,3),*field=luaL_checkstring(s,4);
            for(;node;node=node->NextSiblingElement(key)){
                if(*lang && !node->Attribute(attr,lang))continue;
                const auto *child=node->FirstChildElement(field);
                if(child && (value=child->GetText()))break;
            }
        }
        lua_pushstring(s,value?value:"");return 1;
    }
    static void Limit(lua_State *s,lua_Debug*){luaL_error(s,"Plugin instruction limit");}
    void Checked(int result) {
        if(result==LUA_OK)return;
        const char *why=lua_tostring(L,-1);
        throw std::runtime_error(why?std::string(why).substr(0,160):"Plugin execution failed");
    }
    std::string String(int i,size_t max) {
        Require(lua_type(L,i)==LUA_TSTRING,"Expected a plugin string");
        size_t len=0;const auto *s=lua_tolstring(L,i,&len);
        Require(len<=max && !std::memchr(s,0,len),"Invalid plugin string");
        return {s,len};
    }
    void Call(const char *fn,std::initializer_list<std::string_view> args) {
        lua_settop(L,1);
        if(nestedMedia){lua_getfield(L,1,"media");lua_getfield(L,-1,fn);lua_remove(L,-2);}
        else lua_getfield(L,1,fn);
        for(auto arg:args)lua_pushlstring(L,arg.data(),arg.size());
        ProtectedCall(int(args.size()));
    }
    std::string Field(const char *key,size_t max,int table=1) {
        lua_getfield(L,table,key);auto result=String(-1,max);lua_pop(L,1);
        Require(!result.empty(),"Empty plugin field");return result;
    }
    std::vector<std::string> List(int index,size_t maxCount,size_t maxLen){
        Require(lua_istable(L,index),"Expected a plugin list");
        const int table=lua_absindex(L,index);const size_t n=lua_rawlen(L,table);
        Require(n<=maxCount,"Plugin list is too long");
        std::vector<std::string> out;
        for(size_t i=1;i<=n;++i){lua_rawgeti(L,table,i);out.push_back(String(-1,maxLen));lua_pop(L,1);}
        return out;
    }
public:
    Package info;
    std::set<std::string> domains;
    std::string record,key;
    explicit VM(const std::string &source):owner(lua_newstate(Allocate,this)),L(owner.get()) {
        Require(L,"Cannot allocate plugin VM");
        luaL_requiref(L,"_G",luaopen_base,1);lua_pop(L,1);
        for(const char *n:{"load","loadfile","dofile","collectgarbage","pcall","xpcall","setmetatable","getmetatable","print","warn"}){
            lua_pushnil(L);lua_setglobal(L,n);
        }
        luaL_requiref(L,"string",luaopen_string,1);lua_pushnil(L);lua_setfield(L,-2,"dump");lua_pop(L,1);
        luaL_requiref(L,"math",luaopen_math,1);lua_pop(L,1);
        luaL_requiref(L,"table",luaopen_table,1);lua_pop(L,1);
        lua_pushlightuserdata(L,this);lua_pushcclosure(L,Enabled,1);lua_setglobal(L,"isEnabled");
        int i=0;for(const char *n:{"xmlText","xmlAttr","xmlLocalized"}){
            lua_pushlightuserdata(L,this);lua_pushinteger(L,i++);lua_pushcclosure(L,Xml,2);lua_setglobal(L,n);
        }
        lua_sethook(L,Limit,LUA_MASKCOUNT,200000);
        executing=true;Checked(luaL_loadbufferx(L,source.data(),source.size(),"plugin","t"));int status=lua_pcall(L,0,1,0);executing=false;Checked(status);
        Require(lua_istable(L,1),"Invalid plugin descriptor");
        lua_getfield(L,1,"api");Require(lua_isinteger(L,-1) && lua_tointeger(L,-1)==1,"Unsupported plugin API");lua_pop(L,1);
        info.id=Field("id",64);info.name=Field("name",80);info.version=Field("version",32);
        Require(info.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")==info.id.npos,"Invalid plugin ID");
        lua_getfield(L,1,"settings");
        if(!lua_isnil(L,-1)){
            Require(lua_istable(L,-1) && lua_rawlen(L,-1)<=16,"Invalid settings list");std::set<std::string> ids;
            for(size_t i=1;i<=lua_rawlen(L,-1);++i){
                lua_rawgeti(L,-1,i);Require(lua_istable(L,-1),"Invalid setting");
                lua_getfield(L,-1,"id");auto id=String(-1,48);lua_pop(L,1);
                lua_getfield(L,-1,"label");auto label=String(-1,80);lua_pop(L,1);
                lua_getfield(L,-1,"enabled");Require(lua_isboolean(L,-1),"Invalid setting default");bool value=lua_toboolean(L,-1);
                lua_pop(L,2);Require(!id.empty() && !label.empty() && id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")==id.npos && ids.insert(id).second,"Invalid setting ID");
                info.settings.push_back({id,label,value});
            }
        }
        lua_pop(L,1);
        lua_getfield(L,1,"actions");
        if(!lua_isnil(L,-1)){
            Require(lua_istable(L,-1) && lua_rawlen(L,-1)<=16,"Invalid actions list");
            std::set<std::string> ids;
            for(size_t i=1;i<=lua_rawlen(L,-1);++i){
                lua_rawgeti(L,-1,i);Require(lua_istable(L,-1),"Invalid plugin action");
                auto id=Field("id",48,-1),label=Field("label",96,-1);
                Require(ValidId(id) && ids.insert(id).second,"Invalid or duplicate action ID");
                ReadPrompt(id);info.actions.push_back({id,label});lua_pop(L,1);
            }
        }
        lua_pop(L,1);
        if(!info.actions.empty()){
            lua_getfield(L,1,"run");Require(lua_isfunction(L,-1),"Missing run callback");lua_pop(L,1);
        }
        ReadExtensions("jobs",info.jobs,"run");
        ReadExtensions("subtitles",info.subtitles,"text");
        ReadExtensions("filters",info.filters,"match");
        ReadExtensions("sorts",info.sorts,"key");
        lua_getfield(L,1,"contentTypes");
        if(!lua_isnil(L,-1)){
            Require(lua_istable(L,-1) && lua_rawlen(L,-1)<=16,"Invalid content types");
            std::set<std::string> ids;
            for(size_t i=1;i<=lua_rawlen(L,-1);++i){
                lua_rawgeti(L,-1,i);Require(lua_istable(L,-1),"Invalid content type");
                const auto id=Field("id",48,-1);
                Require(ValidId(id) && ids.insert(id).second,"Invalid content type ID");
                LibraryDefinition type;
                type.id="plugin."+info.id+"."+id;type.name=Field("name",80,-1);
                type.launcherId=Field("launcher",64,-1);
                Require(type.name.find_first_of("\t\r\n")==type.name.npos &&
                    type.launcherId.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")==type.launcherId.npos,"Invalid content type name or launcher");
                type.parser=Platform::Files;
                lua_getfield(L,-1,"extensions");
                for(const auto &ext:List(-1,32,16)){
                    Require(ext.size()>1 && ext[0]=='.' && ext.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789",1)==ext.npos,"Invalid file extension");
                    if(!type.extensions.empty())type.extensions+=",";
                    type.extensions+=ext;
                }
                Require(!type.extensions.empty(),"Content type needs a file extension");
                info.contentTypes.push_back(std::move(type));lua_pop(L,2);
            }
        }
        lua_pop(L,1);
        lua_getfield(L,1,"media");
        nestedMedia=!lua_isnil(L,-1);
        int media=1;
        if(nestedMedia){Require(lua_istable(L,-1),"Invalid media capability");media=lua_gettop(L);}
        else{
            lua_pop(L,1);
            const bool legacy=source.starts_with("-- uFlow media plugin 1");
            if(!legacy){Require(!info.actions.empty() || !info.filters.empty() || !info.sorts.empty() || !info.contentTypes.empty() || !info.jobs.empty() || !info.subtitles.empty(),"Plugin declares no capabilities");return;}
        }
        info.action=Field("action",96,media);
        record=Field("record",48,media);key=Field("key",48,media);
        for(const auto &s:{record,key})Require(s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==s.npos,"Invalid XML tag");
        lua_getfield(L,media,"domains");for(const auto &host:List(-1,8,128)){
            Require(host.find('.')!=host.npos && host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-.")==host.npos,"Invalid media domain");domains.insert(host);
        }
        lua_pop(L,1);
        for(const char *n:{"identify","artwork","database","metadata"}){
            lua_getfield(L,media,n);Require(lua_isfunction(L,-1),"Missing media callback");lua_pop(L,1);
        }
        lua_settop(L,1);
    }
    void ReadPrompt(const std::string &id) {
        lua_getfield(L,-1,"prompt");
        if(!lua_isnil(L,-1)){
            Require(lua_istable(L,-1),"Invalid plugin dialog");
            Prompt p;p.title=Field("title",80,-1);p.text=Field("text",256,-1);
            lua_getfield(L,-1,"choices");
            Require(lua_istable(L,-1) && lua_rawlen(L,-1)>=1 && lua_rawlen(L,-1)<=6,"Dialog needs 1 to 6 choices");
            std::set<std::string> ids;
            for(size_t i=1;i<=lua_rawlen(L,-1);++i){
                lua_rawgeti(L,-1,i);Require(lua_istable(L,-1),"Invalid dialog option");auto key=Field("id",48,-1);
                Require(ValidId(key) && ids.insert(key).second,"Invalid dialog choice");
                p.choices.push_back({key,Field("label",80,-1)});lua_pop(L,1);
            }
            lua_pop(L,1);info.prompts.emplace(id,std::move(p));
        }
        lua_pop(L,1);
    }
    void ReadExtensions(const char *group,std::vector<MenuAction> &entries,const char *fn) {
        lua_getfield(L,1,group);
        if(!lua_isnil(L,-1)){
            Require(lua_istable(L,-1) && lua_rawlen(L,-1)<=16,"Invalid library extension list");
            std::set<std::string> ids;
            for(size_t i=1;i<=lua_rawlen(L,-1);++i){
                lua_rawgeti(L,-1,i);Require(lua_istable(L,-1),"Invalid library rule");
                auto id=Field("id",48,-1),label=Field("label",96,-1);
                Require(ValidId(id) && ids.insert(id).second,"Invalid or duplicate library rule");
                if(std::string_view(group)=="jobs"){
                    Require(std::none_of(info.actions.begin(),info.actions.end(),[&](const auto &a){return a.id==id;}),"Action and job IDs must be distinct");
                    ReadPrompt(id);
                }
                lua_getfield(L,-1,fn);Require(lua_isfunction(L,-1),"Missing library callback");
                lua_pop(L,2);entries.push_back({id,label});
            }
        }
        lua_pop(L,1);
    }
    void PushRule(const std::string &id,const char *group,const char *fn,const std::vector<MenuAction> &entries) {
        const auto it=std::find_if(entries.begin(),entries.end(),[&](const auto &e){return e.id==id;});
        Require(it!=entries.end(),"Unknown library rule");
        lua_settop(L,1);lua_getfield(L,1,group);
        lua_rawgeti(L,-1,it-entries.begin()+1);lua_getfield(L,-1,fn);
        lua_replace(L,2);lua_settop(L,2);
    }
    void Evaluate(const GameEntry &game) {
        lua_settop(L,2);lua_pushvalue(L,2);PushGame(L,game);
        // Library callbacks run once per candidate and must stay short.
        lua_sethook(L,Limit,LUA_MASKCOUNT,4096);
        executing=true;const int status=lua_pcall(L,1,1,0);executing=false;Checked(status);
    }
    bool Matches() {
        Require(lua_isboolean(L,-1),"A filter must return a boolean");
        return lua_toboolean(L,-1);
    }
    std::variant<lua_Integer,std::string> SortKey() {
        if(lua_isinteger(L,-1))return lua_tointeger(L,-1);
        return String(-1,256);
    }
    std::string Subtitle() {return String(-1,160);}
    ActionResult Invoke(const std::string &id,const ActionContext &ctx,PluginState &state,const std::string &choice,UtilityControl *job) {
        const auto &commands=job?info.jobs:info.actions;
        Require(std::any_of(commands.begin(),commands.end(),[&](const auto &a){return a.id==id;}),"Unknown plugin command");
        auto prompt=info.prompts.find(id);
        if(prompt!=info.prompts.end())Require(std::any_of(prompt->second.choices.begin(),prompt->second.choices.end(),[&](const auto &c){return c.id==choice;}),"Select a dialog option");
        lua_settop(L,1);
        lua_newtable(L); // Keep the original state table at index 2 while run executes.
        for(const auto &[k,v]:state){lua_pushlstring(L,v.data(),v.size());lua_setfield(L,2,k.c_str());}
        if(job){
            lua_getfield(L,1,"jobs");
            auto entry=std::find_if(info.jobs.begin(),info.jobs.end(),[&](const auto &a){return a.id==id;});
            lua_rawgeti(L,-1,entry-info.jobs.begin()+1);lua_getfield(L,-1,"run");
            lua_replace(L,3);lua_settop(L,3);
        }else{lua_getfield(L,1,"run");lua_pushlstring(L,id.data(),id.size());}
        lua_createtable(L,0,5);
        lua_pushinteger(L,ctx.visible.size());lua_setfield(L,-2,"count");
        lua_pushinteger(L,ctx.selected<ctx.visible.size()?ctx.selected+1:0);lua_setfield(L,-2,"selected");
        lua_pushlstring(L,ctx.language.data(),ctx.language.size());lua_setfield(L,-2,"language");
        lua_pushlightuserdata(L,const_cast<ActionContext*>(&ctx));lua_pushcclosure(L,GameAt,1);lua_setfield(L,-2,"game");
        Lookup lookup{ctx,ctx.visible.size()*4+8192};
        lua_pushlightuserdata(L,&lookup);lua_pushcclosure(L,FindGame,1);lua_setfield(L,-2,"find");
        lua_pushvalue(L,2);
        if(job){utility=job;lastReport=std::chrono::steady_clock::now();lua_pushlightuserdata(L,this);lua_pushcclosure(L,Report,1);}
        if(choice.empty())lua_pushnil(L);else lua_pushlstring(L,choice.data(),choice.size());
        ProtectedCall(4);
        utility=nullptr;
        ActionResult result;
        if(lua_type(L,-1)==LUA_TSTRING)result.message=String(-1,256);
        else if(!lua_isnil(L,-1)){
            Require(!job && lua_istable(L,-1),"Invalid command result");
            lua_getfield(L,-1,"message");if(!lua_isnil(L,-1))result.message=String(-1,256);lua_pop(L,1);
            lua_getfield(L,-1,"select");
            if(!lua_isnil(L,-1)){
                auto n=lua_tointeger(L,-1);
                Require(lua_isinteger(L,-1) && n>=1 && static_cast<size_t>(n)<=ctx.visible.size(),"Invalid selection");
                result.select=static_cast<size_t>(n);
            }
            lua_pop(L,1);
        }
        PluginState next;size_t bytesUsed=0;
        lua_pushnil(L);
        while(lua_next(L,2)){
            auto key=String(-2,48),value=String(-1,2048);bytesUsed+=key.size()+value.size();
            Require(ValidId(key) && next.size()<48 && bytesUsed<=16384,"Invalid plugin state");
            next.emplace(std::move(key),std::move(value));lua_pop(L,1);
        }
        state=std::move(next);return result;
    }
    std::string Text(const char *fn,std::initializer_list<std::string_view> args) {
        Call(fn,args);return String(-1,1024);
    }
    std::vector<std::string> Art(std::initializer_list<std::string_view> args) {
        Call("artwork",args);return List(-1,12,1024);
    }
    std::map<std::string,std::string> Metadata(const tinyxml2::XMLElement *element,const std::string &lang) {
        xml=element;Call("metadata",{lang});xml=nullptr;Require(lua_istable(L,-1),"Invalid metadata");
        std::map<std::string,std::string> out;
        for(const char *field:{"title","description","developer","publisher","genres","region","age_rating","release_date","max_players"}){
            lua_getfield(L,-1,field);if(lua_isstring(L,-1)){auto s=String(-1,field==std::string_view("description")?32768:1024);if(!s.empty())out[field]=std::move(s);}lua_pop(L,1);
        }
        return out;
    }
    bool Allows(const std::string &url)const {
        if(!url.starts_with("https://") || url.size()>1024 || url.find_first_of("\r\n\t \\")!=url.npos)return false;
        const auto end=url.find('/',8);return end!=url.npos && domains.count(url.substr(8,end-8));
    }
};
}
