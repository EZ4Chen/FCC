#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace fcc::platform {
// Only local IPv4 datagrams. A destination is always a port on this host.
struct Network {
    Network();
    Network(const Network&)=delete;
    ~Network();
};
class LoopbackSocket {
    std::uintptr_t socket;
public:
    explicit LoopbackSocket(int timeoutMs);
    LoopbackSocket(const LoopbackSocket&)=delete;
    ~LoopbackSocket();
    // A port in use is distinct from a failure to initialize the socket.
    bool bind(int port);
    bool connect(int port);
    int port()const;
    // Maximum UDP payload for this local route, bounded by the protocol.
    static std::size_t payloadLimit(int port,std::size_t maximum);
    bool send(std::string_view bytes,int port=0)const;
    // Zero means no packet available. Persistent socket errors are reported.
    int receive(char* bytes,int capacity,int& sourcePort)const;
};
}
