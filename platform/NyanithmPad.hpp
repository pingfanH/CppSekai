// CppSekai - nyanithm / chuniio-compatible serial input.
//
// This is the serial protocol used by chu2board's `serial` input source. It is
// deliberately independent of the chuniio DLL ABI, so the game's x64 build can
// talk to the controller directly.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

namespace platform
{

class NyanithmPad
{
  public:
    NyanithmPad() = default;
    NyanithmPad(const NyanithmPad&) = delete;
    NyanithmPad& operator=(const NyanithmPad&) = delete;
    ~NyanithmPad();

    // Starts a background reader. An empty port enables automatic COM-port
    // discovery. Input frames are posted as SDL user events of eventType.
    bool start(const std::string& port, std::uint32_t eventType, std::string& outError);
    void stop();
    bool running() const { return running_.load(); }
    bool connected() const { return connected_.load(); }

  private:
    void run();

    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::uint32_t eventType_ = 0;
    std::string requestedPort_;
    std::thread thread_;
};

} // namespace platform
