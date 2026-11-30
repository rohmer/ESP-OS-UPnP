#include <upnp/DescriptionServer.h>
#include <esp_http_server.h>
#include <net/if.h>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {unsigned checks{},starts{},stops{},frees{};bool failStart{},failRegister{},failStop{};
httpd_config_t config;httpd_uri_t uri;std::string body,type,language,interfaceName;
#define CHECK(x) do{++checks;if(!(x)){std::fprintf(stderr,"%s:%d: %s\n",__FILE__,__LINE__,#x);std::exit(1);}}while(0)
constexpr upnp::Description description{"00112233-4455-6677-8899-aabbccddeeff","Panel","ESP-OS","Display"};
}
esp_err_t httpd_start(httpd_handle_t* output,const httpd_config_t* in){++starts;if(failStart)return ESP_FAIL;
config=*in;interfaceName=in->if_name->ifr_name;*output=&config;return ESP_OK;}
esp_err_t httpd_stop(httpd_handle_t handle){CHECK(handle==&config);++stops;if(failStop)return ESP_FAIL;
CHECK(config.global_user_ctx && config.global_user_ctx_free_fn);config.global_user_ctx_free_fn(config.global_user_ctx);config.global_user_ctx=nullptr;++frees;return ESP_OK;}
esp_err_t httpd_register_uri_handler(httpd_handle_t,const httpd_uri_t* in){uri=*in;return failRegister?ESP_FAIL:ESP_OK;}
esp_err_t httpd_resp_set_type(httpd_req_t*,const char* value){type=value;return ESP_OK;}
esp_err_t httpd_resp_set_hdr(httpd_req_t*,const char* name,const char* value){if(std::string(name)=="Content-Language")language=value;return ESP_OK;}
esp_err_t httpd_resp_send(httpd_req_t*,const char* data,ssize_t bytes){body.assign(data,bytes);return ESP_OK;}
int main(){
    upnp::DescriptionServer server;CHECK(!server.start(description,{}));CHECK(starts==0);
    CHECK(!server.start(description,{8080,"bad\r\n"}));
    CHECK(server.start(description,{8080,"st1"}));CHECK(server.running());CHECK(interfaceName=="st1");
    CHECK(config.max_open_sockets==2 && config.recv_wait_timeout==2);CHECK(std::string(uri.uri)=="/upnp/device.xml" && uri.method==HTTP_GET);
    CHECK(!server.start(description,{8080,"st1"}));httpd_req_t request{uri.user_ctx};CHECK(uri.handler(&request)==ESP_OK);
    CHECK(body==server.document());CHECK(type=="text/xml; charset=\"utf-8\"" && language=="en");
    failStop=true;CHECK(!server.stop());CHECK(server.running());CHECK(uri.handler(&request)==ESP_OK);CHECK(frees==0);
    failStop=false;CHECK(server.stop());CHECK(!server.running() && server.document().empty());CHECK(frees==1);CHECK(server.stop());CHECK(frees==1);
    failStart=true;CHECK(!server.start(description,{8080,"st1"}));CHECK(!server.running());failStart=false;
    failRegister=true;CHECK(!server.start(description,{8080,"st1"}));CHECK(!server.running());CHECK(frees==2);
    failStop=true;CHECK(!server.start(description,{8080,"st1"}));CHECK(server.running());failRegister=false;failStop=false;CHECK(server.stop());CHECK(frees==3);
    // Failed shutdown during destruction must leave the SDK with independently
    // owned callback data, not a pointer to the destroyed C++ wrapper.
    {upnp::DescriptionServer temporary;CHECK(temporary.start(description,{8080,"st1"}));request.user_ctx=uri.user_ctx;failStop=true;}
    CHECK(uri.handler(&request)==ESP_OK);CHECK(body.find("<friendlyName>Panel</friendlyName>")!=body.npos);
    failStop=false;CHECK(httpd_stop(&config)==ESP_OK);CHECK(frees==4);
    std::printf("UPNP_HTTP_LIFETIME_PASS %u checks\n",checks);
}
