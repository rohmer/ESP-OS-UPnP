# UPnP native tests

Configure this directory with CMake and a C++20 compiler, build, then run CTest.
Use Release on MSVC if the local debug PDB service is unavailable.

`codec`, `device` and `discovery` test the production codec/scheduler/cache with
deterministic transports and time. `socket` uses real nonblocking loopback UDP
and captures multicast output without sending it onto a LAN. `http_lifetime`
compiles the actual ESP-IDF adapter against a narrow HTTP API-contract fixture
and real Grasp to inject SDK failure paths; it is not an HTTP implementation or
a substitute for the separate real ESP-IDF build/link check.

The tests include packet truncation/duplicate/header/body validation, every
device identity, delayed/expired/flooded searches, retry on backpressure, cache
lease/update/removal/capacity, UTF-8/XML escaping, and 10,000 deterministic
arbitrary-byte parser inputs. The HTTP fixture checks owned callback/ifreq data,
registration rollback, failed shutdown retry and valid callbacks after a failed
shutdown during C++ owner destruction.
