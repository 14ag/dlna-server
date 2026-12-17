#ifndef NETWORK_MODE_H
#define NETWORK_MODE_H

#include <cstddef>
#include <atomic>
#include <cwctype>
#include <string>

// pure decisions for standby mode
// no windows types and no posix types so it compiles on both platforms
// mirrors the extraction pattern of close_pending_state h and health_check_policy h
enum class NetworkMode {
    Normal,
    Standby
};

enum class NetworkModeEvent {
    None,
    EnterStandby,
    LeaveStandby
};

inline std::atomic<bool>& ForceNoNetworkEndpointsForTest() {
    static std::atomic<bool> value{false};
    return value;
}

// zero usable endpoints at start means the server waits for a network
inline NetworkMode DecideStartMode(size_t realEndpointCount) {
    return realEndpointCount == 0 ? NetworkMode::Standby : NetworkMode::Normal;
}

inline bool IsLocalhostWhitelist(const std::wstring& value) {
    size_t start = 0;
    while (start <= value.size()) {
        size_t end = value.find(L',', start);
        std::wstring token = value.substr(start, end == std::wstring::npos ? end : end - start);
        size_t first = token.find_first_not_of(L" \t");
        size_t last = token.find_last_not_of(L" \t");
        if (first != std::wstring::npos) {
            token = token.substr(first, last - first + 1);
            for (wchar_t& ch : token) ch = static_cast<wchar_t>(std::towlower(ch));
            if (token == L"localhost" || token == L"127.0.0.1" || token == L"127.1") return true;
        }
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return false;
}

// mode is the current mode and realEndpointCount comes from a fresh endpoint enumeration
inline NetworkModeEvent DecideNetworkModeEvent(NetworkMode mode, size_t realEndpointCount) {
    if (mode == NetworkMode::Normal) {
        return realEndpointCount == 0 ? NetworkModeEvent::EnterStandby : NetworkModeEvent::None;
    }
    return realEndpointCount > 0 ? NetworkModeEvent::LeaveStandby : NetworkModeEvent::None;
}

// one copy of every user visible sentence so no front end can drift
inline const wchar_t* StandbyEnteredGuiText() {
    return L"Network connection lost. The server is available on this computer only and will go back online by itself when the network returns.";
}

inline const wchar_t* StandbyEnteredCliText() {
    return L"network connection lost, server available on this computer only";
}

#endif // NETWORK_MODE_H
