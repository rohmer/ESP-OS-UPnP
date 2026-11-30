#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// Bounded UPnP Device Architecture 1.0 / IPv4 SSDP profile. No SOAP, GENA,
// router port mapping, DNS resolution or automatic HTTP fetching is performed.
namespace upnp {
inline constexpr std::size_t MaximumDatagramBytes = 1536;
inline constexpr std::size_t MaximumLocationBytes = 255;
inline constexpr std::size_t MaximumTargetBytes = 127;
inline constexpr std::size_t MaximumUsnBytes = 191;
inline constexpr std::size_t DiscoveryCapacity = 16;
inline constexpr std::string_view RootDevice = "upnp:rootdevice";
inline constexpr std::string_view BasicDevice = "urn:schemas-upnp-org:device:Basic:1";
inline constexpr std::string_view ServerIdentity = "ESP-OS/1.0 UPnP/1.0 ESPOS-UPnP/1.0";

enum class Status : std::uint8_t {
    Ok, WouldBlock, InvalidArgument, Malformed, TooLarge, TransportError,
    NotRunning, Busy, ResourceLimit, Unsupported
};
struct Result {
    Status status{Status::Ok};
    const char* message{"ok"};
    explicit constexpr operator bool() const noexcept { return status == Status::Ok; }
};
struct Endpoint {
    std::array<std::uint8_t, 4> address{}; // Network octet order, not a host integer.
    std::uint16_t port{};
    bool operator==(const Endpoint&) const noexcept = default;
};
inline constexpr Endpoint Multicast{{239, 255, 255, 250}, 1900};
[[nodiscard]] bool isUnicast(const Endpoint&) noexcept;
[[nodiscard]] Result parseAddress(std::string_view, std::array<std::uint8_t, 4>&) noexcept;
[[nodiscard]] Result makeLocation(const Endpoint& httpServer, std::span<char> output,
                                  std::size_t& bytes) noexcept;

struct IoResult {
    Result result{};
    std::size_t bytes{};
};
class DatagramTransport {
public:
    virtual ~DatagramTransport() = default;
    virtual Result send(std::string_view bytes, const Endpoint& to) noexcept = 0;
    // Must be nonblocking; discard a truncated packet and report TooLarge.
    virtual IoResult receive(std::span<char> output, Endpoint& from) noexcept = 0;
};

enum class MessageKind : std::uint8_t { Search, Alive, Byebye, Response };
// Views borrow the input packet and expire when it is changed. Parser accepts
// extension headers but rejects duplicate names, folded lines and message bodies.
struct MessageView {
    MessageKind kind{};
    std::string_view target{}, usn{}, location{}, server{};
    std::uint32_t maxAge{};
    std::uint8_t mx{};
};
[[nodiscard]] Result parse(std::string_view packet, MessageView& output) noexcept;
[[nodiscard]] Result encodeSearch(std::string_view target, std::uint8_t mx,
                                  std::span<char> output, std::size_t& bytes) noexcept;
[[nodiscard]] bool validUuid(std::string_view uuid) noexcept; // 36 hex/hyphen characters, without uuid:.

struct DeviceConfig {
    std::string_view uuid{}; // Persist the same UUID across boots.
    std::string_view location{}; // HTTP URL of the descriptor, not a presentation page.
    std::uint32_t maxAgeSeconds{1800}; // 1800..86400.
    // Optional RFC1123 UTC DATE value, copied on start. Leave empty if time is
    // not known. Restart after updating this snapshot; a false date is worse.
    std::string_view date{};
};
struct Statistics {
    std::uint64_t received{}, sent{}, malformed{}, dropped{}, transportErrors{};
};
// Single caller/task owns each instance and transport. No reentrant callbacks.
// nowMs must be monotonic (e.g. esp_timer_get_time()/1000), not wall clock.
// poll performs at most 8 receives and 8 sends and never sleeps. UDP loss and
// temporary WouldBlock are normal: advertisements are retried on later polls.
class Device {
    struct Pending { Endpoint to{}; std::uint64_t due{}; std::uint64_t expires{}; std::uint8_t mask{}; };
    DatagramTransport* transport_{};
    std::array<char, 37> uuid_{};
    std::array<char, MaximumLocationBytes + 1> location_{};
    std::array<char, 30> date_{};
    std::array<Pending, 8> pending_{};
    std::array<char, MaximumDatagramBytes> packet_{};
    std::uint32_t maxAge_{1800}, random_{}, tokens_{12};
    std::uint64_t nextAlive_{}, nextToken_{}, lastNow_{};
    std::uint8_t aliveMask_{}, aliveRepeat_{};
    Statistics stats_{};
    Result transmit(MessageKind, std::uint8_t, const Endpoint&) noexcept;
public:
    Device() noexcept = default;
    ~Device() = default; // Explicit stop before closing the borrowed transport.
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    [[nodiscard]] Result start(DatagramTransport&, const DeviceConfig&, std::uint64_t nowMs,
                               std::uint32_t randomSeed) noexcept;
    [[nodiscard]] Result poll(std::uint64_t nowMs) noexcept;
    // Bounded best-effort byebye (two sets, six sends); always forgets state.
    [[nodiscard]] Result stop() noexcept;
    [[nodiscard]] bool running() const noexcept { return transport_ != nullptr; }
    [[nodiscard]] const Statistics& statistics() const noexcept { return stats_; }
};

struct DiscoveredDevice {
    std::array<char, MaximumUsnBytes + 1> usn{};
    std::array<char, MaximumTargetBytes + 1> target{};
    std::array<char, MaximumLocationBytes + 1> location{};
    Endpoint source{};
    std::uint64_t expiresAtMs{};
    bool occupied{};
};
enum class DiscoveryEvent : std::uint8_t { Added, Updated, Removed, Expired };
using DiscoveryCallback = void (*)(void*, DiscoveryEvent, const DiscoveredDevice&) noexcept;
// Cache keys are full USNs: one physical root may have three records. A full
// cache drops new records (never evicts another device). No remote URLs are fetched.
class Discovery {
    DatagramTransport* transport_{};
    std::array<DiscoveredDevice, DiscoveryCapacity> records_{};
    std::array<char, MaximumDatagramBytes> packet_{};
    DiscoveryCallback callback_{};
    void* context_{};
    std::uint64_t lastNow_{}, nextSearch_{};
    Statistics stats_{};
    bool polling_{};
public:
    [[nodiscard]] Result start(DatagramTransport&, std::uint64_t nowMs,
                               DiscoveryCallback callback = nullptr, void* context = nullptr) noexcept;
    // At most one search per second. mx is 1..5. Search once, then poll for
    // at least mx seconds. A 1900/group-joined socket also receives NOTIFY.
    [[nodiscard]] Result search(std::string_view target = RootDevice, std::uint8_t mx = 2) noexcept;
    [[nodiscard]] Result poll(std::uint64_t nowMs) noexcept;
    // A callback may stop discovery; that cancels the current poll immediately.
    // Recursive poll/start/search return Busy. Never destroy the owner/transport
    // from a callback; stopping invalidates callback record references.
    void stop() noexcept;
    [[nodiscard]] std::span<const DiscoveredDevice> records() const noexcept { return records_; }
    [[nodiscard]] const Statistics& statistics() const noexcept { return stats_; }
};

struct Description {
    std::string_view uuid{}, friendlyName{}, manufacturer{}, modelName{};
    std::string_view modelNumber{}, serialNumber{}, presentationUrl{};
};
inline constexpr std::size_t MaximumDescriptionBytes = 4096;
// XML 1.0 UTF-8, escaped fields, Basic:1 device with no services. Output receives
// a trailing NUL, excluded from bytes. Invalid UTF-8/control characters fail.
[[nodiscard]] Result encodeDescription(const Description&, std::span<char> output,
                                       std::size_t& bytes) noexcept;
} // namespace upnp
