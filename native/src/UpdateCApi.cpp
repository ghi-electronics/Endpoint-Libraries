// In-field update for Python and C++ (InFieldUpdate): the board's installer
// reads the update package on its standard input and reports on its standard
// output, one JSON object per line. The installer is part of the firmware,
// so every app, whatever its library version, installs packages the same
// way. The .NET library has its own C# code doing the same.

#include <atomic>
#include <cerrno>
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

class UpdateImpl {
public:
    ~UpdateImpl() { Finish(); }

    void Begin(bool allowOlder)
    {
        Finish();
        result_ = nlohmann::json();
        done_ = 0;
        total_ = 0;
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
        auto result = Update(update)->Finish();
        *ok = result.value("ok", false) ? 1 : 0;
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
