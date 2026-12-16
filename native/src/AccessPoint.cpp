#include "AccessPoint.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <signal.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cctype>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>

#include "Errors.h"

namespace GHIElectronics::Endpoint::Internal::Network::AccessPoint {

namespace {

using Clock = std::chrono::steady_clock;

// How long a device that connected may take to get an address before it is
// reported without one
constexpr auto AddressWait = std::chrono::seconds(10);

// A connection to wpa_supplicant's control socket for one interface. A
// request gets its own reply; an attached connection also receives events
// ("<3>AP-STA-CONNECTED ...").
class Control {
public:
    explicit Control(const std::string& iface) {
        fd_ = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        if (fd_ < 0) {
            return;
        }
        static std::atomic<int> counter{0};
        local_ = "/tmp/endpoint-wpa-" + std::to_string(getpid()) + "-" + std::to_string(counter++);
        sockaddr_un self{};
        self.sun_family = AF_UNIX;
        std::snprintf(self.sun_path, sizeof self.sun_path, "%s", local_.c_str());
        unlink(local_.c_str());
        sockaddr_un server{};
        server.sun_family = AF_UNIX;
        std::snprintf(server.sun_path, sizeof server.sun_path, "/var/run/wpa_supplicant/%s", iface.c_str());
        if (bind(fd_, reinterpret_cast<sockaddr*>(&self), sizeof self) != 0 ||
            connect(fd_, reinterpret_cast<sockaddr*>(&server), sizeof server) != 0) {
            Close();
        }
    }
    ~Control() { Close(); }
    Control(const Control&) = delete;
    Control& operator=(const Control&) = delete;

    bool Ok() const { return fd_ >= 0; }
    int Fd() const { return fd_; }

    // The reply to a command, or empty when wpa_supplicant does not answer.
    // Events that arrive meanwhile are skipped: requests go on a connection
    // that is not attached.
    std::string Request(const std::string& command, int timeoutMs = 2000) {
        if (fd_ < 0 || send(fd_, command.data(), command.size(), 0) < 0) {
            return "";
        }
        auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;) {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (left <= 0) {
                return "";
            }
            std::string message = Receive(static_cast<int>(left));
            if (message.empty()) {
                return "";
            }
            if (message[0] != '<') {
                return message;
            }
        }
    }

    // One message, or empty on timeout or when the connection broke (then
    // Broken() is true)
    std::string Receive(int timeoutMs) {
        pollfd p{fd_, POLLIN, 0};
        int ready = poll(&p, 1, timeoutMs);
        if (ready < 0 && errno != EINTR) {
            broken_ = true;
            return "";
        }
        if (ready <= 0) {
            return "";
        }
        if (p.revents & (POLLERR | POLLHUP)) {
            broken_ = true;
            return "";
        }
        char buffer[8192];
        ssize_t n = recv(fd_, buffer, sizeof buffer, 0);
        if (n <= 0) {
            broken_ = true;
            return "";
        }
        return std::string(buffer, static_cast<size_t>(n));
    }

    bool Broken() const { return broken_; }

private:
    void Close() {
        if (fd_ >= 0) {
            close(fd_);
            fd_ = -1;
        }
        if (!local_.empty()) {
            unlink(local_.c_str());
        }
    }

    int fd_ = -1;
    bool broken_ = false;
    std::string local_;
};

std::string Lower(std::string text) {
    for (auto& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

// "9e:6d:ac:bc:19:ba": six pairs of hex digits
bool IsMacAddress(const std::string& text) {
    if (text.size() != 17) {
        return false;
    }
    for (size_t i = 0; i < text.size(); i++) {
        if (i % 3 == 2 ? text[i] != ':' : !std::isxdigit(static_cast<unsigned char>(text[i]))) {
            return false;
        }
    }
    return true;
}

struct Lease {
    std::string address;
    std::string hostName;
};

// The DHCP server's leases, by MAC address. busybox udhcpd's file: the time
// it was written (8 bytes), then 36-byte entries: expires (4), address (4,
// network order), MAC (6), host name (20), padding (2).
std::map<std::string, Lease> Leases(const std::string& iface) {
    std::map<std::string, Lease> leases;
    std::ifstream file("/run/udhcpd." + iface + ".leases", std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    constexpr size_t Header = 8, Entry = 36;
    for (size_t at = Header; at + Entry <= data.size(); at += Entry) {
        const auto* entry = reinterpret_cast<const unsigned char*>(data.data() + at);
        in_addr address{};
        std::memcpy(&address.s_addr, entry + 4, 4);
        char text[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &address, text, sizeof text);
        char mac[18];
        std::snprintf(mac, sizeof mac, "%02x:%02x:%02x:%02x:%02x:%02x", entry[8], entry[9], entry[10], entry[11],
                      entry[12], entry[13]);
        std::string name(reinterpret_cast<const char*>(entry + 14), strnlen(reinterpret_cast<const char*>(entry + 14), 20));
        leases[mac] = Lease{text, name};
    }
    return leases;
}

// Addresses the board has seen on the interface, by MAC address (/proc/net/arp)
std::map<std::string, std::string> Neighbours(const std::string& iface) {
    std::map<std::string, std::string> found;
    std::ifstream file("/proc/net/arp");
    std::string line;
    std::getline(file, line);  // the header
    while (std::getline(file, line)) {
        std::istringstream fields(line);
        std::string ip, type, flags, mac, mask, device;
        if (fields >> ip >> type >> flags >> mac >> mask >> device && device == iface && flags != "0x0") {
            found[Lower(mac)] = ip;
        }
    }
    return found;
}

// A device from wpa_supplicant's answer to STA-FIRST, STA-NEXT or STA: its MAC
// address on the first line, then key=value lines
Client Parse(const std::string& reply, const std::string& iface) {
    Client client;
    std::istringstream lines(reply);
    std::string line;
    if (!std::getline(lines, line) || !IsMacAddress(line)) {
        return client;
    }
    client.MacAddress = Lower(line);
    while (std::getline(lines, line)) {
        auto equals = line.find('=');
        if (equals == std::string::npos) {
            continue;
        }
        std::string key = line.substr(0, equals), value = line.substr(equals + 1);
        try {
            if (key == "signal") {
                client.SignalStrength = std::stoi(value);
            } else if (key == "connected_time") {
                client.ConnectedSeconds = std::stoi(value);
            }
        } catch (const std::exception&) {
        }
    }
    auto leases = Leases(iface);
    auto lease = leases.find(client.MacAddress);
    if (lease != leases.end()) {
        client.Address = lease->second.address;
        client.HostName = lease->second.hostName;
    }
    if (client.Address.empty()) {
        auto neighbours = Neighbours(iface);
        auto seen = neighbours.find(client.MacAddress);
        if (seen != neighbours.end()) {
            client.Address = seen->second;
        }
    }
    return client;
}

std::string WifiInterface() { return GetInterfaceName(Type::Wifi); }

std::string Capture(const std::string& command) {
    FILE* pipe = popen(command.c_str(), "r");
    if (pipe == nullptr) {
        return "";
    }
    std::string out;
    char buffer[512];
    while (std::fgets(buffer, sizeof buffer, pipe) != nullptr) {
        out += buffer;
    }
    pclose(pipe);
    return out;
}

}  // namespace

bool IsSupported() {
    std::string iface = WifiInterface();
    if (iface.empty()) {
        return false;
    }
    std::string phy;
    std::ifstream("/sys/class/net/" + iface + "/phy80211/name") >> phy;
    if (phy.empty() || phy.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789") != std::string::npos) {
        return false;
    }
    // The driver's "Supported interface modes:" list, one "* mode" per line
    std::istringstream lines(Capture("/usr/sbin/iw phy " + phy + " info"));
    std::string line;
    bool inModes = false;
    while (std::getline(lines, line)) {
        if (line.find("Supported interface modes:") != std::string::npos) {
            inModes = true;
            continue;
        }
        if (inModes) {
            auto star = line.find("* ");
            if (star == std::string::npos) {
                break;
            }
            std::string mode = line.substr(star + 2);
            while (!mode.empty() && std::isspace(static_cast<unsigned char>(mode.back()))) {
                mode.pop_back();
            }
            if (mode == "AP") {
                return true;
            }
        }
    }
    return false;
}

std::vector<Client> Clients() {
    std::vector<Client> clients;
    std::string iface = WifiInterface();
    if (iface.empty()) {
        return clients;
    }
    Control control(iface);
    if (!control.Ok()) {
        return clients;
    }
    std::string reply = control.Request("STA-FIRST");
    while (clients.size() < 256) {
        Client client = Parse(reply, iface);
        if (client.MacAddress.empty()) {
            break;
        }
        clients.push_back(client);
        reply = control.Request("STA-NEXT " + client.MacAddress);
    }
    return clients;
}

void Disconnect(const std::string& macAddress) {
    std::string mac = Lower(macAddress);
    if (!IsMacAddress(mac)) {
        throw EndpointError(ErrorKind::Argument, "\"" + macAddress + "\" is not a MAC address (aa:bb:cc:dd:ee:ff)");
    }
    std::string iface = WifiInterface();
    Control control(iface);
    if (iface.empty() || !control.Ok()) {
        throw EndpointError(ErrorKind::InvalidOperation, "The WiFi access point is not running");
    }
    if (control.Request("DEAUTHENTICATE " + mac).rfind("OK", 0) != 0) {
        throw EndpointError(ErrorKind::InvalidOperation, "No device " + mac + " is connected to the access point");
    }
}

void StopDhcpServer(const std::string& confPath) {
    std::vector<pid_t> stopped;
    if (DIR* proc = opendir("/proc")) {
        while (dirent* entry = readdir(proc)) {
            pid_t pid = static_cast<pid_t>(std::atoi(entry->d_name));
            if (pid <= 0) {
                continue;
            }
            // argv, NUL separated: "udhcpd" [-f] <conf>
            std::ifstream file("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
            std::string cmdline((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            std::string program = cmdline.substr(0, cmdline.find('\0'));
            program = program.substr(program.rfind('/') + 1);
            if (program == "udhcpd" && cmdline.find(std::string("\0") + confPath) != std::string::npos) {
                kill(pid, SIGTERM);
                stopped.push_back(pid);
            }
        }
        closedir(proc);
    }
    // Gone before a new one takes the DHCP port
    for (int i = 0; i < 40 && !stopped.empty(); i++) {
        std::vector<pid_t> alive;
        for (pid_t pid : stopped) {
            if (kill(pid, 0) == 0) {
                alive.push_back(pid);
            }
        }
        stopped.swap(alive);
        if (!stopped.empty()) {
            usleep(50 * 1000);
        }
    }
}

void StartDhcpServer(const std::string& confPath, const std::string& pidFile) {
    StopDhcpServer(confPath);
    // Twice forked, so the server is nobody's child; the middle process
    // writes its id (busybox udhcpd writes no pid file itself)
    pid_t middle = fork();
    if (middle == 0) {
        setsid();
        pid_t server = fork();
        if (server == 0) {
            int null = open("/dev/null", O_RDWR);
            if (null >= 0) {
                dup2(null, 0);
                dup2(null, 1);
                dup2(null, 2);
            }
            execl("/usr/sbin/udhcpd", "udhcpd", "-f", confPath.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        if (server > 0) {
            char text[16];
            int length = std::snprintf(text, sizeof text, "%d\n", static_cast<int>(server));
            int fd = open(pidFile.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (fd >= 0) {
                ssize_t written = write(fd, text, static_cast<size_t>(length));
                (void)written;
                close(fd);
            }
        }
        _exit(0);
    }
    if (middle > 0) {
        while (waitpid(middle, nullptr, 0) < 0 && errno == EINTR) {
        }
    }
}

Watcher::Watcher(Callback callback) : callback_(std::move(callback)), thread_([this] { Run(); }) {}

Watcher::~Watcher() {
    running_ = false;
    if (thread_.joinable()) {
        thread_.join();
    }
}

void Watcher::Run() {
    std::map<std::string, Clock::time_point> waiting;  // connected, not yet reported
    std::map<std::string, Client> reported;
    auto report = [this](bool connected, const Client& client) {
        try {
            callback_(connected, client);
        } catch (...) {
        }
    };
    while (running_) {
        std::string iface = WifiInterface();
        std::unique_ptr<Control> events, requests;
        if (!iface.empty()) {
            events = std::make_unique<Control>(iface);
            requests = std::make_unique<Control>(iface);
            if (!events->Ok() || !requests->Ok() || events->Request("ATTACH").rfind("OK", 0) != 0) {
                events.reset();
            }
        }
        if (!events) {
            // No access point now: try again in a second
            for (int i = 0; i < 10 && running_; i++) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }
        auto lastPing = Clock::now();
        while (running_) {
            std::string message = events->Receive(250);
            if (events->Broken()) {
                break;
            }
            // "<3>AP-STA-CONNECTED 9e:6d:ac:bc:19:ba ..."
            auto take = [&](const char* name) -> std::string {
                auto at = message.find(name);
                if (at == std::string::npos) {
                    return "";
                }
                std::string mac = Lower(message.substr(at + std::strlen(name), 17));
                return IsMacAddress(mac) ? mac : "";
            };
            std::string joined = take("AP-STA-CONNECTED ");
            std::string left = take("AP-STA-DISCONNECTED ");
            if (!joined.empty() && !reported.count(joined)) {
                waiting[joined] = Clock::now() + AddressWait;
            }
            if (!left.empty()) {
                waiting.erase(left);
                auto known = reported.find(left);
                if (known != reported.end()) {
                    Client client = known->second;
                    reported.erase(known);
                    report(false, client);
                }
            }
            // Report a device once it has an address, or after AddressWait
            for (auto it = waiting.begin(); it != waiting.end();) {
                Client client = Parse(requests->Request("STA " + it->first), iface);
                bool timedOut = Clock::now() >= it->second;
                if (!client.Address.empty() || timedOut) {
                    if (client.MacAddress.empty()) {
                        client.MacAddress = it->first;
                    }
                    reported[client.MacAddress] = client;
                    it = waiting.erase(it);
                    report(true, client);
                } else {
                    ++it;
                }
            }
            // wpa_supplicant stopped or restarted: listen again
            if (Clock::now() - lastPing > std::chrono::seconds(2)) {
                lastPing = Clock::now();
                if (requests->Request("PING").rfind("PONG", 0) != 0) {
                    break;
                }
            }
        }
        // The access point stopped: its devices are gone (not when only this
        // watcher stops)
        waiting.clear();
        if (running_) {
            for (const auto& [mac, client] : reported) {
                report(false, client);
            }
        }
        reported.clear();
    }
}

}  // namespace GHIElectronics::Endpoint::Internal::Network::AccessPoint
