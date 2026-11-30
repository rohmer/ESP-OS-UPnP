#include <upnp/Upnp.h>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <limits>

namespace upnp {
namespace {
constexpr Result bad{Status::Malformed, "invalid SSDP message"};
constexpr Result argument{Status::InvalidArgument, "invalid UPnP argument"};
constexpr Result large{Status::TooLarge, "UPnP capacity exceeded"};
constexpr Result ok{};
constexpr std::string_view host = "239.255.255.250:1900";
char lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }
bool equal(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
        [](char x, char y) { return lower(x) == lower(y); });
}
std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}
bool visible(std::string_view s, std::size_t limit) noexcept {
    return !s.empty() && s.size() <= limit && std::all_of(s.begin(), s.end(),
        [](unsigned char c) { return c >= 33 && c <= 126; });
}
bool url(std::string_view s) noexcept {
    if (!visible(s, MaximumLocationBytes) || !s.starts_with("http://") ||
        s.find_first_of("@#\\\"<>") != s.npos) return false;
    const auto authority = s.substr(7, s.find('/', 7) == s.npos ? s.size() - 7 : s.find('/', 7) - 7);
    return !authority.empty() && authority.front() != ':' && authority.back() != ':';
}
bool target(std::string_view s, bool search) noexcept {
    if (!visible(s, MaximumTargetBytes)) return false;
    return s == RootDevice || (search && s == "ssdp:all") ||
        (s.starts_with("uuid:") && validUuid(s.substr(5))) ||
        (s.starts_with("urn:") && s.find(":device:") != s.npos) ||
        (s.starts_with("urn:") && s.find(":service:") != s.npos);
}
bool identity(std::string_view usn, std::string_view t) noexcept {
    if (usn.size() > MaximumUsnBytes || !usn.starts_with("uuid:") || usn.size() < 41 ||
        !validUuid(usn.substr(5, 36))) return false;
    if (t.starts_with("uuid:")) return usn == t;
    return usn.size() == 43 + t.size() && usn.substr(41, 2) == "::" && usn.substr(43) == t;
}
bool number(std::string_view s, std::uint32_t& n) noexcept {
    if (s.empty()) return false;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    return ec == std::errc{} && p == s.data() + s.size();
}
bool age(std::string_view s, std::uint32_t& n) noexcept {
    bool seen = false;
    while (!s.empty()) {
        const auto comma = s.find(',');
        const auto directive = trim(s.substr(0, comma));
        const auto eq = directive.find('=');
        if (equal(trim(directive.substr(0, eq)), "max-age")) {
            if (seen || eq == directive.npos || !number(trim(directive.substr(eq + 1)), n)) return false;
            seen = true;
        }
        if (comma == s.npos) break;
        s.remove_prefix(comma + 1);
    }
    return seen;
}
template<std::size_t N> void copy(std::array<char, N>& to, std::string_view from) noexcept {
    to.fill(0);
    if (!from.empty()) std::memcpy(to.data(), from.data(), from.size());
}
struct Writer {
    std::span<char> out;
    std::size_t size{};
    bool good{true};
    void text(std::string_view s) noexcept {
        if (s.empty()) return;
        if (!good || s.size() >= out.size() - size) { good = false; return; }
        std::memcpy(out.data() + size, s.data(), s.size()); size += s.size();
    }
    void integer(std::uint32_t n) noexcept {
        std::array<char, 11> digits{};
        const auto [p, ec] = std::to_chars(digits.data(), digits.data() + digits.size(), n);
        if (ec != std::errc{}) { good = false; return; }
        text({digits.data(), static_cast<std::size_t>(p - digits.data())});
    }
    void field(std::string_view key, std::string_view value) noexcept { text(key); text(": "); text(value); text("\r\n"); }
    Result finish(std::size_t& bytes) noexcept {
        bytes = 0;
        if (!good || out.empty()) return large;
        out[size] = '\0'; bytes = size; return ok;
    }
};
std::uint64_t add(std::uint64_t a, std::uint64_t b) noexcept {
    return b > std::numeric_limits<std::uint64_t>::max() - a ? std::numeric_limits<std::uint64_t>::max() : a + b;
}
// XML 1.0 legal scalar values; reject malformed, overlong and surrogate UTF-8.
bool utf8(std::string_view s, std::size_t maximum) noexcept {
    if (s.size() > maximum) return false;
    for (std::size_t i = 0; i < s.size();) {
        const auto first = static_cast<unsigned char>(s[i++]);
        std::uint32_t cp = first; unsigned extra{}; std::uint32_t minimum{};
        if (first >= 0xc2 && first <= 0xdf) { cp &= 31; extra = 1; minimum = 0x80; }
        else if (first >= 0xe0 && first <= 0xef) { cp &= 15; extra = 2; minimum = 0x800; }
        else if (first >= 0xf0 && first <= 0xf4) { cp &= 7; extra = 3; minimum = 0x10000; }
        else if (first >= 0x80) return false;
        while (extra--) {
            if (i == s.size()) return false;
            const auto c = static_cast<unsigned char>(s[i++]);
            if ((c & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (c & 63);
        }
        if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff) ||
            cp == 0xfffe || cp == 0xffff || (cp < 32 && cp != 9 && cp != 10 && cp != 13)) return false;
    }
    return true;
}
void xml(Writer& w, std::string_view s) noexcept {
    for (char c : s) {
        switch (c) {
        case '&': w.text("&amp;"); break; case '<': w.text("&lt;"); break;
        case '>': w.text("&gt;"); break; case '\"': w.text("&quot;"); break;
        case '\'': w.text("&apos;"); break; default: w.text({&c, 1}); break;
        }
    }
}
void element(Writer& w, std::string_view name, std::string_view value) noexcept {
    if (value.empty()) return;
    w.text("<"); w.text(name); w.text(">"); xml(w, value); w.text("</"); w.text(name); w.text(">");
}
} // namespace

bool validUuid(std::string_view s) noexcept {
    if (s.size() != 36) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (s[i] != '-') return false; }
        else if (!((s[i] >= '0' && s[i] <= '9') || (lower(s[i]) >= 'a' && lower(s[i]) <= 'f'))) return false;
    }
    return true;
}
bool isUnicast(const Endpoint& e) noexcept {
    return e.port && e.address[0] != 0 && e.address[0] < 224 && e.address != std::array<std::uint8_t, 4>{255,255,255,255};
}
Result parseAddress(std::string_view s, std::array<std::uint8_t, 4>& output) noexcept {
    std::array<std::uint8_t, 4> result{};
    for (std::size_t i = 0; i < 4; ++i) {
        const auto dot = s.find('.'); const auto part = s.substr(0, dot);
        std::uint32_t n{};
        if (!number(part, n) || n > 255 || (i < 3 && dot == s.npos) || (i == 3 && dot != s.npos)) return argument;
        result[i] = static_cast<std::uint8_t>(n);
        if (i < 3) s.remove_prefix(dot + 1);
    }
    output = result; return ok;
}
Result makeLocation(const Endpoint& e, std::span<char> output, std::size_t& bytes) noexcept {
    bytes = 0; if (!isUnicast(e)) return argument;
    Writer w{output}; w.text("http://");
    for (std::size_t i = 0; i < 4; ++i) { if (i) w.text("."); w.integer(e.address[i]); }
    w.text(":"); w.integer(e.port); w.text("/upnp/device.xml"); return w.finish(bytes);
}
Result parse(std::string_view input, MessageView& output) noexcept {
    output = {};
    if (input.size() > MaximumDatagramBytes) return large;
    if (!input.ends_with("\r\n\r\n")) return bad;
    for (unsigned char c : input) if ((c < 32 && c != '\r' && c != '\n' && c != '\t') || c == 127) return bad;
    const auto first = input.find("\r\n");
    if (first == input.npos || first > 64) return bad;
    MessageView m;
    const auto line = input.substr(0, first);
    if (line == "M-SEARCH * HTTP/1.1") m.kind = MessageKind::Search;
    else if (line == "NOTIFY * HTTP/1.1") m.kind = MessageKind::Alive;
    else if (line == "HTTP/1.1 200 OK") m.kind = MessageKind::Response;
    else return bad;
    struct Header { std::string_view name, value; };
    std::array<Header, 24> headers{}; std::size_t count{};
    input.remove_prefix(first + 2);
    while (input != "\r\n") {
        const auto end = input.find("\r\n");
        if (end == input.npos || end == 0 || end > 512 || count == headers.size()) return bad;
        const auto row = input.substr(0, end); const auto colon = row.find(':');
        if (colon == row.npos || colon == 0) return bad;
        const auto name = row.substr(0, colon);
        for (unsigned char c : name) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '.')) return bad;
        const auto value = trim(row.substr(colon + 1));
        for (unsigned char c : value) if (c < 32 || c > 126) return bad;
        for (std::size_t i = 0; i < count; ++i) if (equal(headers[i].name, name)) return bad;
        headers[count++] = {name, value}; input.remove_prefix(end + 2);
    }
    auto get = [&](std::string_view key) noexcept -> const Header* {
        for (std::size_t i = 0; i < count; ++i) if (equal(headers[i].name, key)) return &headers[i];
        return nullptr;
    };
    auto value = [&](std::string_view key) noexcept { const auto p = get(key); return p ? p->value : std::string_view{}; };
    if (get("TRANSFER-ENCODING") || (get("CONTENT-LENGTH") && value("CONTENT-LENGTH") != "0")) return bad;
    if (m.kind == MessageKind::Search) {
        std::uint32_t mx{}; m.target = value("ST");
        if (value("HOST") != host || value("MAN") != "\"ssdp:discover\"" ||
            !number(value("MX"), mx) || mx < 1 || mx > 5 || !target(m.target, true)) return bad;
        m.mx = static_cast<std::uint8_t>(mx);
    } else {
        m.target = value(m.kind == MessageKind::Response ? "ST" : "NT"); m.usn = value("USN");
        if (!target(m.target, false) || !identity(m.usn, m.target)) return bad;
        if (m.kind != MessageKind::Response) {
            if (value("HOST") != host) return bad;
            if (value("NTS") == "ssdp:byebye") m.kind = MessageKind::Byebye;
            else if (value("NTS") != "ssdp:alive") return bad;
        } else if (!get("EXT") || !value("EXT").empty()) return bad;
        if (m.kind != MessageKind::Byebye) {
            m.location = value("LOCATION"); m.server = value("SERVER");
            if (!url(m.location) || m.server.empty() || m.server.size() > 128 ||
                !age(value("CACHE-CONTROL"), m.maxAge)) return bad;
        }
    }
    output = m; return ok;
}
Result encodeSearch(std::string_view t, std::uint8_t mx, std::span<char> output, std::size_t& bytes) noexcept {
    bytes = 0; if (!target(t, true) || mx < 1 || mx > 5) return argument;
    Writer w{output}; w.text("M-SEARCH * HTTP/1.1\r\n"); w.field("HOST", host);
    w.field("MAN", "\"ssdp:discover\""); w.text("MX: "); w.integer(mx); w.text("\r\n");
    w.field("ST", t); w.text("\r\n"); return w.finish(bytes);
}

Result Device::start(DatagramTransport& transport, const DeviceConfig& c, std::uint64_t now, std::uint32_t seed) noexcept {
    if (running()) return {Status::Busy, "stop UPnP device before restarting"};
    if (!validUuid(c.uuid) || !url(c.location) || c.maxAgeSeconds < 1800 || c.maxAgeSeconds > 86400 ||
        (!c.date.empty() && (c.date.size() != 29 || c.date.find_first_of("\r\n") != c.date.npos || !c.date.ends_with(" GMT")))) return argument;
    for (unsigned char ch : c.date) if (ch < 32 || ch > 126) return argument;
    copy(uuid_, c.uuid); copy(location_, c.location); copy(date_, c.date);
    maxAge_ = c.maxAgeSeconds; random_ = seed ? seed : 0x9e3779b9U; pending_ = {}; stats_ = {};
    tokens_ = 12; nextToken_ = add(now, 1000); nextAlive_ = now; aliveMask_ = 7; aliveRepeat_ = 2;
    lastNow_ = now; transport_ = &transport; return ok;
}
Result Device::transmit(MessageKind kind, std::uint8_t index, const Endpoint& to) noexcept {
    std::array<char, 42> udn{}; Writer u{udn}; u.text("uuid:"); u.text(uuid_.data()); std::size_t udnBytes{}; (void)u.finish(udnBytes);
    const auto t = index == 0 ? RootDevice : index == 1 ? std::string_view(udn.data(), udnBytes) : BasicDevice;
    Writer w{packet_};
    w.text(kind == MessageKind::Response ? "HTTP/1.1 200 OK\r\n" : "NOTIFY * HTTP/1.1\r\n");
    if (kind != MessageKind::Response) w.field("HOST", host);
    if (kind != MessageKind::Byebye) {
        w.text("CACHE-CONTROL: max-age="); w.integer(maxAge_); w.text("\r\n");
        w.field("LOCATION", location_.data()); w.field("SERVER", ServerIdentity);
    }
    if (kind == MessageKind::Response) { w.text("EXT:\r\n"); if (date_[0]) w.field("DATE", date_.data()); }
    w.field(kind == MessageKind::Response ? "ST" : "NT", t);
    if (kind != MessageKind::Response) w.field("NTS", kind == MessageKind::Byebye ? "ssdp:byebye" : "ssdp:alive");
    w.text("USN: "); w.text({udn.data(), udnBytes}); if (index != 1) { w.text("::"); w.text(t); }
    w.text("\r\n\r\n"); std::size_t bytes{}; const auto built = w.finish(bytes); if (!built) return built;
    const auto r = transport_->send({packet_.data(), bytes}, to);
    if (r) ++stats_.sent; else if (r.status != Status::WouldBlock) ++stats_.transportErrors;
    return r;
}
Result Device::poll(std::uint64_t now) noexcept {
    if (!running()) return {Status::NotRunning, "UPnP device is stopped"};
    if (now < lastNow_) return argument;
    lastNow_ = now;
    if (now >= nextToken_) {
        const auto earned = 1 + (now - nextToken_) / 1000;
        tokens_ = static_cast<std::uint32_t>(std::min<std::uint64_t>(12, tokens_ + std::min<std::uint64_t>(12, earned)));
        nextToken_ = add(now, 1000);
    }
    unsigned sent{};
    if (now >= nextAlive_) {
        if (!aliveMask_) { aliveMask_ = 7; aliveRepeat_ = 2; }
        for (std::uint8_t i = 0; i < 3; ++i) if (aliveMask_ & (1U << i)) {
            const auto r = transmit(MessageKind::Alive, i, Multicast);
            if (!r) { if (r.status == Status::WouldBlock) break; return r; }
            aliveMask_ &= static_cast<std::uint8_t>(~(1U << i)); ++sent;
        }
        if (!aliveMask_) {
            if (--aliveRepeat_) { aliveMask_ = 7; nextAlive_ = add(now, 100); }
            else nextAlive_ = add(now, static_cast<std::uint64_t>(maxAge_) * 500);
        }
    }
    for (auto& p : pending_) {
        if (!p.mask) continue;
        if (now >= p.expires) { p = {}; ++stats_.dropped; continue; }
        if (now < p.due) continue;
        for (std::uint8_t i = 0; i < 3 && sent < 8; ++i) if (p.mask & (1U << i)) {
            const auto r = transmit(MessageKind::Response, i, p.to);
            if (!r) { if (r.status == Status::WouldBlock) break; return r; }
            p.mask &= static_cast<std::uint8_t>(~(1U << i)); ++sent;
        }
    }
    for (unsigned received = 0; received < 8; ++received) {
        Endpoint from; const auto io = transport_->receive(packet_, from);
        if (!io.result) {
            if (io.result.status == Status::WouldBlock) break;
            if (io.result.status == Status::TooLarge || io.result.status == Status::Malformed) { ++stats_.malformed; continue; }
            ++stats_.transportErrors; return io.result;
        }
        ++stats_.received; MessageView m;
        if (io.bytes > packet_.size() || !isUnicast(from) || !parse({packet_.data(), io.bytes}, m)) { ++stats_.malformed; continue; }
        if (m.kind != MessageKind::Search) continue;
        std::uint8_t mask{};
        if (m.target == "ssdp:all") mask = 7;
        else if (m.target == RootDevice) mask = 1;
        else if (m.target == BasicDevice) mask = 4;
        else if (m.target.starts_with("uuid:") && m.target.substr(5) == uuid_.data()) mask = 2;
        if (!mask) continue;
        const auto cost = static_cast<std::uint32_t>((mask & 1 ? 1 : 0) + (mask & 2 ? 1 : 0) + (mask & 4 ? 1 : 0));
        auto empty = pending_.end(); bool duplicate = false;
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            if (!it->mask && empty == pending_.end()) empty = it;
            if (it->mask && it->to == from) duplicate = true;
        }
        if (duplicate || empty == pending_.end() || tokens_ < cost) { ++stats_.dropped; continue; }
        tokens_ -= cost; random_ ^= random_ << 13; random_ ^= random_ >> 17; random_ ^= random_ << 5;
        *empty = {from, add(now, random_ % (static_cast<std::uint32_t>(m.mx) * 1000)), add(now, static_cast<std::uint32_t>(m.mx) * 1000), mask};
    }
    return ok;
}
Result Device::stop() noexcept {
    Result result{};
    if (running()) for (unsigned repeat = 0; repeat < 2; ++repeat) for (std::uint8_t i = 0; i < 3; ++i) {
        const auto r = transmit(MessageKind::Byebye, i, Multicast); if (!r && result) result = r;
    }
    transport_ = nullptr; pending_ = {}; aliveMask_ = 0; return result;
}

Result Discovery::start(DatagramTransport& transport, std::uint64_t now, DiscoveryCallback callback, void* context) noexcept {
    if (polling_) return {Status::Busy, "discovery callback/poll is active"};
    if (transport_) return {Status::Busy, "stop discovery before restarting"};
    records_ = {}; stats_ = {}; lastNow_ = now; nextSearch_ = now;
    callback_ = callback; context_ = context; transport_ = &transport; return ok;
}
Result Discovery::search(std::string_view t, std::uint8_t mx) noexcept {
    if (polling_) return {Status::Busy, "discovery callback/poll is active"};
    if (!transport_) return {Status::NotRunning, "UPnP discovery is stopped"};
    if (lastNow_ < nextSearch_) return {Status::Busy, "UPnP search rate limit"};
    std::size_t bytes{}; const auto built = encodeSearch(t, mx, packet_, bytes); if (!built) return built;
    const auto r = transport_->send({packet_.data(), bytes}, Multicast);
    if (r) { ++stats_.sent; nextSearch_ = add(lastNow_, 1000); }
    else if (r.status != Status::WouldBlock) ++stats_.transportErrors;
    return r;
}
Result Discovery::poll(std::uint64_t now) noexcept {
    if (polling_) return {Status::Busy, "discovery callback/poll is active"};
    if (!transport_) return {Status::NotRunning, "UPnP discovery is stopped"};
    if (now < lastNow_) return argument;
    struct Guard { bool& active; ~Guard() { active = false; } } guard{polling_};
    polling_ = true;
    lastNow_ = now;
    for (auto& record : records_) if (record.occupied && now >= record.expiresAtMs) {
        if (callback_) callback_(context_, DiscoveryEvent::Expired, record);
        if (!transport_) return ok;
        record = {};
    }
    for (unsigned received = 0; received < 8; ++received) {
        Endpoint from; const auto io = transport_->receive(packet_, from);
        if (!io.result) {
            if (io.result.status == Status::WouldBlock) break;
            if (io.result.status == Status::TooLarge || io.result.status == Status::Malformed) { ++stats_.malformed; continue; }
            ++stats_.transportErrors; return io.result;
        }
        ++stats_.received; MessageView m;
        if (io.bytes > packet_.size() || !isUnicast(from) || !parse({packet_.data(), io.bytes}, m)) { ++stats_.malformed; continue; }
        if (m.kind == MessageKind::Search) continue;
        auto found = records_.end(); auto empty = records_.end();
        for (auto it = records_.begin(); it != records_.end(); ++it) {
            if (it->occupied && std::string_view(it->usn.data()) == m.usn) found = it;
            if (!it->occupied && empty == records_.end()) empty = it;
        }
        if (m.kind == MessageKind::Byebye || m.maxAge == 0) {
            if (found != records_.end() && found->source.address == from.address) {
                if (callback_) callback_(context_, DiscoveryEvent::Removed, *found);
                if (!transport_) return ok;
                *found = {};
            }
            continue;
        }
        const auto event = found == records_.end() ? DiscoveryEvent::Added : DiscoveryEvent::Updated;
        if (found == records_.end()) found = empty;
        if (found == records_.end()) { ++stats_.dropped; continue; }
        copy(found->usn, m.usn); copy(found->target, m.target); copy(found->location, m.location);
        found->source = from; found->occupied = true;
        found->expiresAtMs = add(now, static_cast<std::uint64_t>(std::min<std::uint32_t>(m.maxAge, 86400)) * 1000);
        if (callback_) callback_(context_, event, *found);
        if (!transport_) return ok;
    }
    return ok;
}
void Discovery::stop() noexcept { transport_ = nullptr; records_ = {}; callback_ = nullptr; context_ = nullptr; }

Result encodeDescription(const Description& d, std::span<char> output, std::size_t& bytes) noexcept {
    bytes = 0;
    if (!validUuid(d.uuid) || d.friendlyName.empty() || d.manufacturer.empty() || d.modelName.empty() ||
        !utf8(d.friendlyName, 128) || !utf8(d.manufacturer, 128) || !utf8(d.modelName, 128) ||
        !utf8(d.modelNumber, 64) || !utf8(d.serialNumber, 64) ||
        (!d.presentationUrl.empty() && !url(d.presentationUrl))) return argument;
    Writer w{output.first(std::min(output.size(), MaximumDescriptionBytes + 1))};
    w.text("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<root xmlns=\"urn:schemas-upnp-org:device-1-0\"><specVersion><major>1</major><minor>0</minor></specVersion><device>");
    element(w, "deviceType", BasicDevice); element(w, "friendlyName", d.friendlyName);
    element(w, "manufacturer", d.manufacturer); element(w, "modelName", d.modelName);
    element(w, "modelNumber", d.modelNumber); element(w, "serialNumber", d.serialNumber);
    w.text("<UDN>uuid:"); w.text(d.uuid); w.text("</UDN>"); element(w, "presentationURL", d.presentationUrl);
    w.text("</device></root>\r\n"); return w.finish(bytes);
}
} // namespace upnp
