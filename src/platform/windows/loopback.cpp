#include <fcc/platform/loopback.hpp>
#include <fcc/language.hpp>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <system_error>

namespace fcc::platform {
namespace {
sockaddr_in local(int port){
    sockaddr_in endpoint{};
    endpoint.sin_family=AF_INET;
    endpoint.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    endpoint.sin_port=htons(static_cast<unsigned short>(port));
    return endpoint;
}
[[noreturn]] void socketFailure(int code){
    throw std::runtime_error(std::string(tr("本机 UDP 通信失败，系统错误 ","Local UDP error "))+std::to_string(code));
}
}
Network::Network(){
    WSADATA info{};
    if(int code=WSAStartup(MAKEWORD(2,2),&info))socketFailure(code);
}
Network::~Network(){WSACleanup();}
LoopbackSocket::LoopbackSocket(int timeoutMs):socket(::socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP)){
    if(socket==INVALID_SOCKET)socketFailure(WSAGetLastError());
    const DWORD timeout=timeoutMs;
    if(setsockopt(socket,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout))){
        int error=WSAGetLastError();
        closesocket(socket);
        socketFailure(error);
    }
}
LoopbackSocket::~LoopbackSocket(){closesocket(socket);}
bool LoopbackSocket::bind(int port){
    const DWORD on=1;
    if(setsockopt(socket,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&on),sizeof(on)))
        socketFailure(WSAGetLastError());
    auto addr=local(port);
    if(!::bind(socket,reinterpret_cast<sockaddr*>(&addr),sizeof(addr)))return true;
    int error=WSAGetLastError();
    if(error==WSAEADDRINUSE||error==WSAEACCES)return false;
    socketFailure(error);
}
bool LoopbackSocket::connect(int port){
    auto addr=local(port);
    return ::connect(socket,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0;
}
int LoopbackSocket::port()const{
    sockaddr_in here{};
    int length=sizeof(here);
    if(getsockname(socket,reinterpret_cast<sockaddr*>(&here),&length))socketFailure(WSAGetLastError());
    return ntohs(here.sin_port);
}
std::size_t LoopbackSocket::payloadLimit(int port,std::size_t maximum){
#ifdef IP_MTU
    // A connected UDP socket exposes the route MTU without sending a probe.
    LoopbackSocket probe(200);
    if(!probe.connect(port))throw std::runtime_error(tr("本机 UDP 路径不可用","Local UDP route unavailable"));
    int mtu{};
    int length=sizeof(mtu);
    if(getsockopt(probe.socket,IPPROTO_IP,IP_MTU,reinterpret_cast<char*>(&mtu),&length))
        socketFailure(WSAGetLastError());
    constexpr int headers=20+8; // IPv4 and UDP, no IP options
    if(mtu<=headers)return 0;
    if(std::size_t(mtu-headers)<maximum)return std::size_t(mtu-headers);
#endif
    return maximum;
}
bool LoopbackSocket::send(std::string_view bytes,int port)const{
    if(!port)return ::send(socket,bytes.data(),int(bytes.size()),0)==int(bytes.size());
    auto addr=local(port);
    return sendto(socket,bytes.data(),int(bytes.size()),0,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==int(bytes.size());
}
int LoopbackSocket::receive(char* bytes,int capacity,int& sourcePort)const{
    sockaddr_in from{};
    int length=sizeof(from);
    int n=recvfrom(socket,bytes,capacity,0,reinterpret_cast<sockaddr*>(&from),&length);
    if(n==SOCKET_ERROR){
        int error=WSAGetLastError();
        // A local peer can close between the request and its reply.
        if(error==WSAETIMEDOUT||error==WSAECONNRESET||error==WSAEINTR||error==WSAEMSGSIZE)return 0;
        socketFailure(error);
    }
    if(from.sin_addr.s_addr!=htonl(INADDR_LOOPBACK)||!from.sin_port)return 0;
    sourcePort=ntohs(from.sin_port);
    return n;
}
}
