// CppSekai - nyanithm / chuniio-compatible serial input.
#include "NyanithmPad.hpp"

#include "Log.hpp"

#include <SDL.h>

#include <algorithm>
#include <iterator>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__linux__)
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace platform
{
namespace
{
#if defined(_WIN32) || defined(__linux__)
constexpr std::uint8_t kHandshake = 0xB0;
constexpr std::uint8_t kApiLevelCommand = 0xAF;
constexpr std::uint8_t kApiLevel = 0x11;
constexpr std::uint8_t kReadInput = 0xB1;
constexpr unsigned kBaudRate = 115200;
constexpr std::size_t kFrameLength = 33; // 32 touch channels + 1 AIR byte
#endif

#ifdef _WIN32
using Port = HANDLE;
const Port kInvalidPort = INVALID_HANDLE_VALUE;

std::wstring widenAscii(const std::string& text)
{
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), length);
    out.resize(static_cast<std::size_t>(length - 1));
    return out;
}

std::wstring serialDeviceName(std::wstring port)
{
    while (!port.empty() && (port.back() == L' ' || port.back() == L'\t')) {
        port.pop_back();
    }
    if (port.rfind(L"\\\\.\\", 0) == 0) {
        return port;
    }
    if (port.rfind(L"COM", 0) == 0 || port.rfind(L"com", 0) == 0) {
        return L"\\\\.\\" + port;
    }
    return port;
}

std::string winError(const std::string& action)
{
    return std::string(action) + " (Win32 " + std::to_string(GetLastError()) + ")";
}

bool writeBytes(HANDLE port, const void* data, DWORD length)
{
    DWORD written = 0;
    return WriteFile(port, data, length, &written, nullptr) != FALSE && written == length;
}

bool readExact(HANDLE port, std::uint8_t* data, std::size_t length, DWORD timeoutMs)
{
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    std::size_t offset = 0;
    while (offset < length && GetTickCount64() <= deadline) {
        DWORD received = 0;
        if (ReadFile(port, data + offset, static_cast<DWORD>(length - offset), &received, nullptr)
            == FALSE) {
            return false;
        }
        offset += received;
        if (received == 0) {
            Sleep(1);
        }
    }
    return offset == length;
}

bool configurePort(HANDLE port)
{
    DCB state{};
    state.DCBlength = sizeof(state);
    if (GetCommState(port, &state) == FALSE) {
        return false;
    }
    state.BaudRate = kBaudRate;
    state.ByteSize = 8;
    state.Parity = NOPARITY;
    state.StopBits = ONESTOPBIT;
    state.fBinary = TRUE;
    state.fParity = FALSE;
    state.fOutxCtsFlow = FALSE;
    state.fOutxDsrFlow = FALSE;
    state.fDtrControl = DTR_CONTROL_ENABLE;
    state.fDsrSensitivity = FALSE;
    state.fOutX = FALSE;
    state.fInX = FALSE;
    state.fErrorChar = FALSE;
    state.fNull = FALSE;
    state.fRtsControl = RTS_CONTROL_DISABLE;
    if (SetCommState(port, &state) == FALSE) {
        return false;
    }

    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    timeouts.ReadTotalTimeoutConstant = 5;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    timeouts.WriteTotalTimeoutConstant = 100;
    if (SetCommTimeouts(port, &timeouts) == FALSE) {
        return false;
    }
    SetupComm(port, 4096, 4096);
    PurgeComm(port, PURGE_RXCLEAR | PURGE_TXCLEAR);
    return true;
}

Port openPort(const std::string& candidate, std::string& error)
{
    const std::wstring device = serialDeviceName(widenAscii(candidate));
    HANDLE port = CreateFileW(device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (port == INVALID_HANDLE_VALUE) {
        error = winError("open " + candidate);
        return INVALID_HANDLE_VALUE;
    }
    if (!configurePort(port)) {
        error = winError("configure " + candidate);
        CloseHandle(port);
        return INVALID_HANDLE_VALUE;
    }

    return port;
}

void closePort(Port port)
{
    CloseHandle(port);
}

#elif defined(__linux__)
using Port = int;
constexpr Port kInvalidPort = -1;
using Clock = std::chrono::steady_clock;

void closePort(Port port)
{
    close(port);
}

bool configurePort(Port port)
{
    termios state{};
    if (tcgetattr(port, &state) == -1) {
        return false;
    }
    cfmakeraw(&state);
    state.c_cflag &= ~(CSIZE | PARENB | CSTOPB | CRTSCTS);
    state.c_cflag |= CS8 | CLOCAL | CREAD;
    state.c_iflag &= ~(IXON | IXOFF | IXANY);
    state.c_cc[VMIN] = 1;
    state.c_cc[VTIME] = 0;
    return cfsetispeed(&state, B115200) == 0 && cfsetospeed(&state, B115200) == 0
        && tcsetattr(port, TCSANOW, &state) == 0 && tcflush(port, TCIOFLUSH) == 0;
}

Port openPort(const std::string& candidate, std::string& error)
{
    const Port port = open(candidate.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (port == kInvalidPort) {
        error = "open " + candidate + ": " + std::strerror(errno);
        return kInvalidPort;
    }
    // The lock follows the tty, so a second instance can't poll through a different alias.
    const bool locked = flock(port, LOCK_EX | LOCK_NB) == 0;
    if (!locked || !configurePort(port)) {
        error = (locked ? "configure " : "lock ") + candidate + ": " + std::strerror(errno);
        closePort(port);
        return kInvalidPort;
    }
    return port;
}

bool waitForPort(Port port, short events, Clock::time_point deadline)
{
    for (;;) {
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
        if (remaining.count() <= 0) {
            return false;
        }
        pollfd descriptor{port, events, 0};
        const int result = poll(&descriptor, 1, static_cast<int>(remaining.count()));
        if (result < 0 && errno == EINTR) {
            continue;
        }
        return result > 0 && (descriptor.revents & events) != 0
            && (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) == 0;
    }
}

bool writeBytes(Port port, const void* data, std::size_t length)
{
    const auto deadline = Clock::now() + std::chrono::milliseconds(100);
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::size_t offset = 0;
    while (offset < length && waitForPort(port, POLLOUT, deadline)) {
        const auto count = write(port, bytes + offset, length - offset);
        if (count > 0) {
            offset += static_cast<std::size_t>(count);
        } else if (count == 0 || (errno != EINTR && errno != EAGAIN)) {
            return false;
        }
    }
    return offset == length;
}

bool readExact(Port port, std::uint8_t* data, std::size_t length, unsigned timeoutMs)
{
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    std::size_t offset = 0;
    while (offset < length && waitForPort(port, POLLIN, deadline)) {
        const auto count = read(port, data + offset, length - offset);
        if (count > 0) {
            offset += static_cast<std::size_t>(count);
        } else if (count == 0 || (errno != EINTR && errno != EAGAIN)) {
            return false;
        }
    }
    return offset == length;
}
#endif

#if defined(_WIN32) || defined(__linux__)
bool probePad(Port port, std::string& error)
{
    std::uint8_t response = 0;
    if (!writeBytes(port, &kHandshake, 1) || !readExact(port, &response, 1, 200)
        || response != kHandshake) {
        error = "handshake failed";
        return false;
    }
    if (!writeBytes(port, &kApiLevelCommand, 1) || !readExact(port, &response, 1, 200)) {
        error = "API query failed";
        return false;
    }
    if (response != kApiLevel) {
        error = "API level mismatch";
        return false;
    }
    return true;
}

bool readInput(Port port, std::uint32_t& touch, std::uint8_t& air)
{
    std::uint8_t frame[kFrameLength];
    if (!writeBytes(port, &kReadInput, 1) || !readExact(port, frame, kFrameLength, 30)) {
        return false;
    }
    touch = 0;
    for (std::size_t channel = 0; channel < 32; ++channel) {
        if (frame[channel] != 0) {
            touch |= 1u << channel;
        }
    }
    air = frame[32] & 0x3Fu;
    return true;
}

void postFrame(std::uint32_t eventType, std::uint32_t touchMask, std::uint8_t air)
{
    SDL_Event event{};
    event.type = eventType;
    event.user.timestamp = SDL_GetTicks();
    event.user.code = 0;
    event.user.data1 = reinterpret_cast<void*>(static_cast<std::uintptr_t>(touchMask));
    event.user.data2 = reinterpret_cast<void*>(static_cast<std::uintptr_t>(air));
    if (SDL_PushEvent(&event) < 0) {
        logf(LogInput, "[nyanithm] SDL event queue full\n");
    }
}
#endif
} // namespace

std::vector<std::string> NyanithmPad::availablePorts()
{
    std::vector<std::string> ports;
#ifdef _WIN32
    wchar_t name[16] = {};
    wchar_t target[512] = {};
    for (int number = 1; number <= 256; ++number) {
        wsprintfW(name, L"COM%d", number);
        if (QueryDosDeviceW(name, target, static_cast<DWORD>(std::size(target))) != 0) {
            ports.push_back("COM" + std::to_string(number));
        }
    }
#elif defined(__linux__)
    namespace fs = std::filesystem;
    std::vector<fs::path> targets;
    const auto append = [&](const fs::path& path) {
        std::error_code ec;
        const auto target = fs::canonical(path, ec);
        if (!ec && fs::is_character_file(target, ec)
            && std::find(targets.begin(), targets.end(), target) == targets.end()) {
            targets.push_back(target);
            ports.push_back(path.string());
        }
    };
    std::vector<fs::path> usbNames;
    std::error_code ec;
    const fs::directory_iterator end;
    for (fs::directory_iterator it("/dev/serial/by-id", ec); !ec && it != end; it.increment(ec)) {
        usbNames.push_back(it->path());
    }
    const auto isNyanithm = [](const fs::path& path) {
        const auto name = path.filename().string();
        return name.find("Nyanithm") != std::string::npos || name.find("nyanithm") != std::string::npos;
    };
    std::sort(usbNames.begin(), usbNames.end(), [&](const fs::path& a, const fs::path& b) {
        return isNyanithm(a) == isNyanithm(b) ? a < b : isNyanithm(a);
    });
    for (const auto& path : usbNames) {
        append(path);
    }
    std::vector<fs::path> usbTtys;
    ec.clear();
    for (fs::directory_iterator it("/dev", ec); !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (name.starts_with("ttyACM") || name.starts_with("ttyUSB")) {
            usbTtys.push_back(it->path());
        }
    }
    std::sort(usbTtys.begin(), usbTtys.end());
    for (const auto& path : usbTtys) {
        append(path);
    }
#endif
    return ports;
}

NyanithmPad::~NyanithmPad()
{
    stop();
}

bool NyanithmPad::start(const std::string& port, std::uint32_t eventType, std::string& outError)
{
    if (running()) {
        return true;
    }
    if (eventType == 0 || eventType == 0xFFFFFFFFu) {
        outError = "invalid SDL event type";
        return false;
    }
#if !defined(_WIN32) && !defined(__linux__)
    (void)port;
    (void)eventType;
    outError = "nyanithm serial input requires Windows or Linux";
    return false;
#else
    requestedPort_ = port;
    eventType_ = eventType;
    running_.store(true);
    setStatus(State::Connecting);
    try {
        thread_ = std::thread(&NyanithmPad::run, this);
    } catch (...) {
        running_.store(false);
        setStatus(State::Stopped);
        outError = "could not create nyanithm input thread";
        return false;
    }
    return true;
#endif
}

void NyanithmPad::stop()
{
    {
        // Hold the same mutex as waitToRetry so a stop can't miss the wakeup.
        const std::lock_guard lock(mutex_);
        running_.store(false);
    }
    wake_.notify_one();
    if (thread_.joinable()) {
        thread_.join();
    }
    setStatus(State::Stopped);
}

NyanithmPad::Status NyanithmPad::status() const
{
    const std::lock_guard lock(mutex_);
    return status_;
}

void NyanithmPad::setStatus(State state, const std::string& port)
{
    const std::lock_guard lock(mutex_);
    status_ = {state, port};
}

void NyanithmPad::waitToRetry(std::chrono::milliseconds delay)
{
    std::unique_lock lock(mutex_);
    wake_.wait_for(lock, delay, [&] { return !running_.load(); });
}

void NyanithmPad::run()
{
#if defined(_WIN32) || defined(__linux__)
    std::string lastStatus;
    while (running_.load()) {
        const auto candidates = requestedPort_.empty() ? availablePorts()
                                                       : std::vector<std::string>{requestedPort_};
        std::string failure = "no compatible serial device";
        for (const auto& candidate : candidates) {
            if (!running_.load()) {
                break;
            }
            std::string error;
            const Port port = openPort(candidate, error);
            if (port == kInvalidPort) {
                failure = error;
                continue;
            }
            if (!probePad(port, error)) {
                failure = candidate + ": " + error;
                closePort(port);
                continue;
            }
            std::uint32_t touch = 0;
            std::uint8_t air = 0;
            if (!readInput(port, touch, air)) {
                failure = candidate + ": no input frame after handshake";
                closePort(port);
                continue;
            }

            setStatus(State::Connected, candidate);
            lastStatus.clear();
            logf(LogInput, "[nyanithm] connected to %s at %u baud\n", candidate.c_str(), kBaudRate);
            std::uint32_t previousTouch = 0;
            std::uint8_t previousAir = 0;
            do {
                if (touch != previousTouch || air != previousAir) {
                    postFrame(eventType_, touch, air);
                    previousTouch = touch;
                    previousAir = air;
                }
            } while (running_.load() && readInput(port, touch, air));
            if (previousTouch != 0 || previousAir != 0) {
                postFrame(eventType_, 0, 0);
            }
            closePort(port);
            failure = candidate + ": serial input disconnected";
            break;
        }
        if (running_.load()) {
            setStatus(State::Retrying);
            if (failure != lastStatus) {
                logf(LogInput, "[nyanithm] %s, retrying\n", failure.c_str());
                lastStatus = failure;
            }
            waitToRetry(std::chrono::seconds(2));
        }
    }
#endif
}

} // namespace platform
