#pragma once
#include <upnp/Upnp.h>

namespace upnp {
struct UdpOptions {
    // Required concrete local IPv4 address obtained after IP_EVENT_*_GOT_IP.
    // Restart the socket, descriptor URL and device after that address changes.
    // Selects multicast membership/output. A multicast listener binds ANY and
    // can also receive unicast sent to other local interfaces; this is not an
    // ingress-interface security filter. HTTP uses a separate interface bind.
    std::array<std::uint8_t, 4> interfaceAddress{};
    std::uint16_t listenPort{1900}; // Use 0 for active discovery on an ephemeral socket.
    bool joinMulticast{true};      // Device/passive discovery requires true + port 1900.
    std::uint8_t multicastTtl{4};  // UDA1.0 default; lower to 1 to confine to one subnet.
    bool multicastLoopback{false};
};
// lwIP / Winsock / POSIX, IPv4 only, no resolver and no waits. Socket/API calls
// are externally serialized. Open closes prior state, rollback closes on error.
class UdpSocket final : public DatagramTransport {
    std::intptr_t socket_{-1};
    std::array<std::uint8_t, 4> interface_{};
    bool startup_{}, joined_{};
public:
    UdpSocket() noexcept = default;
    ~UdpSocket() noexcept override;
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;
    [[nodiscard]] Result open(const UdpOptions&) noexcept;
    void close() noexcept;
    [[nodiscard]] bool isOpen() const noexcept { return socket_ != -1; }
    [[nodiscard]] Result localEndpoint(Endpoint&) const noexcept;
    Result send(std::string_view bytes, const Endpoint& to) noexcept override;
    IoResult receive(std::span<char>, Endpoint&) noexcept override;
};
} // namespace upnp
