#pragma once

// The board's WiFi access point: the devices connected to it, pushing one off,
// and events when one connects or leaves. Works on any board with a WiFi
// adapter whose driver supports access point mode; nothing here names a chip.
//
// The access point is run by wpa_supplicant (started by Network::Enable or by
// the agent at boot); this module talks to it through its control socket
// (/var/run/wpa_supplicant/<interface>). Addresses and device names come from
// the board's DHCP server (udhcpd) lease file, or the ARP table.

#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "Network.h"

namespace GHIElectronics::Endpoint::Internal::Network::AccessPoint {

struct Client {
    std::string MacAddress;   // "9e:6d:ac:bc:19:ba"
    std::string Address;      // "192.168.4.100", empty until the device has one
    std::string HostName;     // the name the device gave when it asked for an address, or empty
    int SignalStrength = 0;   // dBm, for example -40
    int ConnectedSeconds = 0;
};

// Whether the WiFi adapter can run an access point (its driver lists the mode).
// False when no WiFi adapter is plugged in.
bool IsSupported();

// The devices connected to the access point now. Empty when the access point
// is not running.
std::vector<Client> Clients();

// Pushes the device off the access point (it may connect again).
void Disconnect(const std::string& macAddress);

// Starts the DHCP server that hands out addresses on the access point, with
// its configuration file; writes its process id to pidFile so it can be
// stopped. Shared with Network::Enable.
void StartDhcpServer(const std::string& confPath, const std::string& pidFile);

// Stops every DHCP server started with this configuration file, also ones
// with no pid file (started by an older library or firmware)
void StopDhcpServer(const std::string& confPath);

// Reports devices connecting (once they have an address, or after 10 s
// without one) and leaving, on its own thread, until destroyed. Keeps
// listening across access point restarts.
class Watcher {
public:
    using Callback = std::function<void(bool connected, const Client& client)>;

    explicit Watcher(Callback callback);
    ~Watcher();
    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;

private:
    void Run();

    Callback callback_;
    std::atomic<bool> running_{true};
    std::thread thread_;
};

}  // namespace GHIElectronics::Endpoint::Internal::Network::AccessPoint
