// In-field update for Python and C++ (InFieldUpdate): the board's installer
// reads the update package on its standard input and reports on its standard
// output, one JSON object per line. The installer is part of the firmware,
// so every app, whatever its library version, installs packages the same
// way. The .NET library has its own C# code doing the same.

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include <nlohmann/json.hpp>

#include "CApi.h"
#include "Gpio.h"

using namespace GHIElectronics::Endpoint::Internal;

extern char** environ;

namespace {

constexpr const char* kInstaller = "/usr/sbin/endpoint-update";

void CopyText(const std::string& text, char* buffer, int size)
{
    if (buffer && size > 0) {
        snprintf(buffer, size, "%s", text.c_str());
    }
}

// Runs the installer with input on a socket (so a write after it stopped
// reading fails with EPIPE instead of killing the app with SIGPIPE) and its
// output on a pipe
pid_t Spawn(const std::vector<std::string>& args, int* input, int* output)
{
    int in[2] = {-1, -1};
    int out[2] = {-1, -1};
    if (input && socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, in) != 0) {
        throw EndpointError(ErrorKind::IO, std::string("cannot start the update: ") + strerror(errno));
    }
    if (pipe2(out, O_CLOEXEC) != 0) {
        if (input) {
            close(in[0]);
            close(in[1]);
        }
        throw EndpointError(ErrorKind::IO, std::string("cannot start the update: ") + strerror(errno));
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (input) {
        posix_spawn_file_actions_adddup2(&actions, in[1], 0);
    }
    posix_spawn_file_actions_adddup2(&actions, out[1], 1);

    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(kInstaller));
    for (const auto& arg : args) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    pid_t pid = -1;
    int error = posix_spawn(&pid, kInstaller, &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(out[1]);
    if (input) {
        close(in[1]);
    }
    if (error != 0) {
        close(out[0]);
        if (input) {
            close(in[0]);
        }
        throw EndpointError(ErrorKind::IO, std::string("cannot start the update: ") + strerror(error));
    }
    if (input) {
        *input = in[0];
    }
    *output = out[0];
    return pid;
}

// The update's indicator LED (InFieldUpdate.IndicatorPin), so a person can
// see a board update without a screen: it blinks while the installer reports
// progress, goes on when the update fails or makes no progress for 10 s
// (stuck), and is off otherwise. Opened when Load starts, released when the
// load succeeds; after a failure it stays on until the next Load or Dispose.
class Indicator {
public:
    Indicator(int pin, int onValue) : pin_(pin), on_(onValue ? 1 : 0)
    {
        gpio_.OpenPin(pin_, PinMode::Output, 1 - on_);  // throws when the pin is in use
    }

    ~Indicator() { Stop(); }

    void Start()
    {
        Stop();
        running_ = true;
        thread_ = std::thread([this] { Run(); });
    }

    // Called for every progress report of the installer
    void Activity() { ++activity_; }

    void Stop()
    {
        {
            std::lock_guard<std::mutex> guard(mutex_);
            running_ = false;
        }
        wake_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    void Set(bool lit) { gpio_.Write(pin_, lit ? on_ : 1 - on_); }

private:
    // Toggles at most every 100 ms, and only when there was progress: a
    // stuck update stops blinking, and after 10 s the LED goes on
    void Run()
    {
        using Clock = std::chrono::steady_clock;
        int64_t seen = activity_;
        auto changed = Clock::now();
        bool lit = false;
        std::unique_lock<std::mutex> lock(mutex_);
        while (running_) {
            wake_.wait_for(lock, std::chrono::milliseconds(100), [this] { return !running_; });
            if (!running_) {
                break;
            }
            int64_t now = activity_;
            if (now != seen) {
                seen = now;
                changed = Clock::now();
                lit = !lit;
                Set(lit);
            } else if (!lit && Clock::now() - changed > std::chrono::seconds(10)) {
                lit = true;
                Set(true);
            }
        }
    }

    GpioControllerImpl gpio_;
    int pin_;
    int on_;
    std::atomic<int64_t> activity_{0};
    std::mutex mutex_;
    std::condition_variable wake_;
    bool running_ = false;
    std::thread thread_;
};

class UpdateImpl {
public:
    ~UpdateImpl() { Finish(); }

    // pin -1: no indicator. onValue: the pin's value that lights the LED (1 high, 0 low)
    void SetIndicator(int pin, int onValue)
    {
        indicator_.reset();
        indicatorPin_ = pin;
        indicatorOn_ = onValue;
    }

    // The load ended: off and released when it succeeded, on when it failed
    void EndIndicator(bool ok)
    {
        if (!indicator_) {
            return;
        }
        indicator_->Stop();
        indicator_->Set(!ok);
        if (ok) {
            indicator_.reset();
        }
    }

    // FlashAndReset failed: the LED goes on (and stays on until Dispose)
    void ShowFailure()
    {
        if (indicatorPin_ < 0) {
            return;
        }
        if (!indicator_) {
            indicator_ = std::make_unique<Indicator>(indicatorPin_, indicatorOn_);
        }
        indicator_->Set(true);
    }

    void Begin(bool allowOlder)
    {
        Finish();
        result_ = nlohmann::json();
        done_ = 0;
        total_ = 0;
        indicator_.reset();  // a previous failure's LED
        if (indicatorPin_ >= 0) {
            indicator_ = std::make_unique<Indicator>(indicatorPin_, indicatorOn_);
            indicator_->Start();
        }
        std::vector<std::string> args{"load"};
        if (allowOlder) {
            args.push_back("--allow-older");
        }
        pid_ = Spawn(args, &input_, &output_);
        reader_ = std::thread([this] { ReadOutput(); });
    }

    // False once the installer stopped reading (it refused the package)
    bool Write(const uint8_t* data, size_t size)
    {
        while (size > 0 && input_ >= 0) {
            ssize_t n = send(input_, data, size, MSG_NOSIGNAL);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                close(input_);
                input_ = -1;
                return false;
            }
            data += n;
            size -= n;
        }
        return input_ >= 0;
    }

    void Progress(int64_t* done, int64_t* total) const
    {
        *done = done_;
        *total = total_;
    }

    // Ends the input, waits for the installer, and returns its result line
    nlohmann::json Finish()
    {
        if (input_ >= 0) {
            close(input_);
            input_ = -1;
        }
        if (reader_.joinable()) {
            reader_.join();
        }
        if (pid_ > 0) {
            while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {
            }
            pid_ = -1;
        }
        std::lock_guard<std::mutex> guard(lock_);
        return result_;
    }

private:
    void ReadOutput()
    {
        std::string pending;
        char buffer[4096];
        ssize_t n;
        while ((n = read(output_, buffer, sizeof buffer)) != 0) {
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            pending.append(buffer, n);
            size_t newline;
            while ((newline = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, newline);
                pending.erase(0, newline + 1);
                auto message = nlohmann::json::parse(line, nullptr, false);
                if (!message.is_object()) {
                    continue;
                }
                if (message.contains("progress")) {
                    done_ = message.value("progress", int64_t(0));
                    total_ = message.value("total", int64_t(0));
                    if (indicator_) {
                        indicator_->Activity();
                    }
                } else if (message.contains("ok")) {
                    std::lock_guard<std::mutex> guard(lock_);
                    result_ = message;
                }
            }
        }
        close(output_);
        output_ = -1;
    }

    pid_t pid_ = -1;
    int input_ = -1;
    int output_ = -1;
    std::thread reader_;
    std::atomic<int64_t> done_{0};
    std::atomic<int64_t> total_{0};
    std::mutex lock_;
    nlohmann::json result_;
    int indicatorPin_ = -1;
    int indicatorOn_ = 1;
    std::unique_ptr<Indicator> indicator_;
};

UpdateImpl* Update(void* update)
{
    if (!update) {
        throw EndpointError(ErrorKind::ObjectDisposed, "InFieldUpdate has been disposed");
    }
    return static_cast<UpdateImpl*>(update);
}

std::string Text(const nlohmann::json& object, const char* key)
{
    auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

}  // namespace

ENDPOINT_API int endpoint_update_create(void** update)
{
    return Call([&] {
        if (access(kInstaller, X_OK) != 0) {
            throw EndpointError(ErrorKind::NotImplemented, "In-field update is not implemented on this board.");
        }
        *update = new UpdateImpl();
    });
}

ENDPOINT_API int endpoint_update_dispose(void* update)
{
    return Call([&] { delete static_cast<UpdateImpl*>(update); });
}

ENDPOINT_API int endpoint_update_begin(void* update, int allowOlder)
{
    return Call([&] { Update(update)->Begin(allowOlder != 0); });
}

// accepted: 1, or 0 once the board stopped reading (the result says why)
ENDPOINT_API int endpoint_update_write(void* update, const void* data, int length, int* accepted)
{
    return Call([&] {
        *accepted = Update(update)->Write(static_cast<const uint8_t*>(data), static_cast<size_t>(length)) ? 1 : 0;
    });
}

ENDPOINT_API int endpoint_update_progress(void* update, int64_t* done, int64_t* total)
{
    return Call([&] { Update(update)->Progress(done, total); });
}

// ok: 1 when the package was loaded; else reason and message say why
ENDPOINT_API int endpoint_update_finish(void* update, int* ok, char* reason, int reasonSize, char* message,
                                        int messageSize, char* firmware, int firmwareSize, char* application,
                                        int applicationSize)
{
    return Call([&] {
        auto* impl = Update(update);
        auto result = impl->Finish();
        *ok = result.value("ok", false) ? 1 : 0;
        impl->EndIndicator(*ok != 0);
        if (result.is_null()) {
            CopyText("internal", reason, reasonSize);
            CopyText("The update ended without a result.", message, messageSize);
        } else {
            CopyText(Text(result, "error"), reason, reasonSize);
            CopyText(Text(result, "message"), message, messageSize);
        }
        CopyText(Text(result, "firmware"), firmware, firmwareSize);
        auto app = result.find("application");
        CopyText(app != result.end() && app->is_object() ? Text(*app, "version") : std::string(), application,
                 applicationSize);
    });
}

// After an update: the application says the new version works, so the board
// keeps it now instead of after its 30-second check. *waiting is 0 when no
// update waits to be confirmed (or the board has no in-field update).
ENDPOINT_API int endpoint_update_confirm(int* waiting)
{
    return Call([&] {
        *waiting = 0;
        if (access(kInstaller, X_OK) != 0) {
            return;
        }
        int output = -1;
        pid_t pid = Spawn({"confirm"}, nullptr, &output);
        std::string text;
        char buffer[256];
        ssize_t n;
        while ((n = read(output, buffer, sizeof buffer)) != 0) {
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n < 0) {
                break;
            }
            text.append(buffer, n);
        }
        close(output);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
        }
        auto result = nlohmann::json::parse(text, nullptr, false);
        if (result.is_object() && result.value("waiting", false)) {
            *waiting = 1;
        }
    });
}

// pin -1: no indicator LED; onValue: 1 when a high pin lights it, 0 when a low one does
ENDPOINT_API int endpoint_update_set_indicator(void* update, int pin, int onValue)
{
    return Call([&] { Update(update)->SetIndicator(pin, onValue); });
}

// FlashAndReset failed: the indicator LED goes on
ENDPOINT_API int endpoint_update_show_failure(void* update)
{
    return Call([&] { Update(update)->ShowFailure(); });
}

// Switches to what was loaded and restarts the board: on success this does
// not return. On failure reason and message say why.
ENDPOINT_API int endpoint_update_apply(char* reason, int reasonSize, char* message, int messageSize)
{
    return Call([&] {
        int output = -1;
        pid_t pid = Spawn({"apply"}, nullptr, &output);
        std::string text;
        char buffer[1024];
        ssize_t n;
        while ((n = read(output, buffer, sizeof buffer)) != 0) {
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n < 0) {
                break;
            }
            text.append(buffer, n);
        }
        close(output);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
        }
        auto result = nlohmann::json::parse(text, nullptr, false);
        if (result.is_object() && !result.value("ok", true)) {
            CopyText(Text(result, "error"), reason, reasonSize);
            CopyText(Text(result, "message"), message, messageSize);
            return;
        }
        // The board is restarting, and this program is stopped with it
        while (true) {
            pause();
        }
    });
}
