#include <Upnp.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>
#include <protocol_examples_common.h>
#include <cstring>

namespace {
constexpr char tag[]="upnp_example";
// Device/cache/packet controls are deliberately static, not on app_main's stack.
upnp::UdpSocket deviceSocket, discoverySocket;
upnp::Device device;
upnp::Discovery discovery;
upnp::DescriptionServer description;
bool check(upnp::Result result,const char* action) {
    if(!result) ESP_LOGE(tag,"%s: %s (%u)",action,result.message,static_cast<unsigned>(result.status));
    return static_cast<bool>(result);
}
std::uint64_t nowMs(){return static_cast<std::uint64_t>(esp_timer_get_time()/1000);}
void discovered(void*,upnp::DiscoveryEvent event,const upnp::DiscoveredDevice& record) noexcept {
    // Metadata is untrusted LAN input. Do not automatically fetch LOCATION URLs
    // or treat any announcement as authentication/authorization.
    ESP_LOGI(tag,"Discovery event %u: %s",static_cast<unsigned>(event),record.usn.data());
}
void demo() {
    auto* netif=get_example_netif();esp_netif_ip_info_t initial{};
    if(!netif || esp_netif_get_ip_info(netif,&initial)!=ESP_OK) return;
    std::array<std::uint8_t,4> ip{};std::memcpy(ip.data(),&initial.ip.addr,4);
    char interfaceName[8]{};
    if(esp_netif_get_netif_impl_name(netif,interfaceName)!=ESP_OK) return;
    std::array<char,256> location{};std::size_t length{};
    if(!check(upnp::makeLocation({ip,CONFIG_UPNP_EXAMPLE_HTTP_PORT},location,length),"location")) return;
    // Start HTTP first: announce only a description that can actually be fetched.
    if(!check(description.start({CONFIG_UPNP_EXAMPLE_UUID,"ESP-OS panel","ESP-OS","Basic device"},
        {CONFIG_UPNP_EXAMPLE_HTTP_PORT,interfaceName}),"HTTP start")) return;
    if(!check(deviceSocket.open({ip,1900,true}),"SSDP socket")) {(void)description.stop();return;}
    if(!check(device.start(deviceSocket,{CONFIG_UPNP_EXAMPLE_UUID,{location.data(),length}},nowMs(),esp_random()),"device start")) {
        deviceSocket.close();(void)description.stop();return;
    }
    // NEVER share a transport between Device and Discovery: each drains receive.
    const bool discover=check(discoverySocket.open({ip,0,false}),"discovery socket") &&
        check(discovery.start(discoverySocket,nowMs(),discovered),"discovery start");
    if(discover) (void)check(discovery.search(),"search");
    ESP_LOGI(tag,"UPNP_READY %s",location.data());
    const auto end=nowMs()+static_cast<std::uint64_t>(CONFIG_UPNP_EXAMPLE_RUN_SECONDS)*1000;
    while(nowMs()<end) {
        esp_netif_ip_info_t current{};
        if(esp_netif_get_ip_info(netif,&current)!=ESP_OK || current.ip.addr!=initial.ip.addr || !esp_netif_is_netif_up(netif)) {
            ESP_LOGW(tag,"IP/link changed: stop and restart after a new GOT_IP event");break;
        }
        const auto now=nowMs();if(!check(device.poll(now),"device poll"))break;
        if(discover && !check(discovery.poll(now),"discovery poll"))break;
        vTaskDelay(pdMS_TO_TICKS(10)); // Caller yields; library never sleeps.
    }
    discovery.stop();discoverySocket.close();
    (void)check(device.stop(),"byebye");deviceSocket.close();
    // Stop waits for SDK HTTP callbacks before releasing Grasp-owned descriptor.
    (void)check(description.stop(),"HTTP stop");
    ESP_LOGI(tag,"UPNP_EXAMPLE_DONE");
}
}
extern "C" void app_main() {
    // Keep NVS on initialization errors; never erase application credentials.
    auto result=nvs_flash_init();
    if(result==ESP_OK)result=esp_netif_init();
    if(result==ESP_OK)result=esp_event_loop_create_default();
    if(result==ESP_OK)result=example_connect();
    if(result!=ESP_OK){ESP_LOGE(tag,"Network setup: %s",esp_err_to_name(result));return;}
    demo();(void)example_disconnect();
}
