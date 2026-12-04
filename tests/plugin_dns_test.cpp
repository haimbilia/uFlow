#include <stdexcept>
#include "../app/source/plugin_dns.hpp"
#include <cassert>
#include <thread>
using namespace UFlowPlugins::Dns;
int main(){
    int fd=socket(AF_INET,SOCK_DGRAM,0);assert(fd>=0);
    sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    assert(bind(fd,(sockaddr*)&addr,sizeof addr)==0);
    socklen_t len=sizeof addr;assert(getsockname(fd,(sockaddr*)&addr,&len)==0);
    std::atomic<bool> cancel=false;
    std::thread dns([&]{
        Bytes packet(512);sockaddr_in peer{};socklen_t sz=sizeof peer;
        auto n=recvfrom(fd,packet.data(),packet.size(),0,(sockaddr*)&peer,&sz);assert(n>12);
        packet.resize(n);packet[2]=0x81;packet[3]=0x80;packet[7]=1;
        packet.insert(packet.end(),{192,12,0,1,0,1,0,0,0,30,0,4,192,0,2,1});
        assert(sendto(fd,packet.data(),packet.size(),0,(sockaddr*)&peer,sz)==ssize_t(packet.size()));
    });
    assert(Lookup("example.org",{addr},cancel)=="192.0.2.1");dns.join();
    int tcp=socket(AF_INET,SOCK_STREAM,0);
    assert(tcp>=0 && bind(tcp,(sockaddr*)&addr,sizeof addr)==0 && listen(tcp,1)==0);
    std::thread truncated([&]{
        Bytes answer(512);sockaddr_in peer{};socklen_t sz=sizeof peer;
        auto n=recvfrom(fd,answer.data(),answer.size(),0,(sockaddr*)&peer,&sz);assert(n>12);
        answer.resize(n);answer[2]=0x83;answer[3]=0x80;
        assert(sendto(fd,answer.data(),answer.size(),0,(sockaddr*)&peer,sz)==n);
        int conn=accept(tcp,nullptr,nullptr);assert(conn>=0);
        unsigned char hdr[2];assert(recv(conn,hdr,2,MSG_WAITALL)==2);
        Bytes q(unsigned(hdr[0])*256+hdr[1]);assert(recv(conn,q.data(),q.size(),MSG_WAITALL)==ssize_t(q.size()));
        q[2]=0x81;q[3]=0x80;q[7]=1;q.insert(q.end(),{192,12,0,1,0,1,0,0,0,30,0,4,192,0,2,2});
        hdr[0]=q.size()>>8;hdr[1]=q.size()&255;
        assert(send(conn,hdr,2,0)==2 && send(conn,q.data(),q.size(),0)==ssize_t(q.size()));close(conn);
    });
    assert(Lookup("example.org",{addr},cancel)=="192.0.2.2");truncated.join();close(tcp);
    std::thread stalled([&]{char buf[512];assert(recv(fd,buf,sizeof buf,0)>0);cancel=true;});
    auto start=Clock::now();assert(Lookup("example.org",{addr},cancel).empty());stalled.join();
    assert(Clock::now()-start<std::chrono::seconds(1));close(fd);
}

