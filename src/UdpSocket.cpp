#include <upnp/UdpSocket.h>
#include <algorithm>
#include <cstring>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#endif

namespace upnp {
namespace {
#if defined(_WIN32)
using Socket = SOCKET;
using Length = int;
using MulticastOption = DWORD;
int error() noexcept { return WSAGetLastError(); }
bool pending(int e) noexcept { return e == WSAEWOULDBLOCK || e == WSAEINTR; }
void release(Socket s) noexcept { (void)closesocket(s); }
#else
using Socket = int;
using Length = socklen_t;
using MulticastOption = std::uint8_t;
int error() noexcept { return errno; }
bool pending(int e) noexcept { return e == EWOULDBLOCK || e == EAGAIN || e == EINTR; }
void release(Socket s) noexcept { (void)::close(s); }
#endif
constexpr Result failure{Status::TransportError, "UPnP UDP operation failed"};
sockaddr_in address(const Endpoint& e) noexcept {
    sockaddr_in result{}; result.sin_family = AF_INET; result.sin_port = htons(e.port);
    std::memcpy(&result.sin_addr.s_addr, e.address.data(), 4); return result;
}
template<class T> bool option(Socket s, int level, int key, const T& value) noexcept {
    return setsockopt(s, level, key, reinterpret_cast<const char*>(&value), sizeof(value)) == 0;
}
} // namespace
UdpSocket::~UdpSocket() noexcept { close(); }
void UdpSocket::close() noexcept {
    if (isOpen()) {
        if (joined_) {
            ip_mreq request{};
            std::memcpy(&request.imr_multiaddr.s_addr, Multicast.address.data(), 4);
            std::memcpy(&request.imr_interface.s_addr, interface_.data(), 4);
            (void)option(static_cast<Socket>(socket_), IPPROTO_IP, IP_DROP_MEMBERSHIP, request);
        }
        release(static_cast<Socket>(socket_));
    }
    socket_ = -1; joined_ = false; interface_ = {};
#if defined(_WIN32)
    if (startup_) (void)WSACleanup();
#endif
    startup_ = false;
}
Result UdpSocket::open(const UdpOptions& o) noexcept {
    close();
    if (!isUnicast({o.interfaceAddress, 1}) || !o.multicastTtl || (o.joinMulticast && o.listenPort != 1900))
        return {Status::InvalidArgument, "select a local IPv4 interface; multicast listening requires port 1900"};
#if defined(_WIN32)
    WSADATA data{}; if (WSAStartup(MAKEWORD(2,2), &data)) return failure;
    startup_ = true;
#endif
    const Socket s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#if defined(_WIN32)
    if (s == INVALID_SOCKET) { close(); return failure; }
#else
    if (s < 0) { close(); return failure; }
#endif
    socket_ = static_cast<std::intptr_t>(s); interface_ = o.interfaceAddress;
    const int reuse = 1;
    // Sharing SSDP port 1900 is intentional. Ephemeral active-discovery sockets
    // bind to the chosen address, while multicast listeners must use INADDR_ANY.
    if (o.joinMulticast && !option(s, SOL_SOCKET, SO_REUSEADDR, reuse)) { close(); return failure; }
    Endpoint bindTo{o.joinMulticast ? std::array<std::uint8_t,4>{} : o.interfaceAddress, o.listenPort};
    const auto local = address(bindTo);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&local), sizeof(local))) { close(); return failure; }
    in_addr sourceInterface{}; std::memcpy(&sourceInterface.s_addr, o.interfaceAddress.data(), 4);
    const MulticastOption ttl = o.multicastTtl, loop = o.multicastLoopback ? 1 : 0;
    if (!option(s, IPPROTO_IP, IP_MULTICAST_IF, sourceInterface) ||
        !option(s, IPPROTO_IP, IP_MULTICAST_TTL, ttl) || !option(s, IPPROTO_IP, IP_MULTICAST_LOOP, loop)) {
        close(); return failure;
    }
    if (o.joinMulticast) {
        ip_mreq request{}; request.imr_interface = sourceInterface;
        std::memcpy(&request.imr_multiaddr.s_addr, Multicast.address.data(), 4);
        if (!option(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, request)) { close(); return failure; }
        joined_ = true;
    }
#if defined(_WIN32)
    u_long enabled = 1;
    if (ioctlsocket(s, FIONBIO, &enabled)) { close(); return failure; }
#else
    const int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0 || fcntl(s, F_SETFL, flags | O_NONBLOCK)) { close(); return failure; }
#endif
    return {};
}
Result UdpSocket::localEndpoint(Endpoint& output) const noexcept {
    if (!isOpen()) return {Status::NotRunning, "UPnP socket is closed"};
    sockaddr_in local{}; Length bytes = sizeof(local);
    if (getsockname(static_cast<Socket>(socket_), reinterpret_cast<sockaddr*>(&local), &bytes)) return failure;
    Endpoint result{}; result.port = ntohs(local.sin_port); std::memcpy(result.address.data(), &local.sin_addr.s_addr, 4);
    if (result.address == std::array<std::uint8_t,4>{}) result.address = interface_;
    output = result; return {};
}
Result UdpSocket::send(std::string_view bytes, const Endpoint& to) noexcept {
    if (!isOpen()) return {Status::NotRunning, "UPnP socket is closed"};
    if (bytes.empty() || bytes.size() > MaximumDatagramBytes || (!isUnicast(to) && to != Multicast))
        return {Status::InvalidArgument, "invalid UPnP datagram or destination"};
    const auto destination = address(to);
    const auto sent = sendto(static_cast<Socket>(socket_), bytes.data(), static_cast<int>(bytes.size()), 0,
        reinterpret_cast<const sockaddr*>(&destination), sizeof(destination));
    if (sent < 0) return pending(error()) ? Result{Status::WouldBlock, "UDP send would block"} : failure;
    return static_cast<std::size_t>(sent) == bytes.size() ? Result{} : failure;
}
IoResult UdpSocket::receive(std::span<char> output, Endpoint& from) noexcept {
    if (!isOpen()) return {{Status::NotRunning, "UPnP socket is closed"}, 0};
    if (output.empty()) return {{Status::InvalidArgument, "empty UDP receive buffer"}, 0};
    // One extra byte detects truncation even on lwIP ports without recvmsg/MSG_TRUNC.
    std::array<char, MaximumDatagramBytes + 1> input{};
    sockaddr_in source{}; Length length = sizeof(source);
    const auto received = recvfrom(static_cast<Socket>(socket_), input.data(), static_cast<int>(input.size()), 0,
        reinterpret_cast<sockaddr*>(&source), &length);
    if (received < 0) {
        const auto code = error();
#if defined(_WIN32)
        if (code == WSAEMSGSIZE) return {{Status::TooLarge, "truncated UDP packet discarded"}, 0};
#endif
        return {pending(code) ? Result{Status::WouldBlock, "UDP receive would block"} : failure, 0};
    }
    if (static_cast<std::size_t>(received) > output.size() || static_cast<std::size_t>(received) > MaximumDatagramBytes)
        return {{Status::TooLarge, "truncated UDP packet discarded"}, 0};
    Endpoint peer{}; peer.port = ntohs(source.sin_port); std::memcpy(peer.address.data(), &source.sin_addr.s_addr, 4);
    std::memcpy(output.data(), input.data(), received); from = peer; return {{}, static_cast<std::size_t>(received)};
}
} // namespace upnp
