#pragma once
#include <cstddef>
using esp_err_t = int;
inline constexpr esp_err_t ESP_OK=0,ESP_FAIL=-1;
using ssize_t = std::ptrdiff_t;
using httpd_handle_t = void*;
inline constexpr int HTTP_GET=0;
struct httpd_req_t { void* user_ctx{}; };
struct httpd_config_t {
    unsigned server_port{},ctrl_port{},max_open_sockets{},max_uri_handlers{},recv_wait_timeout{},send_wait_timeout{};
    bool lru_purge_enable{};
    struct ifreq* if_name{};
    void* global_user_ctx{};
    void (*global_user_ctx_free_fn)(void*){};
};
#define HTTPD_DEFAULT_CONFIG() httpd_config_t{}
struct httpd_uri_t { const char* uri{}; int method{}; esp_err_t (*handler)(httpd_req_t*){};void* user_ctx{}; };
esp_err_t httpd_start(httpd_handle_t*,const httpd_config_t*);
esp_err_t httpd_stop(httpd_handle_t);
esp_err_t httpd_register_uri_handler(httpd_handle_t,const httpd_uri_t*);
esp_err_t httpd_resp_set_type(httpd_req_t*,const char*);
esp_err_t httpd_resp_set_hdr(httpd_req_t*,const char*,const char*);
esp_err_t httpd_resp_send(httpd_req_t*,const char*,ssize_t);
