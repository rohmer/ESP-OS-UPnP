# UPnP

Optional ESP-IDF C++20 IPv4 SSDP discovery/announcements and Basic:1 XML device
description server. See [the API guide](docs/upnp.md),
[examples](../../examples/upnp) and [native tests](../../tests/upnp).

The protocol uses fixed-capacity storage. The HTTP adapter uses a bounded
Grasp-owned descriptor context transferred to the SDK for callback lifetime
safety. This profile does not implement router port mapping, SOAP or GENA.
