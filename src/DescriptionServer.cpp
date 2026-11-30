#include <upnp/DescriptionServer.h>
#include <cstring>
#include <memory>
#if defined(ESP_PLATFORM)
#include <grasp/Allocation.h>
#include <esp_http_server.h>
#include <net/if.h>
#endif

namespace upnp {
namespace {
struct Context {
    std::array<char, MaximumDescriptionBytes + 1> xml{};
    std::array<char, 32> language{};
    std::size_t bytes{};
#if defined(ESP_PLATFORM)
    struct ifreq netifRequest{};
#endif
};
#if defined(ESP_PLATFORM)
void releaseContext(void* pointer) noexcept {
    std::destroy_at(static_cast<Context*>(pointer)); grasp::free(pointer);
}
#endif
}
DescriptionServer::~DescriptionServer() noexcept { (void)stop(); }
std::string_view DescriptionServer::document() const noexcept {
    const auto* context = static_cast<const Context*>(context_);
    return context ? std::string_view(context->xml.data(), context->bytes) : std::string_view{};
}
Result DescriptionServer::start(const Description& description, const DescriptionServerConfig& options) noexcept {
    if (running()) return {Status::Busy, "description server already running"};
    if (!options.port || !options.controlPort || options.interfaceName.empty() || options.interfaceName.size() > 15 ||
        options.interfaceName.find('\0') != options.interfaceName.npos || options.contentLanguage.empty() ||
        options.contentLanguage.size() > 31)
        return {Status::InvalidArgument, "select the HTTP server port and ESP-IDF interface name"};
    for (unsigned char c : options.interfaceName) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '_' || c == '-')) return {Status::InvalidArgument, "invalid interface name"};
    for (unsigned char c : options.contentLanguage) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-')) return {Status::InvalidArgument, "invalid content language"};
#if defined(ESP_PLATFORM)
    if (options.interfaceName.size() >= sizeof(Context::netifRequest.ifr_name)) return {Status::InvalidArgument, "interface name too long"};
    auto* context = static_cast<Context*>(grasp::allocate(sizeof(Context), grasp::Placement::PreferExternal));
    if (!context) return {Status::ResourceLimit, "could not allocate UPnP description context"};
    std::construct_at(context);
    std::memcpy(context->netifRequest.ifr_name, options.interfaceName.data(), options.interfaceName.size());
    const auto encoded = encodeDescription(description, context->xml, context->bytes);
    if (!encoded) { releaseContext(context); return encoded; }
    std::memcpy(context->language.data(), options.contentLanguage.data(), options.contentLanguage.size());
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = options.port; config.ctrl_port = options.controlPort; config.if_name = &context->netifRequest;
    config.max_open_sockets = 2; config.max_uri_handlers = 1; config.lru_purge_enable = true;
    config.recv_wait_timeout = 2; config.send_wait_timeout = 2;
    config.global_user_ctx = context; config.global_user_ctx_free_fn = releaseContext;
    httpd_handle_t server{};
    if (httpd_start(&server, &config) != ESP_OK) { releaseContext(context); return {Status::TransportError, "could not start description HTTP server"}; }
    handle_ = server; context_ = context; // SDK owns context after a successful start.
    httpd_uri_t handler{}; handler.uri = "/upnp/device.xml"; handler.method = HTTP_GET; handler.user_ctx = context;
    handler.handler = [](httpd_req_t* request) -> esp_err_t {
        const auto* context = static_cast<const Context*>(request->user_ctx);
        // UDA requires Content-Language if a caller supplies Accept-Language.
        if (httpd_resp_set_type(request, "text/xml; charset=\"utf-8\"") != ESP_OK ||
            httpd_resp_set_hdr(request, "Content-Language", context->language.data()) != ESP_OK ||
            httpd_resp_set_hdr(request, "Cache-Control", "no-cache") != ESP_OK) return ESP_FAIL;
        return httpd_resp_send(request, context->xml.data(), static_cast<ssize_t>(context->bytes));
    };
    if (httpd_register_uri_handler(server, &handler) != ESP_OK) {
        (void)stop(); return {Status::TransportError, "could not register description URI; retry stop if running"};
    }
    return {};
#else
    (void)description;
    return {Status::Unsupported, "description HTTP adapter requires ESP-IDF"};
#endif
}
Result DescriptionServer::stop() noexcept {
#if defined(ESP_PLATFORM)
    if (handle_) {
        if (httpd_stop(handle_) != ESP_OK) return {Status::TransportError, "could not stop description HTTP server"};
        handle_ = nullptr; context_ = nullptr;
    }
#endif
    return {};
}
} // namespace upnp
