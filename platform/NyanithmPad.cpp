// CppSekai - nyanithm / chuniio-compatible serial input.
#include "NyanithmPad.hpp"

#include "Log.hpp"

#include <SDL.h>

#include <chrono>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace platform
{
namespace
{
#ifdef _WIN32
constexpr std::uint8_t kHandshake = 0xB0;
constexpr std::uint8_t kApiLevelCommand = 0xAF;
constexpr std::uint8_t kApiLevel = 0x11;
constexpr std::uint8_t kReadInput = 0xB1;
constexpr unsigned kBaudRate = 115200;
constexpr std::size_t kFrameLength = 33; // 32 touch channels + 1 AIR byte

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

HANDLE tryPort(const std::wstring& candidate, std::string& error)
{
    const std::wstring device = serialDeviceName(candidate);
    HANDLE port = CreateFileW(device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (port == INVALID_HANDLE_VALUE) {
        error = winError("open " + std::string(device.begin(), device.end()));
        return INVALID_HANDLE_VALUE;
    }
    if (!configurePort(port)) {
        error = winError("configure serial port");
        CloseHandle(port);
        return INVALID_HANDLE_VALUE;
    }

    const std::uint8_t handshake = kHandshake;
    std::uint8_t response = 0;
    if (!writeBytes(port, &handshake, 1) || !readExact(port, &response, 1, 200)
        || response != kHandshake) {
        error = "nyanithm handshake failed";
        CloseHandle(port);
        return INVALID_HANDLE_VALUE;
    }

    const std::uint8_t apiCommand = kApiLevelCommand;
    response = 0;
    if (!writeBytes(port, &apiCommand, 1) || !readExact(port, &response, 1, 200)
        || response != kApiLevel) {
        error = "nyanithm API level mismatch";
        CloseHandle(port);
        return INVALID_HANDLE_VALUE;
    }
    return port;
}

std::vector<std::wstring> candidatePorts(const std::string& requested)
{
    if (!requested.empty()) {
        return {widenAscii(requested)};
    }

    std::vector<std::wstring> ports;
    wchar_t name[16] = {};
    wchar_t target[512] = {};
    for (int number = 1; number <= 256; ++number) {
        wsprintfW(name, L"COM%d", number);
        if (QueryDosDeviceW(name, target, static_cast<DWORD>(std::size(target))) != 0) {
            ports.emplace_back(name);
        }
    }
    return ports;
}

HANDLE connectPad(const std::string& requested, std::wstring& connectedName, std::string& lastError)
{
    for (const std::wstring& candidate : candidatePorts(requested)) {
        std::string error;
        HANDLE port = tryPort(candidate, error);
        if (port != INVALID_HANDLE_VALUE) {
            connectedName = candidate;
            return port;
        }
        lastError = std::move(error);
    }
    return INVALID_HANDLE_VALUE;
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
#ifndef _WIN32
    (void)port;
    (void)eventType;
    outError = "nyanithm serial input requires Windows";
    return false;
#else
    requestedPort_ = port;
    eventType_ = eventType;
    running_.store(true);
    try {
        thread_ = std::thread(&NyanithmPad::run, this);
    } catch (...) {
        running_.store(false);
        outError = "could not create nyanithm input thread";
        return false;
    }
    return true;
#endif
}

void NyanithmPad::stop()
{
    running_.store(false);
    if (thread_.joinable()) {
        thread_.join();
    }
    connected_.store(false);
}

void NyanithmPad::run()
{
#ifndef _WIN32
    return;
#else
    std::string lastStatus;
    while (running_.load()) {
        std::wstring connectedName;
        std::string error;
        HANDLE port = connectPad(requestedPort_, connectedName, error);
        if (port == INVALID_HANDLE_VALUE) {
            connected_.store(false);
            const std::string status = error.empty() ? "no compatible serial device" : error;
            if (status != lastStatus) {
                logf(LogInput, "[nyanithm] %s%s\n", status.c_str(),
                    requestedPort_.empty() ? ", retrying" : "");
                lastStatus = status;
            }
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }

        connected_.store(true);
        lastStatus.clear();
        const std::string portText(connectedName.begin(), connectedName.end());
        logf(LogInput, "[nyanithm] connected to %s at %u baud\n", portText.c_str(), kBaudRate);

        std::uint32_t previousTouch = 0;
        std::uint8_t previousAir = 0;
        while (running_.load()) {
            const std::uint8_t readCommand = kReadInput;
            std::uint8_t frame[kFrameLength] = {};
            if (!writeBytes(port, &readCommand, 1)
                || !readExact(port, frame, kFrameLength, 30)) {
                logf(LogInput, "[nyanithm] serial input disconnected\n");
                break;
            }

            std::uint32_t touch = 0;
            for (std::size_t channel = 0; channel < 32; ++channel) {
                if (frame[channel] != 0) {
                    touch |= 1u << channel;
                }
            }
            const std::uint8_t air = frame[32] & 0x3Fu;
            if (touch != previousTouch || air != previousAir) {
                postFrame(eventType_, touch, air);
                previousTouch = touch;
                previousAir = air;
            }
        }
        if (previousTouch != 0 || previousAir != 0) {
            postFrame(eventType_, 0, 0);
        }
        CloseHandle(port);
        connected_.store(false);
        if (running_.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }
#endif
}

} // namespace platform
