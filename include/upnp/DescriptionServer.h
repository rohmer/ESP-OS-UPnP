#pragma once
#include <upnp/Upnp.h>

namespace upnp {
struct DescriptionServerConfig {
    std::uint16_t port{8080};
    // ESP-IDF netif implementation name (e.g. obtained with
    // esp_netif_get_netif_impl_name), required to avoid serving another interface.
    std::string_view interfaceName{};
    std::uint16_t controlPort{32769}; // Unique among simultaneous IDF HTTP servers.
    std::string_view contentLanguage{"en"}; // Bounded BCP47-style language tag.
};
// Optional native ESP-IDF HTTP server. A bounded Grasp PreferExternal descriptor
// context is transferred to the SDK with a matching release callback. stop joins
// the task before releasing it. A failed stop retains the handle for retry;
// even if the owner then dies, the SDK keeps valid callback data. Check stop's
// result explicitly to avoid leaving a server running. start/stop can block;
// call from the network/service worker,
// never an LVGL callback. Unsupported on desktop (codec/socket remain portable).
// Keep the object alive and externally serialize start/stop. Do not stop from
// within an HTTP callback. One server per instance, up to two HTTP connections.
class DescriptionServer {
    void* handle_{};
    void* context_{};
public:
    DescriptionServer() noexcept = default;
    ~DescriptionServer() noexcept;
    DescriptionServer(const DescriptionServer&) = delete;
    DescriptionServer& operator=(const DescriptionServer&) = delete;
    [[nodiscard]] Result start(const Description&, const DescriptionServerConfig&) noexcept;
    [[nodiscard]] Result stop() noexcept;
    [[nodiscard]] bool running() const noexcept { return handle_ != nullptr; }
    [[nodiscard]] std::string_view document() const noexcept;
};
} // namespace upnp
