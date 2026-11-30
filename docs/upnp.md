# UPnP local discovery and announcements

ESP-OS provides an optional C++20 `upnp` component for **IPv4 SSDP local device
discovery and a UPnP Basic:1 device description**. Enable **UPnP** in Project
Creator (`libraries.upnp: true`) to include the caller-owned library.
The separate `upnp.enabled: true` configuration enables the
[automatic Wi-Fi service](network-services.md), with configurable device name,
description port and announcement lifetime. Library-only mode does not create
a network task or choose credentials.

This is a deliberately limited UPnP Device Architecture 1.0 profile: alive and
byebye announcements, randomized M-SEARCH replies, active/passive discovery,
and an ESP-IDF HTTP XML descriptor. It provides no SOAP actions, GENA eventing,
embedded devices, IPv6 discovery, UDA1.1 boot/config identifiers, router
administration, NAT traversal or port mapping. A Basic:1 device may have no
services; the XML omits `serviceList`. This library does not claim UPnP
certification or make a device into a media renderer or Home Assistant entity.

## Build and include

```cmake
idf_component_register(SRCS main.cpp PRIV_REQUIRES upnp)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_20)
```

```cpp
#include <Upnp.h>
```

The IDF component privately requires `lwip`, `esp_http_server` and `grasp`.
Core protocol/cache/socket controls are bounded arrays without heap allocation.
The HTTP server transfers one approximately 4 KiB descriptor context allocated
with **Grasp PreferExternal** to the SDK, with a matching Grasp release callback.
The SDK owns its HTTP task/socket allocations. No global allocation hooks are used.
Desktop builds expose codec/device/discovery/UDP through `upnp::upnp`;
`DescriptionServer::start` returns `Unsupported` there.

## Startup and shutdown

Use a network worker or the application task, after `IP_EVENT_*_GOT_IP`:

1. Obtain the selected interface's concrete IPv4 address and implementation name
   using `esp_netif_get_ip_info` and `esp_netif_get_netif_impl_name`.
2. Format its HTTP descriptor URL using `makeLocation({ipv4, 8080}, ...)`.
   The helper rejects an unspecified or multicast address, so advertisements
   never use `0.0.0.0`. Use the same address and port that the HTTP server serves.
3. Start `DescriptionServer` with that interface name and port. Its GET resource
   is `/upnp/device.xml`. Default HTTP port is 8080 and SDK control port is
   32769; choose a distinct control port if another IDF HTTP server is running.
4. Open a `UdpSocket` with that interface address, port 1900 and multicast join
   enabled. Start `Device` with a persistent UUID, descriptor URL, monotonic
   timestamp and `esp_random()` seed. Call `poll` about every 10–20 ms.
5. To discover other devices, create a **separate** socket and `Discovery`.
   For active discovery bind an ephemeral port with multicast join disabled;
   for passive NOTIFY reception bind port 1900 and join the group. Call `search`,
   then continue polling for at least the requested MX seconds.
6. Stop discovery; send device byebye using `Device::stop`; close UDP sockets;
   then stop the HTTP server. Check every result. On IP loss/change, stop and
   recreate these services and their descriptor URL after the next GOT_IP.

**One receive consumer per `DatagramTransport`.** `Device::poll` and
`Discovery::poll` each drain received datagrams; sharing a socket between them
loses searches/announcements. Instance methods and callbacks are externally
serialized. Discovery callbacks may call `stop`, which immediately cancels the
current poll. Recursive `poll`, `start` or `search` returns `Busy` until that poll
returns. Never delete the owner or transport from a callback; stopping also
invalidates its record reference. Other methods must not reenter an active
instance. The borrowed transport must
remain alive and open for all protocol calls. Use explicit `Device::stop` to
send byebye before closing it; its destructor does not access the transport.

Declare the larger `Device` and `Discovery` objects static in firmware, or use
an explicitly sized Grasp owner; do not put the discovery cache on a small
FreeRTOS task stack. `poll` never sleeps, resolves names or waits on a socket.
The example yields between polls. HTTP start/stop may block and must run outside
LVGL callbacks. `httpd_stop` joins the server task before releasing its context.
If it fails, `DescriptionServer` retains its handle so the caller can retry;
if the C++ owner is nevertheless destroyed, the SDK retains valid independent
callback data, but the server may remain running. Treat shutdown errors as
service failures rather than destroying/restarting blindly.

The complete, buildable worker and teardown sequence is in
[the ESP-IDF example](../examples/esp_idf/main/main.cpp).

## Protocol behavior and bounds

| Item | Behavior |
| --- | --- |
| Multicast | `239.255.255.250:1900`; UDA1.0 TTL default 4, configurable in `UdpOptions` |
| Interface | Required explicit IPv4 for group membership and multicast transmission; wildcard bind only for multicast reception; unicast routing remains OS-owned |
| Identities | Root device, `uuid:<UUID>`, `urn:schemas-upnp-org:device:Basic:1` |
| UUID | Canonical 36 hexadecimal/hyphen characters, without `uuid:` in configuration; persist and make unique per device |
| Announcements | Two alive sets 100 ms apart; refresh at half max-age; two best-effort byebye sets on explicit stop |
| Max-age | Device 1800–86400 seconds, default 1800; discovered leases capped at 86400 |
| Searches | `ssdp:all`, root, exact UUID, Basic:1; other well-formed targets receive no reply |
| MX | 1–5 seconds; pending response delay randomized within its window; late replies discarded |
| Response limits | 8 pending peer slots; 12 initial response tokens, replenish one per second; duplicate pending peers suppressed |
| Poll budget | Up to 8 receives and 8 sends per Device poll; up to 8 receives per Discovery poll |
| Datagram | At most 1536 bytes; up to 24 headers, 512 bytes per header; truncated UDP datagrams discarded |
| Cache | 16 full-USN records; one root may occupy three identities; full cache drops new entries |
| Strings | LOCATION 255 bytes, target 127, USN 191; copied discovery strings remain valid until the next update/stop |
| XML | At most 4096 bytes; UTF-8 validated, XML metacharacters escaped, bounded metadata fields |

`parse` returns borrowed `MessageView` strings, valid only while the input packet
is unchanged. Output views are cleared on failure. Header names are case
insensitive; values follow the protocol's case-sensitive rules. Folded or duplicate
headers, control characters, bodies, malformed lengths, invalid UUID/USN pairs,
unsupported notification subtypes and non-HTTP LOCATION values are rejected.
Well-formed extension headers are ignored. Discovery reports Added, Updated,
Removed and Expired callbacks, and does not evict an unrelated live entry.
Byebye removal also requires the cached source IPv4 address to match.

`DeviceConfig::date` is optional and copied on start. Leave it empty when wall
time is unknown; if supplied, use a current 29-byte RFC1123 UTC string. This
profile does not invent a date or require SNTP to start. Monotonic `nowMs` must
not move backwards. `WouldBlock` is a normal transient UDP condition, not a fatal
network error. Device statistics expose send/receive, malformed, dropped and
transport-error counts; inspect them to diagnose budget or network problems.

SSDP is unauthenticated and UDP is lossy. Discovery is metadata, never proof of
identity or authorization. The library never fetches peer-supplied LOCATION
URLs. The descriptor HTTP endpoint is plaintext on the selected interface;
keep sensitive metadata out of it. Do not expose these services to untrusted
networks. No router ports are opened by this component.

Multicast membership and outgoing multicast use the selected IPv4 interface,
but the multicast listener binds `INADDR_ANY` to receive group traffic. This
also admits unicast SSDP sent to another local interface; this portable adapter
does not implement an ingress-interface filter. Use the network/firewall
boundary to isolate interfaces on multi-network devices. The HTTP description
server is separately bound to its configured interface name.

## Validation

From the repository root with a C++20 compiler:

```sh
cmake -S ESPOS/tests/upnp -B build/upnp-native -DCMAKE_BUILD_TYPE=Release
cmake --build build/upnp-native --config Release
ctest --test-dir build/upnp-native -C Release --output-on-failure
```

Five groups cover strict wire parsing/encoding, all device identities and
random scheduling, rate/backpressure/expiry budgets, cache updates/byebye/expiry,
actual loopback UDP request/reply and truncation, plus the real HTTP adapter
compiled against an SDK-contract fixture to inject start/register/stop failures
and prove callback lifetime after owner destruction. Tests also run 10,000
deterministic arbitrary-byte parser inputs and malformed UTF-8/XML cases.
Native tests send no LAN multicast traffic. The ESP-IDF example compiles against
the real SDK; live interoperability requires a suitable LAN/control point.

## References

The implementation follows the discovery and description chapters of
[UPnP Device Architecture 1.0](https://upnp.org/specs/arch/UPnP-arch-DeviceArchitecture-v1.0.pdf).
Its HTTP adapter uses the
[ESP-IDF HTTP server](https://docs.espressif.com/projects/esp-idf/en/v6.1.1/esp32s3/api-reference/protocols/esp_http_server.html),
and selected-interface multicast setup follows Espressif's
[UDP multicast example](https://github.com/espressif/esp-idf/blob/v6.1.1/examples/protocols/sockets/udp_multicast/main/udp_multicast_example_main.c).
