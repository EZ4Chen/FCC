#include <fcc/platform/loopback.hpp>
#include <fcc/language.hpp>
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <system_error>
#include <unistd.h>

namespace fcc::platform {
namespace {
sockaddr_in local(int port){
    sockaddr_in address{};
    address.sin_family=AF_INET;
    address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    address.sin_port=htons(static_cast<uint16_t>(port));
    return address;
}
[[noreturn]] void failure(int code){
    throw std::system_error(code,std::generic_category(),tr("本机 UDP 通信失败","Local UDP error"));
}
}
Network::Network()=default;
Network::~Network()=default;

LoopbackSocket::LoopbackSocket(int timeoutMs){
    int fd=::socket(AF_INET,SOCK_DGRAM,0);
    if(fd<0)failure(errno);
    timeval interval{timeoutMs/1000,(timeoutMs%1000)*1000};
    if(fcntl(fd,F_SETFD,FD_CLOEXEC)<0||
       setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&interval,sizeof(interval))<0){
        int code=errno;
        close(fd);
        failure(code);
    }
    socket=fd;
}
LoopbackSocket::~LoopbackSocket(){close(int(socket));}
bool LoopbackSocket::bind(int port){
    auto addr=local(port);
    if(::bind(int(socket),reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0)return true;
    if(errno==EADDRINUSE)return false;
    failure(errno);
}
bool LoopbackSocket::connect(int port){
    auto addr=local(port);
    return ::connect(int(socket),reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0;
}
int LoopbackSocket::port()const{
    sockaddr_in addr{};
    socklen_t length=sizeof(addr);
    if(getsockname(int(socket),reinterpret_cast<sockaddr*>(&addr),&length))failure(errno);
    return ntohs(addr.sin_port);
}
std::size_t LoopbackSocket::payloadLimit(int port,std::size_t maximum){
#ifdef IP_MTU
    // A connected UDP socket exposes the route MTU without sending a probe.
    LoopbackSocket probe(200);
    if(!probe.connect(port))throw std::runtime_error(tr("本机 UDP 路径不可用","Local UDP route unavailable"));
    int mtu{};
    socklen_t length=sizeof(mtu);
    if(getsockopt(probe.socket,IPPROTO_IP,IP_MTU,&mtu,&length)<0)failure(errno);
    constexpr int headers=20+8; // IPv4 and UDP, no IP options
    if(mtu<=headers)return 0;
    if(std::size_t(mtu-headers)<maximum)return std::size_t(mtu-headers);
#endif
    return maximum;
}
bool LoopbackSocket::send(std::string_view bytes,int port)const{
    if(!port)return ::send(int(socket),bytes.data(),bytes.size(),0)==ssize_t(bytes.size());
    auto addr=local(port);
    return sendto(int(socket),bytes.data(),bytes.size(),0,
                  reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==ssize_t(bytes.size());
}
int LoopbackSocket::receive(char* bytes,int capacity,int& sourcePort)const{
    sockaddr_in from{};
    iovec data{bytes,size_t(capacity)};
    msghdr msg{};
    msg.msg_name=&from;msg.msg_namelen=sizeof(from);
    msg.msg_iov=&data;msg.msg_iovlen=1;
    const auto n=recvmsg(int(socket),&msg,0);
    if(n<0){
        if(errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR||errno==ECONNREFUSED)return 0;
        failure(errno);
    }
    if((msg.msg_flags&MSG_TRUNC)||from.sin_family!=AF_INET||
       from.sin_addr.s_addr!=htonl(INADDR_LOOPBACK)||!from.sin_port)return 0;
    sourcePort=ntohs(from.sin_port);
    return int(n);
}
}
