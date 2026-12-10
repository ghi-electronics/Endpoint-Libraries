#pragma once

#include <condition_variable>
#include <deque>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace GHIElectronics::Endpoint::Internal::Coprocessor {

// What the coprocessor firmware reports when the library says HELLO
struct HelloInfo {
    int chip = 0;  // copro_chip
    int versionMajor = 0;
    int versionMinor = 0;
    int versionPatch = 0;
    int protocolMin = 0;
    int protocolMax = 0;
    uint32_t coreClockHz = 0;
    uint32_t timerClockHz = 0;
    uint32_t maxMessage = 0;
    uint32_t bufferBytes = 0;
    uint32_t uptimeMs = 0;
    std::string build;

    std::string Version() const;
};

// The version of the coprocessor firmware this library carries ("0.1.0").
// Read from the embedded file: the coprocessor is not started.
std::string FirmwareVersion();

// The answer to one request
struct Response {
    int status = 0;  // copro_status
    std::vector<uint8_t> payload;
};

// An event the coprocessor sent on its own (a signal finished...)
using EventHandler = std::function<void(uint8_t command, const uint8_t* payload, std::size_t length)>;

// This process's line to the coprocessor. The first use starts the
// coprocessor with the firmware this library carries (unless the same
// firmware already runs), opens a channel for this process and says HELLO.
// A thread of the library reads what the coprocessor sends: answers go to
// the waiting Request, events (in order) to the handler of their service and
// channel, on a second thread.
class Channel {
public:
    static Channel& Open();

    const HelloInfo& Info() const { return hello_; }

    // Sends one request and waits for its response
    Response Request(uint8_t service, uint8_t command, uint8_t channel, const void* payload, std::size_t length,
                     int timeoutMs = 1000);

    // Events for (service, channel) go to handler, on the library's thread.
    // An empty handler stops them.
    void Subscribe(uint8_t service, uint8_t channel, EventHandler handler);

    // True if no running process of this library has the channel with this
    // address (its process ended without closing what it held)
    static bool IsAddressGone(uint32_t address);

    // Tells the coprocessor to stop and free what that address held
    void Forget(uint32_t address);

    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;
    ~Channel();

private:
    Channel() = default;
    void Connect();
    void ReadLoop();
    void DispatchLoop();
    HelloInfo SayHello();

    int fd_ = -1;
    std::vector<uint32_t> endedProcesses_;  // their channels' addresses, told to the coprocessor after HELLO

    std::mutex sendGate_;  // one request at a time
    std::mutex gate_;      // what follows
    std::condition_variable answered_;
    uint32_t nextRequestId_ = 1;
    uint32_t waitingFor_ = 0;
    bool haveAnswer_ = false;
    Response answer_;
    std::map<uint16_t, EventHandler> handlers_;  // key: service << 8 | channel

    struct Event {
        EventHandler handler;
        uint8_t command;
        std::vector<uint8_t> payload;
    };
    std::deque<Event> events_;
    std::condition_variable eventsWaiting_;

    std::thread reader_;
    std::thread dispatcher_;
    volatile bool stopping_ = false;

    HelloInfo hello_;
};

}  // namespace GHIElectronics::Endpoint::Internal::Coprocessor
