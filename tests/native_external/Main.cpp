#include <Upnp.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <thread>
#include <vector>

namespace {
unsigned checks{};
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)
constexpr std::string_view uuid = "00112233-4455-6677-8899-aabbccddeeff";
constexpr upnp::Endpoint peer{{127,0,0,1}, 45678};
constexpr std::string_view location = "http://127.0.0.1:8080/upnp/device.xml";
struct Datagram { std::string text; upnp::Endpoint endpoint{}; };
class Transport final : public upnp::DatagramTransport {
public:
    std::deque<Datagram> input;
    std::vector<Datagram> output;
    unsigned receives{};
    bool blocked{}, failSend{}, failReceive{};
    upnp::Result send(std::string_view text, const upnp::Endpoint& to) noexcept override {
        if (blocked) return {upnp::Status::WouldBlock, "test blocked"};
        if (failSend) return {upnp::Status::TransportError, "test send failure"};
        output.push_back({std::string(text), to}); return {};
    }
    upnp::IoResult receive(std::span<char> bytes, upnp::Endpoint& from) noexcept override {
        ++receives;
        if (failReceive) return {{upnp::Status::TransportError,"test receive failure"},0};
        if (input.empty()) return {{upnp::Status::WouldBlock,"test idle"},0};
        const auto packet = input.front(); input.pop_front();
        if (packet.text.size() > bytes.size()) return {{upnp::Status::TooLarge,"test too large"},0};
        std::memcpy(bytes.data(), packet.text.data(), packet.text.size()); from = packet.endpoint;
        return {{}, packet.text.size()};
    }
};
std::string search(std::string_view target = upnp::RootDevice, unsigned mx = 1) {
    std::array<char,1537> output{}; std::size_t bytes{};
    CHECK(upnp::encodeSearch(target, static_cast<std::uint8_t>(mx), output, bytes));
    return {output.data(),bytes};
}
std::string advertisement(std::string_view id = uuid, unsigned age = 1800, bool bye = false) {
    const auto udn = "uuid:" + std::string(id);
    return "NOTIFY * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nNT: upnp:rootdevice\r\nNTS: " +
        std::string(bye ? "ssdp:byebye" : "ssdp:alive") + "\r\nUSN: " + udn + "::upnp:rootdevice\r\n" +
        (bye ? "" : "CACHE-CONTROL: max-age=" + std::to_string(age) + "\r\nLOCATION: " + std::string(location) +
        "\r\nSERVER: Vendor/1 UPnP/1.0 Test/1\r\n") + "\r\n";
}
upnp::MessageView parse(const std::string& packet) { upnp::MessageView m; CHECK(upnp::parse(packet,m)); return m; }
void codec() {
    upnp::MessageView m;
    auto s = search(); CHECK(upnp::parse(s,m)); CHECK(m.kind == upnp::MessageKind::Search && m.mx == 1 && m.target == upnp::RootDevice);
    auto valid = advertisement(); CHECK(upnp::parse(valid,m)); CHECK(m.maxAge == 1800 && m.location == location);
    auto bye = advertisement(uuid,1800,true); CHECK(upnp::parse(bye,m)); CHECK(m.kind == upnp::MessageKind::Byebye);
    std::vector<std::string> invalid{
        "", "M-SEARCH * HTTP/1.1\n\n", s.substr(0,s.size()-1), s+"body", s+"\r\n",
        "GET / HTTP/1.1\r\n\r\n", std::string(1537,'a')
    };
    auto mutate = [&](std::string text, std::string_view old, std::string_view replacement) {
        const auto at = text.find(old); CHECK(at != text.npos); text.replace(at,old.size(),replacement); invalid.push_back(text);
    };
    mutate(s,"MX: 1","MX: 0"); mutate(s,"MX: 1","MX: 6"); mutate(s,"MX: 1","MX: 1x");
    mutate(s,"MX: 1","MX: 42949672960"); mutate(s,"MX: 1","MX: -1");
    mutate(s,"MAN: \"ssdp:discover\"","MAN: ssdp:discover");
    mutate(s,"HOST: 239.255.255.250:1900","HOST: 239.255.255.250:1901");
    mutate(s,"MX: 1","MX: 1\r\nmx: 2"); mutate(s,"MX: 1"," MX: 1");
    mutate(s,"MX: 1","MX: 1\r\nContent-Length: 1"); mutate(s,"MX: 1","MX: 1\r\nTransfer-Encoding: chunked");
    mutate(s,"ST: upnp:rootdevice","ST: x\r\nInjected: value");
    mutate(valid,"max-age=1800","max-age=1800, max-age=1");
    mutate(valid,"max-age=1800","max-age=9999999999999");
    mutate(valid,"http://127.0.0.1:8080/upnp/device.xml","file:///etc/passwd");
    mutate(valid,"USN: uuid:","USN: bad:"); mutate(valid,"::upnp:rootdevice","::wrong");
    mutate(valid,"NTS: ssdp:alive","NTS: ssdp:update");
    mutate(valid,"LOCATION:","LOCATION\x01:");
    for (const auto& packet : invalid) CHECK(!upnp::parse(packet,m));
    auto mixed=s; mixed.replace(mixed.find("HOST"),4,"hOsT"); CHECK(upnp::parse(mixed,m));
    mutate(s,"ST: upnp:rootdevice",std::string("ST: ")+std::string(128,'x')); CHECK(!upnp::parse(invalid.back(),m));
    // Every truncation and every embedded NUL must fail; no borrowed partial view leaks.
    for (std::size_t i=0;i<s.size();++i) { CHECK(!upnp::parse(std::string_view(s).substr(0,i),m)); CHECK(m.target.empty()); }
    for (std::size_t i=0;i<valid.size();++i) { auto packet=valid;packet[i]='\0';CHECK(!upnp::parse(packet,m)); }
    std::array<char,1> tiny{}; std::size_t bytes=99;
    CHECK(!upnp::encodeSearch(upnp::RootDevice,1,tiny,bytes)); CHECK(bytes==0);
    CHECK(!upnp::encodeSearch("a\r\nInjected: yes",1,tiny,bytes));
    std::array<std::uint8_t,4> ip{}; CHECK(upnp::parseAddress("192.168.1.7",ip)); CHECK(ip[3]==7);
    for (auto text : {"1.2.3","1.2.3.4.5","256.1.1.1","+1.1.1.1","1..2.3","1.2.3.-4"}) CHECK(!upnp::parseAddress(text,ip));
    std::array<char,256> formatted{}; CHECK(upnp::makeLocation(peer,formatted,bytes));
    CHECK(std::string_view(formatted.data(),bytes)=="http://127.0.0.1:45678/upnp/device.xml");
    CHECK(!upnp::makeLocation({{},8080},formatted,bytes));
    std::array<char,4097> xml{};
    upnp::Description description{uuid,"Panel <&> \"'", "ESP-OS", "Display", "V1","S1","http://127.0.0.1/"};
    CHECK(upnp::encodeDescription(description,xml,bytes));
    const std::string document(xml.data(),bytes);
    CHECK(document.find("Panel &lt;&amp;&gt; &quot;&apos;")!=document.npos);
    CHECK(document.find("<UDN>uuid:"+std::string(uuid)+"</UDN>")!=document.npos);
    CHECK(document.find("<deviceType>"+std::string(upnp::BasicDevice))!=document.npos);
    CHECK(document.find("serviceList")==document.npos && xml[bytes]=='\0');
    CHECK(!upnp::encodeDescription(description,tiny,bytes));
    for (auto bad : {std::string("\xc0\xaf"),std::string("\xed\xa0\x80"),std::string("\xf4\x90\x80\x80"),std::string("a\x01")}) {
        description.friendlyName=bad; CHECK(!upnp::encodeDescription(description,xml,bytes));
    }
    description.friendlyName="Espa\xc3\xb1ol \xce\x95\xce\xbb"; CHECK(upnp::encodeDescription(description,xml,bytes));
    const std::string escaped(128,'&'),shortEscaped(64,'&');
    const auto longUrl=std::string("http://h/")+std::string(246,'&');
    description={uuid,escaped,escaped,escaped,shortEscaped,shortEscaped,longUrl};
    std::array<char,8192> oversizedOutput{};
    CHECK(!upnp::encodeDescription(description,oversizedOutput,bytes));CHECK(bytes==0);
    // Deterministic arbitrary-byte corpus stresses all bounded parser paths.
    std::uint32_t random=1;
    for(unsigned n=0;n<10000;++n) {
        random=random*1664525U+1013904223U; const auto length=random%1600;
        std::string packet(length,' ');
        for(char& c:packet){ random=random*1664525U+1013904223U;c=static_cast<char>(random>>24); }
        (void)upnp::parse(packet,m);
    }
}
void device() {
    Transport t; upnp::Device d; upnp::DeviceConfig config{uuid,location};
    CHECK(d.start(t,config,0,1)); CHECK(!d.start(t,config,0,1));
    t.input.push_back({search(),peer}); CHECK(d.poll(0)); CHECK(t.output.size()==3);
    for(const auto& packet:t.output){CHECK(packet.endpoint==upnp::Multicast);CHECK(parse(packet.text).kind==upnp::MessageKind::Alive);}
    CHECK(d.poll(100)); CHECK(t.output.size()==6); CHECK(d.poll(368)); CHECK(t.output.size()==6);
    CHECK(d.poll(369)); CHECK(t.output.size()==7); CHECK(t.output.back().endpoint==peer);
    auto response=parse(t.output.back().text); CHECK(response.kind==upnp::MessageKind::Response && response.target==upnp::RootDevice);
    CHECK(t.output.back().text.find("EXT:\r\n")!=std::string::npos);
    CHECK(!d.poll(368));
    CHECK(d.poll(900100)); CHECK(t.output.size()==10); // Refresh before 1800-second expiry.
    CHECK(d.stop()); CHECK(!d.running()); CHECK(t.output.size()==16);
    for(std::size_t i=10;i<16;++i) CHECK(parse(t.output[i].text).kind==upnp::MessageKind::Byebye);
    CHECK(d.stop()); CHECK(t.output.size()==16); CHECK(!d.poll(1000000));
    config.location="http://bad/\r\nINJECT: 1"; CHECK(!d.start(t,config,0,1)); config.location=location;
    config.maxAgeSeconds=1;CHECK(!d.start(t,config,0,1));config.maxAgeSeconds=1800;
    for(auto target : {std::string("ssdp:all"),"uuid:"+std::string(uuid),std::string(upnp::BasicDevice)}) {
        Transport io; upnp::Device server; CHECK(server.start(io,config,0,1));
        io.input.push_back({search(target),peer}); CHECK(server.poll(0)); CHECK(server.poll(500));
        CHECK(io.output.size()==(target=="ssdp:all"?9:7));
        for(std::size_t i=6;i<io.output.size();++i) CHECK(parse(io.output[i].text).kind==upnp::MessageKind::Response);
    }
    Transport blocked;upnp::Device retry;CHECK(retry.start(blocked,config,0,1));blocked.blocked=true;
    CHECK(retry.poll(0));CHECK(blocked.output.empty());blocked.blocked=false;CHECK(retry.poll(1));CHECK(blocked.output.size()==3);
    blocked.failSend=true;CHECK(!retry.poll(101));CHECK(retry.statistics().transportErrors==1);
    Transport flood;upnp::Device bounded;CHECK(bounded.start(flood,config,0,1));
    for(unsigned n=0;n<30;++n) flood.input.push_back({search("ssdp:all"),{{127,0,0,1},static_cast<std::uint16_t>(10000+n)}});
    CHECK(bounded.poll(0));CHECK(flood.input.size()==22);CHECK(bounded.poll(1));CHECK(flood.input.size()==14);
    CHECK(bounded.statistics().dropped>=12);const auto before=flood.output.size();CHECK(bounded.poll(700));CHECK(flood.output.size()-before<=8);
    Transport stale;upnp::Device expiry;CHECK(expiry.start(stale,config,0,1));stale.input.push_back({search(),peer});
    CHECK(expiry.poll(0));CHECK(expiry.poll(1001));CHECK(expiry.statistics().dropped==1);
}
struct Events { unsigned added{},updated{},removed{},expired{}; };
void notify(void* context,upnp::DiscoveryEvent event,const upnp::DiscoveredDevice& d) noexcept {
    auto& e=*static_cast<Events*>(context); CHECK(d.occupied);
    switch(event){case upnp::DiscoveryEvent::Added:++e.added;break;case upnp::DiscoveryEvent::Updated:++e.updated;break;
    case upnp::DiscoveryEvent::Removed:++e.removed;break;case upnp::DiscoveryEvent::Expired:++e.expired;break;}
}
struct StopContext { upnp::Discovery* owner; Transport* transport; upnp::DiscoveryEvent event; unsigned calls{}; };
void stopping(void* context,upnp::DiscoveryEvent event,const upnp::DiscoveredDevice&) noexcept {
    auto& state=*static_cast<StopContext*>(context);
    if(event!=state.event)return;
    ++state.calls;
    CHECK(state.owner->poll(0).status==upnp::Status::Busy);
    CHECK(state.owner->search().status==upnp::Status::Busy);
    state.owner->stop();
    CHECK(state.owner->start(*state.transport,0).status==upnp::Status::Busy);
}
void discovery() {
    Transport io;upnp::Discovery client;Events events;
    CHECK(client.start(io,0,notify,&events));CHECK(!client.start(io,0));CHECK(client.search());CHECK(!client.search());
    CHECK(parse(io.output.back().text).kind==upnp::MessageKind::Search);
    io.input.push_back({advertisement(uuid,2),peer});CHECK(client.poll(0));CHECK(events.added==1);
    CHECK(std::count_if(client.records().begin(),client.records().end(),[](auto& r){return r.occupied;})==1);
    io.input.push_back({advertisement(uuid,2),peer});CHECK(client.poll(1000));CHECK(events.updated==1);CHECK(client.search());
    CHECK(client.poll(2999));CHECK(events.expired==0);CHECK(client.poll(3000));CHECK(events.expired==1);
    io.input.push_back({advertisement(),peer});CHECK(client.poll(3001));
    io.input.push_back({advertisement(uuid,1800,true),{{127,0,0,2},1}});CHECK(client.poll(3002));CHECK(events.removed==0);
    io.input.push_back({advertisement(uuid,1800,true),peer});CHECK(client.poll(3003));CHECK(events.removed==1);
    for(unsigned n=0;n<17;++n){auto id=std::string(uuid);id.back()="0123456789abcdef"[n%16];id[0]=n==16?'1':'0';io.input.push_back({advertisement(id),peer});}
    CHECK(client.poll(4000));CHECK(client.poll(4001));CHECK(client.poll(4002));CHECK(client.statistics().dropped==1);
    CHECK(events.added==18);CHECK(!client.poll(4001));
    io.input.push_back({std::string(2000,'x'),peer});CHECK(client.poll(4003));CHECK(client.statistics().malformed==1);
    client.stop();CHECK(!client.search());CHECK(!client.poll(4004));
    for(auto event:{upnp::DiscoveryEvent::Added,upnp::DiscoveryEvent::Updated,upnp::DiscoveryEvent::Removed,upnp::DiscoveryEvent::Expired}) {
        Transport transport;upnp::Discovery owner;StopContext state{&owner,&transport,event};
        CHECK(owner.start(transport,0,stopping,&state));transport.input.push_back({advertisement(uuid,1),peer});
        CHECK(owner.poll(0));
        if(event==upnp::DiscoveryEvent::Updated)transport.input.push_back({advertisement(uuid,1),peer});
        if(event==upnp::DiscoveryEvent::Removed)transport.input.push_back({advertisement(uuid,1,true),peer});
        if(event!=upnp::DiscoveryEvent::Added)CHECK(owner.poll(event==upnp::DiscoveryEvent::Expired?1000:1));
        CHECK(state.calls==1);CHECK(owner.poll(1001).status==upnp::Status::NotRunning);
        CHECK(owner.start(transport,1001));owner.stop();
    }
}
// Actual nonblocking UDP sockets, bound only to loopback. Multicast output is
// captured, never sent on a LAN. The unicast search/reply uses the real codec,
// scheduler and receive/send paths with no mocked packet copying.
class LocalDeviceTransport final : public upnp::DatagramTransport {
public:
    upnp::UdpSocket socket;
    unsigned multicast{};
    upnp::Result send(std::string_view bytes,const upnp::Endpoint& to) noexcept override {
        if(to==upnp::Multicast){++multicast;return {};}
        return socket.send(bytes,to);
    }
    upnp::IoResult receive(std::span<char> out,upnp::Endpoint& from) noexcept override{return socket.receive(out,from);}
};
void sockets() {
    upnp::UdpSocket client;LocalDeviceTransport transport;
    upnp::UdpOptions options{{127,0,0,1},0,false};
    CHECK(client.open(options));CHECK(transport.socket.open(options));
    upnp::Endpoint endpoint;CHECK(transport.socket.localEndpoint(endpoint));CHECK(endpoint.port && endpoint.address==options.interfaceAddress);
    upnp::Device device;CHECK(device.start(transport,{uuid,location},0,1));
    CHECK(client.send(search(),endpoint));
    std::array<char,1536> packet{};upnp::Endpoint sender;
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    bool got=false;std::uint64_t now{};
    while(std::chrono::steady_clock::now()<until){
        CHECK(device.poll(now));const auto read=client.receive(packet,sender);
        if(read.result){upnp::MessageView m;CHECK(upnp::parse({packet.data(),read.bytes},m));CHECK(m.kind==upnp::MessageKind::Response);CHECK(sender==endpoint);got=true;break;}
        CHECK(read.result.status==upnp::Status::WouldBlock);now+=10;std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(got);CHECK(transport.multicast==6);
    CHECK(client.send(std::string(1536,'x'),endpoint));
    std::array<char,10> tiny{};bool discarded=false;
    for(unsigned n=0;n<200;++n){const auto read=transport.socket.receive(tiny,sender);if(read.result.status==upnp::Status::TooLarge){discarded=true;break;}
        CHECK(read.result.status==upnp::Status::WouldBlock);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    CHECK(discarded);CHECK(transport.socket.receive(packet,sender).result.status==upnp::Status::WouldBlock);
    CHECK(device.stop());client.close();CHECK(!client.isOpen());CHECK(!client.send("x",endpoint));
    CHECK(!client.open({{},1900,true}));CHECK(!client.isOpen());
    CHECK(!client.open({{127,0,0,1},0,true}));CHECK(client.open(options));client.close();
}
}
int main(int argc,char** argv){CHECK(argc==2);const std::string_view name=argv[1];
    if(name=="codec")codec();else if(name=="device")device();else if(name=="discovery")discovery();else if(name=="socket")sockets();else CHECK(false);
    std::printf("UPNP_%.*s_PASS %u checks\n",static_cast<int>(name.size()),name.data(),checks);return 0;}
