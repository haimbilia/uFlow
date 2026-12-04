#pragma once
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <stdexcept>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace UFlowPlugins::Dns {
using Bytes=std::vector<unsigned char>;
using Clock=std::chrono::steady_clock;
inline unsigned Word(const Bytes &p,size_t i){return unsigned(p.at(i))*256+p.at(i+1);}
inline std::string Name(const Bytes &p,size_t &cursor){
    std::string name;
    size_t pos=cursor;
    bool jumped=false;
    for(unsigned hops=0;hops<128;++hops){
        unsigned n=p.at(pos++);
        if((n&192)==192){
            unsigned offset=((n&63)<<8)|p.at(pos++);
            if(!jumped)cursor=pos;
            jumped=true;pos=offset;continue;
        }
        if(n>63 || pos+n>p.size() || name.size()+n>254)throw std::runtime_error("Invalid DNS name");
        if(!n){if(!jumped)cursor=pos;return name;}
        if(!name.empty())name+='.';
        while(n--){unsigned c=p[pos++];name+=char(c>='A' && c<='Z'?c+32:c);}
    }
    throw std::runtime_error("Invalid DNS compression");
}
inline std::string Answer(const Bytes &p,unsigned id,std::string host){
    if(p.size()<12 || Word(p,0)!=id || (Word(p,2)&0xfa0f)!=0x8000 || Word(p,4)!=1)return {};
    size_t pos=12;
    if(Name(p,pos)!=host || Word(p,pos)!=1 || Word(p,pos+2)!=1)return {};
    pos+=4;
    std::map<std::string,std::string> ips, aliases;
    for(unsigned i=0;i<Word(p,6);++i){
        auto owner=Name(p,pos);unsigned type=Word(p,pos),cls=Word(p,pos+2),len=Word(p,pos+8);pos+=10;
        if(pos+len>p.size())return {};
        if(cls==1 && type==1 && len==4){
            char buf[INET_ADDRSTRLEN];if(inet_ntop(AF_INET,p.data()+pos,buf,sizeof buf))ips[owner]=buf;
        }else if(cls==1 && type==5){
            auto end=pos;auto alias=Name(p,end);if(end==pos+len)aliases[owner]=alias;
        }
        pos+=len;
    }
    for(unsigned i=0;i<32;++i){
        if(ips.count(host))return ips.at(host);
        if(!aliases.count(host))break;
        host=aliases.at(host);
    }
    return {};
}
inline Bytes TcpAnswer(const sockaddr_in &server,const Bytes &query,const std::atomic<bool> &cancel){
    struct Fd{int fd;~Fd(){if(fd>=0)close(fd);}} socketFd{socket(AF_INET,SOCK_STREAM,0)};
    int fd=socketFd.fd;
    if(fd<0 || fd>=FD_SETSIZE || fcntl(fd,F_SETFL,O_NONBLOCK)<0)return {};
    auto until=Clock::now()+std::chrono::seconds(2);
    auto wait=[&](bool writing){
        while(!cancel && Clock::now()<until){
            fd_set set;FD_ZERO(&set);FD_SET(fd,&set);timeval tv{0,40000};
            int rc=select(fd+1,writing?nullptr:&set,writing?&set:nullptr,nullptr,&tv);
            if(rc>0)return true;
            if(rc<0 && errno!=EINTR)break;
        }
        return false;
    };
    if(connect(fd,reinterpret_cast<const sockaddr*>(&server),sizeof server)<0){
        if(errno!=EINPROGRESS && errno!=EWOULDBLOCK)return {};
        if(!wait(true))return {};
        int error=0;socklen_t len=sizeof error;
        if(getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&len)<0 || error)return {};
    }
    auto transfer=[&](Bytes &data,bool writing){
        size_t pos=0;
        while(pos<data.size() && wait(writing)){
            auto n=writing?send(fd,data.data()+pos,data.size()-pos,0):recv(fd,data.data()+pos,data.size()-pos,0);
            if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR))continue;
            if(n<=0)return false;
            pos+=n;
        }
        return pos==data.size();
    };
    Bytes request{static_cast<unsigned char>(query.size()>>8),static_cast<unsigned char>(query.size())};
    request.insert(request.end(),query.begin(),query.end());Bytes length(2);
    if(!transfer(request,true) || !transfer(length,false))return {};
    Bytes response(Word(length,0));if(!transfer(response,false))return {};
    return response;
}
inline std::string Lookup(std::string host,const std::vector<sockaddr_in> &servers,const std::atomic<bool> &cancel){
    for(char &c:host)if(c>='A'&&c<='Z')c+=32;
    in_addr numeric{};if(inet_pton(AF_INET,host.c_str(),&numeric)==1)return host;
    static std::atomic<unsigned> serial{0};
    unsigned id=(++serial+Clock::now().time_since_epoch().count())&65535;
    Bytes q={static_cast<unsigned char>(id>>8),static_cast<unsigned char>(id),1,0,0,1,0,0,0,0,0,0};
    for(size_t pos=0;pos<host.size();){
        auto end=host.find('.',pos);if(end==host.npos)end=host.size();
        auto len=end-pos;if(!len || len>63)return {};
        q.push_back(static_cast<unsigned char>(len));q.insert(q.end(),host.begin()+pos,host.begin()+end);pos=end+1;
    }
    q.insert(q.end(),{0,0,1,0,1});
    for(unsigned pass=0;pass<2;++pass)for(const auto &server:servers){
        if(cancel)return {};
        struct Socket{int fd;~Socket(){if(fd>=0)close(fd);}} s{socket(AF_INET,SOCK_DGRAM,0)};
        if(s.fd<0 || s.fd>=FD_SETSIZE || fcntl(s.fd,F_SETFL,O_NONBLOCK)<0)continue;
        if(connect(s.fd,reinterpret_cast<const sockaddr*>(&server),sizeof server)<0 || send(s.fd,q.data(),q.size(),0)!=ssize_t(q.size()))continue;
        auto deadline=Clock::now()+std::chrono::seconds(2);
        while(!cancel && Clock::now()<deadline){
            fd_set readSet;FD_ZERO(&readSet);FD_SET(s.fd,&readSet);timeval tv{0,40000};
            int rc=select(s.fd+1,&readSet,nullptr,nullptr,&tv);if(rc<0)break;if(!rc)continue;
            Bytes packet(4096);auto got=recv(s.fd,packet.data(),packet.size(),0);if(got<12)break;
            packet.resize(got);if(Word(packet,0)!=id)continue;
            if(Word(packet,2)&0x0200)packet=TcpAnswer(server,q,cancel);
            try{auto ip=Answer(packet,id,host);if(!ip.empty())return ip;}catch(const std::exception&){}
            break;
        }
    }
    return {};
}
}

