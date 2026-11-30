# UPnP examples

These examples use the ESP-OS UPnP **local discovery/Basic:1 device** profile.
They perform no router port mapping, SOAP actions or event subscriptions.
See [the API guide](../docs/upnp.md) for protocol limits and lifetimes.

## ESP-IDF 6.1.1

Activate your ESP-IDF environment and run:

```sh
cd ESPOS/examples/upnp/esp_idf
idf.py set-target esp32s3
idf.py menuconfig
idf.py build
idf.py -p YOUR_PORT flash monitor
```

Configure Wi-Fi/Ethernet under **Example Connection Configuration**. Under
**UPnP example**, set a unique persistent UUID for each device, its description
HTTP port and run duration. The example waits for an IP, binds the HTTP server
and multicast membership to that selected interface, starts announcements and
an independent active-discovery socket, and yields between nonblocking polls.
It ends after 60 seconds by default, sends byebye, and stops both services.
IP/link changes trigger teardown; a persistent application should restart after
the next GOT_IP event. `UPNP_READY` prints the selected interface's descriptor
URL, which can be opened from another host on the LAN.

The sample UUID is a placeholder. Never ship the same UUID on multiple devices.
Static protocol objects keep the bounded packet/cache arrays off the task
stack. Each protocol owns a separate receive socket. The SDK's connection
helper and HTTP worker own their own tasks; the library adds no background task.

## Native Windows/Linux discovery

```sh
cmake -S ESPOS/examples/upnp/native -B build/upnp-example -DCMAKE_BUILD_TYPE=Release
cmake --build build/upnp-example --config Release
```

Supply your **local interface's IPv4 address**, not the remote device address:

```sh
upnp_example 192.168.1.20
# Also receive NOTIFY alive/byebye on port 1900:
upnp_example 192.168.1.20 passive
```

Visual Studio multi-configuration builds place the executable under `Release/`.
The program sends one root-device search, polls for ten seconds and prints cache
events/descriptor URLs. It does not fetch those URLs. Passive mode may require
a firewall rule allowing UDP 1900. The portable HTTP adapter is intentionally
unsupported; use the ESP-IDF example to advertise and serve a complete device.
