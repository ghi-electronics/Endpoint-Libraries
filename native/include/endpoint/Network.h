// Network on Endpoint, by type (Ethernet, WiFi) instead of system
// identifiers (eth0, wlan0) that change with plug order.
//
// Settings live in the program: GetInterfaceSettings starts from the saved
// settings (/config/network.json), SetInterfaceSettings changes them for this
// program only, Enable applies them, and Save keeps them for the next start.
// Without Save, the board starts again with the saved settings. Status
// (addresses, link state, DNS, speed) is the standard C/C++ surface
// (getifaddrs, etc.).
//
//   using namespace GHIElectronics::Endpoint::Devices::Network;
//   auto eth = NetworkController::FromType(NetworkType::Ethernet);
//   auto s = eth->GetInterfaceSettings();
//   s->IsDhcpEnabled = false;
//   s->Address = "192.168.0.101";
//   s->SubnetMask = "255.255.255.0";
//   eth->SetInterfaceSettings(*s);
//   eth->Enable();      // this program uses 192.168.0.101
//   eth->Save();        // optional: the board starts with it too

#pragma once

#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "Core.h"
#include "detail/CApi.h"

namespace GHIElectronics::Endpoint::Devices::Network {

// What a network interface is, as the user sees it in network.json.
enum class NetworkType : int {
    Ethernet = 0,
    Wifi = 1,
};

// How a WiFi network authenticates clients.
enum class WiFiSecurityType : int {
    None = 0,
    Wpa = 1,
    Wpa2 = 2,
    Wpa3 = 3,
};

// Which Ethernet an Ethernet controller uses: the board's own port or a USB
// Ethernet adapter. Only one Ethernet works at a time.
enum class EthernetPort : int {
    OnBoard = 0,
    Usb = 1,
};

// Whether the WiFi joins a network (Client) or makes its own (AccessPoint).
enum class WiFiMode : int {
    Client = 0,
    AccessPoint = 1,
};

// Settings for a network interface (IP, routing, DNS, MAC pinning).
// Empty string means "not set"; empty DnsAddresses leaves the system
// default. Ethernet returns EthernetNetworkInterfaceSettings and WiFi
// returns WiFiNetworkInterfaceSettings.
struct NetworkInterfaceSettings {
    bool IsDhcpEnabled = true;
    std::string Address;
    std::string SubnetMask;
    std::string GatewayAddress;
    std::vector<std::string> DnsAddresses;
    std::string MacAddress;
    virtual ~NetworkInterfaceSettings() = default;
};

struct EthernetNetworkInterfaceSettings : NetworkInterfaceSettings {
    EthernetPort Port = EthernetPort::OnBoard;
};

// For an access point, Ssid, Password and Security are the board's own
// network, Address and SubnetMask its own address (192.168.4.1 and
// 255.255.255.0 when empty), and the devices that join get an address from
// the board. IsDhcpEnabled and GatewayAddress are not used.
struct WiFiNetworkInterfaceSettings : NetworkInterfaceSettings {
    std::string Ssid;
    std::string Password;
    WiFiSecurityType Security = WiFiSecurityType::Wpa2;
    WiFiMode Mode = WiFiMode::Client;
    int Channel = 6;          // access point only, 1 to 13
    int MaxClients = 8;       // access point only: the devices it accepts at once, 1 to 64
    bool IsSsidHidden = false; // access point only: the network name is not broadcast (devices type it)
};

// A device connected to the board's access point
struct WiFiClient {
    std::string MacAddress;          // "9e:6d:ac:bc:19:ba"
    std::string Address;             // "192.168.4.100", empty while the device has none
    std::string HostName;            // the name the device gave when it asked for an address, or empty
    int SignalStrength = 0;          // dBm, for example -40; 0 when the WiFi chip does not report it
    std::chrono::seconds ConnectedTime{0};
};

struct WiFiClientEventArgs {
    WiFiClient Client;
};

namespace detail {

// An event that tells its owner when its first handler is added and its
// last removed (the access point events listen only while someone listens)
template <typename... Args>
class WatchedEvent : public Core::Event<Args...> {
public:
    using Handler = typename Core::Event<Args...>::Handler;

    explicit WatchedEvent(std::function<void(bool)> changed) : changed_(std::move(changed)) {}

    int operator+=(Handler handler) {
        int id = Core::Event<Args...>::operator+=(std::move(handler));
        if (count_++ == 0) {
            changed_(true);
        }
        return id;
    }

    WatchedEvent& operator-=(int id) {
        Core::Event<Args...>::operator-=(id);
        if (count_ > 0 && --count_ == 0) {
            changed_(false);
        }
        return *this;
    }

private:
    std::function<void(bool)> changed_;
    int count_ = 0;
};

// One field of a flat JSON object from the library: a string (with \" \\
// and \u00XX undone), null (empty), or a number
inline std::string JsonField(const std::string& json, const std::string& key) {
    auto at = json.find("\"" + key + "\":");
    if (at == std::string::npos) {
        return "";
    }
    at += key.size() + 3;
    if (json.compare(at, 4, "null") == 0) {
        return "";
    }
    if (json[at] != '"') {
        auto end = json.find_first_of(",}", at);
        return json.substr(at, end - at);
    }
    std::string value;
    for (size_t i = at + 1; i < json.size() && json[i] != '"'; i++) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            char next = json[++i];
            if (next == 'u' && i + 4 < json.size()) {
                value += static_cast<char>(std::stoi(json.substr(i + 1, 4), nullptr, 16));
                i += 4;
            } else {
                value += next;
            }
        } else {
            value += json[i];
        }
    }
    return value;
}

inline WiFiClient ClientFromJson(const std::string& json) {
    WiFiClient client;
    client.MacAddress = JsonField(json, "macAddress");
    client.Address = JsonField(json, "address");
    client.HostName = JsonField(json, "hostName");
    auto signal = JsonField(json, "signalStrength");
    auto seconds = JsonField(json, "connectedSeconds");
    client.SignalStrength = signal.empty() ? 0 : std::stoi(signal);
    client.ConnectedTime = std::chrono::seconds(seconds.empty() ? 0 : std::stoi(seconds));
    return client;
}

}  // namespace detail

class NetworkController {
public:
    // The controller for the given type. Always returns a valid controller:
    // the controller represents the TYPE (Ethernet, WiFi), not a specific
    // interface. Hardware does not have to be present yet; call
    // SetInterfaceSettings then Enable, which loads any USB driver
    // needed and brings the matching interface up.
    static std::unique_ptr<NetworkController> FromType(NetworkType type);

    // The system identifier (eth0, wlan0, ...) for the first interface
    // of the given network type, or an empty string if none is currently present.
    static std::string GetName(NetworkType type) {
        char buf[32] = {};
        Core::detail::Check(endpoint_network_get_interface_name(static_cast<int>(type), buf, sizeof buf));
        return buf;
    }

    NetworkType Type() const { return this->type; }

    // System identifier (eth0, wlan0, ...), or empty string if no
    // interface of this type is currently present. Read again on every
    // call - reflects the state right now, not at FromType() time.
    std::string Name() const { return GetName(this->type); }

    // True if an interface of this type currently exists. WiFi stays
    // false until Enable() has been called at least once.
    bool IsPresent() const { return !Name().empty(); }

    bool IsEnabled() const {
        int result = 0;
        Core::detail::Check(endpoint_network_is_enabled(static_cast<int>(this->type), &result));
        return result != 0;
    }

    // Ready to use: the link is up (Ethernet: a cable is plugged in; WiFi:
    // joined to the network, or the access point is on) and the interface
    // has an IPv4 address. It does not tell whether the Internet can be reached.
    bool IsConnected() const {
        int result = 0;
        Core::detail::Check(endpoint_network_is_connected(static_cast<int>(this->type), &result));
        return result != 0;
    }

    // Applies this program's settings (see SetInterfaceSettings)
    // synchronously; throws on failure. Does not save them.
    void Enable() {
        Core::detail::Check(endpoint_network_enable_settings(static_cast<int>(this->type), &Current()));
    }

    // Stops DHCP and brings the interface down. Runtime only.
    void Disable() { Core::detail::Check(endpoint_network_disable(static_cast<int>(this->type))); }

    ~NetworkController() { Watch(false); }
    NetworkController(const NetworkController&) = delete;
    NetworkController& operator=(const NetworkController&) = delete;

    // ---- The board's access point (WiFi, Mode AccessPoint) ----

    // Whether the WiFi adapter can make an access point: not every USB WiFi
    // adapter can. False when none is plugged in.
    bool IsAccessPointSupported() const {
        RequireWifi();
        int supported = 0;
        Core::detail::Check(endpoint_network_ap_supported(&supported));
        return supported != 0;
    }

    // The devices connected to the access point now (none when it is not running)
    std::vector<WiFiClient> GetConnectedClients() const {
        RequireWifi();
        std::string text(4096, '\0');
        int needed = 0;
        Core::detail::Check(endpoint_network_ap_clients(text.data(), static_cast<int>(text.size()), &needed));
        if (needed > static_cast<int>(text.size())) {
            text.assign(static_cast<size_t>(needed), '\0');
            Core::detail::Check(endpoint_network_ap_clients(text.data(), needed, &needed));
        }
        text.resize(std::strlen(text.c_str()));
        std::vector<WiFiClient> clients;
        for (size_t at = text.find('{'); at != std::string::npos; at = text.find('{', at + 1)) {
            clients.push_back(detail::ClientFromJson(text.substr(at, text.find('}', at) - at + 1)));
        }
        return clients;
    }

    // Pushes a device off the access point; it may connect again
    void DisconnectClient(const std::string& macAddress) {
        RequireWifi();
        Core::detail::Check(endpoint_network_ap_disconnect_client(macAddress.c_str()));
    }

    // A device connected: raised once it has an address (or 10 s after it
    // connected without asking for one), on the library's thread
    detail::WatchedEvent<NetworkController&, const WiFiClientEventArgs&> ClientConnected{
        [this](bool on) { Count(on); }};

    // A device left the access point (or the access point stopped), on the library's thread
    detail::WatchedEvent<NetworkController&, const WiFiClientEventArgs&> ClientDisconnected{
        [this](bool on) { Count(on); }};

    // This program's settings for this type: the saved settings until
    // SetInterfaceSettings changes them. Ethernet returns an
    // EthernetNetworkInterfaceSettings and WiFi a
    // WiFiNetworkInterfaceSettings; dynamic_cast to reach their fields.
    std::unique_ptr<NetworkInterfaceSettings> GetInterfaceSettings() const {
        const endpoint_network_settings_t& raw = Current();

        std::unique_ptr<NetworkInterfaceSettings> s;
        if (this->type == NetworkType::Wifi) {
            auto w = std::make_unique<WiFiNetworkInterfaceSettings>();
            w->Ssid = raw.ssid;
            w->Password = raw.password;
            w->Security = static_cast<WiFiSecurityType>(raw.security);
            w->Mode = static_cast<WiFiMode>(raw.mode);
            w->Channel = raw.channel;
            w->MaxClients = raw.max_clients > 0 ? raw.max_clients : 8;
            w->IsSsidHidden = raw.ssid_hidden != 0;
            s = std::move(w);
        } else {
            auto e = std::make_unique<EthernetNetworkInterfaceSettings>();
            e->Port = static_cast<EthernetPort>(raw.port);
            s = std::move(e);
        }
        s->IsDhcpEnabled = raw.is_dhcp_enabled != 0;
        s->Address = raw.address;
        s->SubnetMask = raw.subnet_mask;
        s->GatewayAddress = raw.gateway;
        s->MacAddress = raw.mac;
        for (int i = 0; i < raw.dns_count; ++i) {
            s->DnsAddresses.emplace_back(raw.dns[i]);
        }
        return s;
    }

    // Changes this program's settings for this type. Nothing is applied
    // until Enable, and nothing is saved until Save. The type's own fields
    // (WiFi's Ssid, Password, ...; Ethernet's Port) change only when settings
    // is a WiFiNetworkInterfaceSettings or an EthernetNetworkInterfaceSettings:
    // a plain NetworkInterfaceSettings keeps them, as in .NET and Python.
    void SetInterfaceSettings(const NetworkInterfaceSettings& settings) {
        endpoint_network_settings_t raw = Current();
        raw.is_dhcp_enabled = settings.IsDhcpEnabled ? 1 : 0;
        std::snprintf(raw.address, sizeof raw.address, "%s", settings.Address.c_str());
        std::snprintf(raw.subnet_mask, sizeof raw.subnet_mask, "%s", settings.SubnetMask.c_str());
        std::snprintf(raw.gateway, sizeof raw.gateway, "%s", settings.GatewayAddress.c_str());
        std::snprintf(raw.mac, sizeof raw.mac, "%s", settings.MacAddress.c_str());
        int i = 0;
        for (const auto& dns : settings.DnsAddresses) {
            if (i >= ENDPOINT_NETWORK_MAX_DNS) break;
            std::snprintf(raw.dns[i], ENDPOINT_NETWORK_IP_SIZE, "%s", dns.c_str());
            ++i;
        }
        raw.dns_count = i;

        if (auto* w = dynamic_cast<const WiFiNetworkInterfaceSettings*>(&settings)) {
            std::snprintf(raw.ssid, sizeof raw.ssid, "%s", w->Ssid.c_str());
            std::snprintf(raw.password, sizeof raw.password, "%s", w->Password.c_str());
            raw.security = static_cast<int>(w->Security);
            raw.mode = static_cast<int>(w->Mode);
            raw.channel = w->Channel;
            raw.max_clients = w->MaxClients;
            raw.ssid_hidden = w->IsSsidHidden ? 1 : 0;
        }
        if (auto* e = dynamic_cast<const EthernetNetworkInterfaceSettings*>(&settings)) {
            raw.port = static_cast<int>(e->Port);
        }
        Current() = raw;
    }

    // Saves this program's settings for this type, so the board starts with
    // them (when the type is enabled at boot) and later programs read them.
    void Save() {
        Core::detail::Check(endpoint_network_set_interface_settings(static_cast<int>(this->type), &Current()));
    }

private:
    explicit NetworkController(NetworkType t) : type(t) {}

    // One set of settings per type for the whole program, read from the
    // saved settings the first time it is needed.
    endpoint_network_settings_t& Current() const {
        static endpoint_network_settings_t settings[2];
        static bool loaded[2] = {false, false};
        int index = static_cast<int>(this->type) == 1 ? 1 : 0;
        if (!loaded[index]) {
            Core::detail::Check(endpoint_network_get_interface_settings(static_cast<int>(this->type), &settings[index]));
            loaded[index] = true;
        }
        return settings[index];
    }

    NetworkType type;
    int listeners_ = 0;
    void* watcher_ = nullptr;

    void RequireWifi() const {
        if (this->type != NetworkType::Wifi) {
            throw Core::InvalidOperationException("Only the WiFi controller has an access point");
        }
    }

    // The library listens for devices while either event has a handler
    void Count(bool added) {
        listeners_ += added ? 1 : -1;
        Watch(listeners_ > 0);
    }

    void Watch(bool on) {
        if (on && watcher_ == nullptr) {
            RequireWifi();
            Core::detail::Check(endpoint_network_ap_watch(&Changed, this, &watcher_));
        } else if (!on && watcher_ != nullptr) {
            endpoint_network_ap_unwatch(watcher_);
            watcher_ = nullptr;
        }
    }

    static void Changed(void* context, int connected, const char* clientJson) {
        auto* self = static_cast<NetworkController*>(context);
        WiFiClientEventArgs e{detail::ClientFromJson(clientJson)};
        try {
            if (connected) {
                self->ClientConnected(*self, e);
            } else {
                self->ClientDisconnected(*self, e);
            }
        } catch (const std::exception& error) {
            std::fprintf(stderr, "Unhandled exception in a WiFi client event: %s\n", error.what());
        }
    }
};

inline std::unique_ptr<NetworkController> NetworkController::FromType(NetworkType type) {
    return std::unique_ptr<NetworkController>(new NetworkController(type));
}

}  // namespace GHIElectronics::Endpoint::Devices::Network
