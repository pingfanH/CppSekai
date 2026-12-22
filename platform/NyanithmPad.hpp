// CppSekai - nyanithm / chuniio-compatible serial input.
//
// This is the serial protocol used by chu2board's `serial` input source. It is
// deliberately independent of the chuniio DLL ABI, so the game's x64 build can
// talk to the controller directly.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform
{

class NyanithmPad
{
  public:
    enum class State { Stopped, Connecting, Connected, Retrying };
    struct Status {
        State state = State::Stopped;
        std::string port;
    };

    NyanithmPad() = default;
    NyanithmPad(const NyanithmPad&) = delete;
    NyanithmPad& operator=(const NyanithmPad&) = delete;
    ~NyanithmPad();

    // Lists serial ports without opening them. On Linux, prefer persistent USB names.
    static std::vector<std::string> availablePorts();

    // Starts a background reader. An empty port enables automatic serial-port
    // discovery. Input frames are posted as SDL user events of eventType.
    bool start(const std::string& port, std::uint32_t eventType, std::string& outError);
    void stop();
    bool running() const { return running_.load(); }
    Status status() const;

  private:
    void run();
    void setStatus(State state, const std::string& port = {});
    void waitToRetry(std::chrono::milliseconds delay);

    std::atomic<bool> running_{false};
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    Status status_;
    std::uint32_t eventType_ = 0;
    std::string requestedPort_;
    std::thread thread_;
};

} // namespace platform
