#include <Upnp.h>
#include <chrono>
#include <cstdio>
#include <string_view>
#include <thread>

namespace {
upnp::UdpSocket socket;
upnp::Discovery discovery;
std::uint64_t nowMs(){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count());}
void event(void*,upnp::DiscoveryEvent kind,const upnp::DiscoveredDevice& device) noexcept {
    std::printf("%u %s\n  %s\n",static_cast<unsigned>(kind),device.usn.data(),device.location.data());
}
bool check(upnp::Result r){if(!r)std::fprintf(stderr,"%s (%u)\n",r.message,static_cast<unsigned>(r.status));return static_cast<bool>(r);}
}
int main(int argc,char** argv){
    if(argc<2 || argc>3){std::fprintf(stderr,"Usage: upnp_example LOCAL_IPV4 [passive]\n");return 2;}
    std::array<std::uint8_t,4> ip{};if(!check(upnp::parseAddress(argv[1],ip)))return 2;
    const bool passive=argc==3 && std::string_view(argv[2])=="passive";
    if(argc==3 && !passive)return 2;
    if(!check(socket.open({ip,static_cast<std::uint16_t>(passive?1900:0),passive})))return 1;
    if(!check(discovery.start(socket,nowMs(),event)))return 1;
    if(!check(discovery.search()))return 1;
    const auto until=nowMs()+10000;
    while(nowMs()<until){if(!check(discovery.poll(nowMs())))return 1;std::this_thread::sleep_for(std::chrono::milliseconds(10));}
    discovery.stop();socket.close();return 0;
}
