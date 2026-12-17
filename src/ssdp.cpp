#include "ssdp.h"
#include "ssdp_common.h"
#include "config.h"
#include "dlna_utils.h"
#include "log.h"
#include "netutils.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <stdarg.h>
#include <random>
#include <vector>

#define SSDP_PORT 1900
#define SSDP_MULTICAST_IPV4 "239.255.255.250"
#define SSDP_MULTICAST_IPV6 "ff02::c"


namespace {
constexpr size_t kMaxDelayedResponses = 256;

void DiscoveryLog(const wchar_t* fmt, ...) {
    if (!AppConfig.IsDebugLogEnabled()) {
        return;
    }

    wchar_t buffer[2048];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buffer, 2048, _TRUNCATE, fmt, args);
    va_end(args);
    LogPrint(L"%ls", buffer);
}

bool IsDiscoverManHeader(const std::string& man) {
    std::string normalized = ToLowerAscii(TrimAscii(man));
    return normalized == "\"ssdp:discover\"" || normalized == "ssdp:discover";
}

bool SetOutboundInterface(SOCKET socket, const NetworkEndpoint& endpoint, bool multicast) {
    if (endpoint.family == AF_INET) {
        if (multicast) {
            const SOCKADDR_IN* addr4 = reinterpret_cast<const SOCKADDR_IN*>(&endpoint.sockaddr);
            in_addr localAddr = addr4->sin_addr;
            return setsockopt(socket,
                              IPPROTO_IP,
                              IP_MULTICAST_IF,
                              reinterpret_cast<const char*>(&localAddr),
                              sizeof(localAddr)) == 0;
        }

        DWORD ifIndex = htonl(endpoint.interfaceIndex);
        return setsockopt(socket,
                          IPPROTO_IP,
                          IP_UNICAST_IF,
                          reinterpret_cast<const char*>(&ifIndex),
                          sizeof(ifIndex)) == 0;
    }

    DWORD ifIndex = endpoint.interfaceIndex;
    return setsockopt(socket,
                      IPPROTO_IPV6,
                      multicast ? IPV6_MULTICAST_IF : IPV6_UNICAST_IF,
                      reinterpret_cast<const char*>(&ifIndex),
                      sizeof(ifIndex)) == 0;
}

const SSDPTarget* FindTarget(const std::vector<SSDPTarget>& targets, const std::string& requestedSt) {
    std::string lowered = ToLowerAscii(requestedSt);
    for (const auto& target : targets) {
        if (ToLowerAscii(target.st) == lowered) {
            return &target;
        }
    }
    return NULL;
}
}

SSDP& SSDP::Get() {
    static SSDP instance;
    return instance;
}

SSDP::SSDP()
    : m_running(false),
      m_hThread(NULL),
      m_ipv4Socket(INVALID_SOCKET),
      m_ipv6Socket(INVALID_SOCKET) {
}

bool SSDP::Start(const std::vector<NetworkEndpoint>& endpoints, int port, const std::wstring& serverName,
                 const std::wstring& uuid, bool isRejoin, bool useDefaultMulticastRouteForLoopback) {
    bool expectedIdle = false;
    if (!m_lifecycleBusy.compare_exchange_strong(expectedIdle, true, std::memory_order_acq_rel)) {
        LogPrint(L"SSDP Start rejected: a Start or Stop call is already in progress.");
        return false;
    }
    struct LifecycleGuard {
        std::atomic<bool>& flag;
        ~LifecycleGuard() { flag.store(false, std::memory_order_release); }
    } lifecycleGuard{ m_lifecycleBusy };

    if (m_running.load()) return true;

    m_useDefaultMulticastRouteForLoopback = useDefaultMulticastRouteForLoopback;

    {
        std::lock_guard<std::mutex> lock(m_endpointsMutex);
        m_endpoints = endpoints;
    }
    m_uuidStr = WideToUtf8(uuid);
    m_targets = BuildAdvertisedTargets(m_uuidStr);
    if (!m_bootIdAssigned) {
        m_bootId = static_cast<unsigned int>(time(nullptr));
        m_bootIdAssigned = true;
    } else if (isRejoin) {
        // rejoining the network after standby so the boot id must increase
        const unsigned int nowSeconds = static_cast<unsigned int>(time(nullptr));
        m_bootId = (std::max)(nowSeconds, m_bootId + 1);
    }
    // CONFIGID.UPNP.ORG stays fixed across every restart in this
    // process this server's description.xml and SCPD documents never
    // change at runtime so there is nothing for a bumped CONFIGID to
    // signal and bumping it would force every control point to
    // needlessly re fetch and re cache those documents on every
    // transient network triggered restart see UDA 1 1 section 1 2
    m_configId = 1;

    int ipv4EndpointCount = 0;
    int ipv6EndpointCount = 0;
    int ipv4JoinCount = 0;
    int ipv6JoinCount = 0;
    {
        std::lock_guard<std::mutex> lock(m_endpointsMutex);
        for (const auto& endpoint : m_endpoints) {
            if (endpoint.family == AF_INET) ++ipv4EndpointCount;
            else if (endpoint.family == AF_INET6) ++ipv6EndpointCount;
        }
    }

    m_ipv4Socket = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, NULL, 0, 0);
    if (m_ipv4Socket != INVALID_SOCKET) {
        BOOL reuse = TRUE;
        setsockopt(m_ipv4Socket, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        const DWORD kMulticastTTL = 4;
        setsockopt(m_ipv4Socket, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&kMulticastTTL), sizeof(kMulticastTTL));

        sockaddr_in localAddr = {};
        localAddr.sin_family = AF_INET;
        localAddr.sin_port = htons(SSDP_PORT);
        localAddr.sin_addr.s_addr = INADDR_ANY;

        if (bind(m_ipv4Socket, reinterpret_cast<SOCKADDR*>(&localAddr), sizeof(localAddr)) == SOCKET_ERROR) {
            LogPrint(L"SSDP IPv4 bind failed: %d", WSAGetLastError());
            closesocket(m_ipv4Socket);
            m_ipv4Socket = INVALID_SOCKET;
        } else {
        for (const auto& endpoint : EndpointsSnapshot()) {
            if (endpoint.family != AF_INET) {
                continue;
            }

            ip_mreq membership = {};
                if (InetPtonA(AF_INET, SSDP_MULTICAST_IPV4, &membership.imr_multiaddr) != 1) {
                    LogPrint(L"SSDP IPv4 multicast address parse failed");
                    continue;
                }
                membership.imr_interface = reinterpret_cast<const SOCKADDR_IN*>(&endpoint.sockaddr)->sin_addr;

                if (setsockopt(m_ipv4Socket, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&membership), sizeof(membership)) == 0) {
                    ++ipv4JoinCount;
                    DiscoveryLog(L"SSDP IPv4 multicast join ok: if=%lu addr=%hs", endpoint.interfaceIndex, endpoint.address.c_str());
                } else {
                    LogPrint(L"SSDP IPv4 multicast join failed: if=%lu addr=%hs err=%d", endpoint.interfaceIndex, endpoint.address.c_str(), WSAGetLastError());
                }
            }
        }
    }

    // offline loopback only set also tries the any address join
    // this is the join the python server uses and it is known to work with no adapter up
    if (m_ipv4Socket != INVALID_SOCKET && ipv4EndpointCount == 1 && IsLoopbackEndpoint(EndpointsSnapshot().front())) {
        ip_mreq anyMembership = {};
        InetPtonA(AF_INET, SSDP_MULTICAST_IPV4, &anyMembership.imr_multiaddr);
        anyMembership.imr_interface.s_addr = htonl(INADDR_ANY);
        if (setsockopt(m_ipv4Socket, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&anyMembership), sizeof(anyMembership)) == 0) {
            ++ipv4JoinCount;
            DiscoveryLog(L"SSDP IPv4 multicast any address join ok");
        }
    }
    m_ipv6Socket = WSASocketW(AF_INET6, SOCK_DGRAM, IPPROTO_UDP, NULL, 0, 0);
    if (m_ipv6Socket != INVALID_SOCKET) {
        BOOL reuse = TRUE;
        setsockopt(m_ipv6Socket, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        DWORD v6Only = 1;
        setsockopt(m_ipv6Socket, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6Only), sizeof(v6Only));
        const DWORD kMulticastHops = 4;
        setsockopt(m_ipv6Socket, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, reinterpret_cast<const char*>(&kMulticastHops), sizeof(kMulticastHops));

        sockaddr_in6 localAddr6 = {};
        localAddr6.sin6_family = AF_INET6;
        localAddr6.sin6_port = htons(SSDP_PORT);
        localAddr6.sin6_addr = in6addr_any;

        if (bind(m_ipv6Socket, reinterpret_cast<SOCKADDR*>(&localAddr6), sizeof(localAddr6)) == SOCKET_ERROR) {
            LogPrint(L"SSDP IPv6 bind failed: %d", WSAGetLastError());
            closesocket(m_ipv6Socket);
            m_ipv6Socket = INVALID_SOCKET;
        } else {
        for (const auto& endpoint : EndpointsSnapshot()) {
            if (endpoint.family != AF_INET6) {
                continue;
            }

            ipv6_mreq membership6 = {};
                inet_pton(AF_INET6, SSDP_MULTICAST_IPV6, &membership6.ipv6mr_multiaddr);
                membership6.ipv6mr_interface = endpoint.interfaceIndex;

                if (setsockopt(m_ipv6Socket, IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&membership6), sizeof(membership6)) == 0) {
                    ++ipv6JoinCount;
                    DiscoveryLog(L"SSDP IPv6 multicast join ok: if=%lu addr=%hs", endpoint.interfaceIndex, endpoint.address.c_str());
                } else {
                    LogPrint(L"SSDP IPv6 multicast join failed: if=%lu addr=%hs err=%d", endpoint.interfaceIndex, endpoint.address.c_str(), WSAGetLastError());
                }
            }
        }
    }

    if (m_ipv4Socket == INVALID_SOCKET && m_ipv6Socket == INVALID_SOCKET) {
        CloseSockets();
        return false;
    }
    if (ipv4JoinCount == 0 && ipv6JoinCount == 0) {
        LogPrint(L"SSDP multicast join failed on all endpoints: ipv4=%d/%d ipv6=%d/%d",
                 ipv4JoinCount, ipv4EndpointCount, ipv6JoinCount, ipv6EndpointCount);
        CloseSockets();
        return false;
    }

    m_running.store(true);
    m_workerThreadAlive.store(true, std::memory_order_release);
    m_hThread = CreateThread(NULL, 0, ThreadWorker, this, 0, NULL);
    if (!m_hThread) {
        m_workerThreadAlive.store(false, std::memory_order_release);
        m_running.store(false);
        CloseSockets();
        return false;
    }
    m_responseThread = std::thread(&SSDP::ResponseWorker, this);

    // Fire initial SSDP alive burst asynchronously so Server::Start() is not
    // blocked from launching the background scan while the burst completes.
    // The burst sleep + sendto calls can block for 300ms+ or hang entirely in
    // environments without multicast support (test infrastructure).
    // this thread is joined in Stop before CloseSockets runs
    // it must not be detached or it can read m_ipv4Socket m_ipv6Socket
    // at the same time Stop is writing them during teardown
    m_initialBurstThread = std::thread([this]() {
        Sleep(ComputeSsdpStartupJitterMilliseconds());
        static const DWORD kFollowUpDelaysMs[] = { 0, 1000, 3000, 8000, 20000 };
        for (DWORD delayMs : kFollowUpDelaysMs) {
            if (delayMs > 0) {
                std::unique_lock<std::mutex> burstLock(m_burstMutex);
                if (m_burstCondition.wait_for(burstLock, std::chrono::milliseconds(delayMs),
                                              [this]() { return !m_running.load(); })) {
                    return;
                }
            }
            if (!m_running.load()) return;
            SendNotifyBurst("ssdp:alive", 2, 150);
        }
    });
    return true;
}

void SSDP::Stop() {
    bool expectedIdle = false;
    if (!m_lifecycleBusy.compare_exchange_strong(expectedIdle, true, std::memory_order_acq_rel)) {
        LogPrint(L"SSDP Stop rejected: a Start or Stop call is already in progress.");
        return;
    }
    struct LifecycleGuard {
        std::atomic<bool>& flag;
        ~LifecycleGuard() { flag.store(false, std::memory_order_release); }
    } lifecycleGuard{ m_lifecycleBusy };

    if (!m_running.load()) return;

    // send any delayed search response that is already due or due
    // within the next quarter second before this restart closes the
    // socket it would have gone out on rather than silently dropping
    // it see task 3 of the ssdp restart storm fix workflow document
    {
        std::vector<DelayedSearchResponse> dueSoon;
        const auto flushDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
        {
            std::lock_guard<std::mutex> responseLock(m_responseMutex);
            for (auto it = m_delayedResponses.begin(); it != m_delayedResponses.end();) {
                if (it->dueAt <= flushDeadline) {
                    dueSoon.push_back(std::move(*it));
                    it = m_delayedResponses.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (const auto& response : dueSoon) {
            SendDelayedSearchResponse(response);
        }
    }

    m_running.store(false);
    m_burstCondition.notify_all();
    SendNotifyBurst("ssdp:byebye", 1, 0);
    if (m_ipv4Socket != INVALID_SOCKET) shutdown(m_ipv4Socket, SD_BOTH);
    if (m_ipv6Socket != INVALID_SOCKET) shutdown(m_ipv6Socket, SD_BOTH);
    m_responseCondition.notify_all();

    if (m_hThread) {
        WaitForSingleObject(m_hThread, INFINITE);
        CloseHandle(m_hThread);
        m_hThread = NULL;
    }
    if (m_responseThread.joinable()) {
        m_responseThread.join();
    }
    if (m_initialBurstThread.joinable()) {
        m_initialBurstThread.join();
    }
    CloseSockets();
}

void SSDP::CloseSockets() {
    if (m_ipv4Socket != INVALID_SOCKET) {
        closesocket(m_ipv4Socket);
        m_ipv4Socket = INVALID_SOCKET;
    }

    if (m_ipv6Socket != INVALID_SOCKET) {
        closesocket(m_ipv6Socket);
        m_ipv6Socket = INVALID_SOCKET;
    }
}

void SSDP::SendNotifyRound(const char* nts) {
    const std::vector<SSDPTarget>& targets = m_targets;
    std::string serverHeader = GetDlnaServerHeader();

    const auto endpoints = EndpointsSnapshot();
    for (const auto& endpoint : endpoints) {
        SOCKET socket = (endpoint.family == AF_INET) ? m_ipv4Socket : m_ipv6Socket;
        if (socket == INVALID_SOCKET) {
            continue;
        }

        std::mutex& sendMutex = (endpoint.family == AF_INET) ? m_ipv4SendMutex : m_ipv6SendMutex;
        std::lock_guard<std::mutex> socketLock(sendMutex);
        const bool useDefaultRoute = m_useDefaultMulticastRouteForLoopback && IsLoopbackEndpoint(endpoint);
        if (!useDefaultRoute && !SetOutboundInterface(socket, endpoint, true)) {
            LogPrint(L"SSDP notify interface select failed: family=%d if=%lu err=%d", endpoint.family, endpoint.interfaceIndex, WSAGetLastError());
            continue;
        }

        sockaddr_storage dest = {};
        int destLen = 0;
        std::string hostHeader;

        if (endpoint.family == AF_INET) {
            sockaddr_in dest4 = {};
            dest4.sin_family = AF_INET;
            dest4.sin_port = htons(SSDP_PORT);
            inet_pton(AF_INET, SSDP_MULTICAST_IPV4, &dest4.sin_addr);
            memcpy(&dest, &dest4, sizeof(dest4));
            destLen = sizeof(dest4);
            hostHeader = SSDP_MULTICAST_IPV4;
        } else {
            sockaddr_in6 dest6 = {};
            dest6.sin6_family = AF_INET6;
            dest6.sin6_port = htons(SSDP_PORT);
            dest6.sin6_scope_id = endpoint.interfaceIndex;
            inet_pton(AF_INET6, SSDP_MULTICAST_IPV6, &dest6.sin6_addr);
            memcpy(&dest, &dest6, sizeof(dest6));
            destLen = sizeof(dest6);
            hostHeader = "[FF02::C]";
        }

        for (const auto& target : targets) {
            std::string message;
            if (std::strcmp(nts, "ssdp:byebye") == 0) {
                message =
                    "NOTIFY * HTTP/1.1\r\n"
                    "HOST: " + hostHeader + ":" + std::to_string(SSDP_PORT) + "\r\n" +
                    "NT: " + target.st + "\r\n" +
                    "NTS: " + nts + "\r\n" +
                    "USN: " + target.usn + "\r\n"
                    "BOOTID.UPNP.ORG: " + std::to_string(m_bootId) + "\r\n"
                    "CONFIGID.UPNP.ORG: " + std::to_string(m_configId) + "\r\n"
                    "OPT: \"http://schemas.upnp.org/upnp/1/0/\"; ns=01\r\n"
                    "01-NLS: " + std::to_string(m_bootId) + "\r\n"
                    "\r\n";
            } else {
                message =
                    "NOTIFY * HTTP/1.1\r\n"
                    "HOST: " + hostHeader + ":" + std::to_string(SSDP_PORT) + "\r\n"
                    "CACHE-CONTROL: max-age=1800\r\n"
                    "LOCATION: " + endpoint.locationUrl + "\r\n"
                    "NT: " + target.st + "\r\n" +
                    "NTS: " + nts + "\r\n"
                    "SERVER: " + serverHeader + "\r\n" +
                    "USN: " + target.usn + "\r\n"
                    "BOOTID.UPNP.ORG: " + std::to_string(m_bootId) + "\r\n"
                    "CONFIGID.UPNP.ORG: " + std::to_string(m_configId) + "\r\n"
                    "OPT: \"http://schemas.upnp.org/upnp/1/0/\"; ns=01\r\n"
                    "01-NLS: " + std::to_string(m_bootId) + "\r\n"
                    "\r\n";
            }

            int sent = sendto(socket, message.c_str(), static_cast<int>(message.size()), 0, reinterpret_cast<const SOCKADDR*>(&dest), destLen);
            if (sent == SOCKET_ERROR) {
                LogPrint(L"SSDP send failed: nts=%hs target=%hs err=%d", nts, target.st.c_str(), WSAGetLastError());
                continue;
            }
            DiscoveryLog(L"SSDP notify sent: nts=%hs target=%hs location=%hs if=%lu", nts, target.st.c_str(), endpoint.locationUrl.c_str(), endpoint.interfaceIndex);
        }
    }
}

void SSDP::SendNotifyBurst(const char* nts, int rounds, DWORD delayMs) {
    for (int i = 0; i < rounds; ++i) {
        SendNotifyRound(nts);
        if (i + 1 < rounds && delayMs > 0) {
            Sleep(delayMs);
        }
    }
}

void SSDP::QueueSearchResponses(DelayedSearchResponse response) {
    if (response.messages.empty()) return;
    {
        std::lock_guard<std::mutex> lock(m_responseMutex);
        if (CoalesceDelayedResponse(m_delayedResponses, std::move(response))) {
            return;
        }
        if (m_delayedResponses.size() >= kMaxDelayedResponses) {
            m_delayedResponses.pop_front();
        }
        m_delayedResponses.push_back(std::move(response));
    }
    m_responseCondition.notify_one();
}

void SSDP::QueueTestResponseDueNow() {
    const auto endpoints = EndpointsSnapshot();
    if (endpoints.empty()) return;
    const NetworkEndpoint* endpoint = nullptr;
    if (m_ipv4Socket != INVALID_SOCKET) {
        for (const auto& candidate : endpoints) {
            if (candidate.family == AF_INET) { endpoint = &candidate; break; }
        }
    } else if (m_ipv6Socket != INVALID_SOCKET) {
        for (const auto& candidate : endpoints) {
            if (candidate.family == AF_INET6) { endpoint = &candidate; break; }
        }
    }
    if (!endpoint) return;
    DelayedSearchResponse response = {};
    response.socket = (endpoint->family == AF_INET) ? m_ipv4Socket : m_ipv6Socket;
    response.endpoint = *endpoint;
    response.dueAt = std::chrono::steady_clock::now();
    if (endpoint->family == AF_INET) {
        SOCKADDR_IN* remote = reinterpret_cast<SOCKADDR_IN*>(&response.remoteAddr);
        remote->sin_family = AF_INET;
        remote->sin_port = htons(static_cast<u_short>(SSDP_PORT));
        remote->sin_addr.s_addr = inet_addr(SSDP_MULTICAST_IPV4);
        response.remoteLen = sizeof(SOCKADDR_IN);
    } else {
        SOCKADDR_IN6* remote = reinterpret_cast<SOCKADDR_IN6*>(&response.remoteAddr);
        remote->sin6_family = AF_INET6;
        remote->sin6_port = htons(static_cast<u_short>(SSDP_PORT));
        remote->sin6_addr = in6addr_any;
        remote->sin6_scope_id = endpoint->interfaceIndex;
        response.remoteLen = sizeof(SOCKADDR_IN6);
    }
    response.messages.push_back("HTTP/1.1 200 OK\r\n\r\n");
    QueueSearchResponses(std::move(response));
}

void SSDP::SendDelayedSearchResponse(const DelayedSearchResponse& response) {
    if (!m_running.load()) {
        return;
    }
    std::mutex& sendMutex = (response.endpoint.family == AF_INET) ? m_ipv4SendMutex : m_ipv6SendMutex;
    std::lock_guard<std::mutex> socketLock(sendMutex);
    if (!IsLoopbackEndpoint(response.endpoint) &&
        !SetOutboundInterface(response.socket, response.endpoint, false)) {
        LogPrint(L"SSDP response interface select failed: if=%lu err=%d", response.endpoint.interfaceIndex, WSAGetLastError());
        return;
    }

    for (size_t i = 0; i < response.messages.size(); ++i) {
        const std::string& message = response.messages[i];
        int sent = SOCKET_ERROR;
        for (int attempt = 0; attempt < kSearchResponseSendCount; ++attempt) {
            sent = sendto(response.socket,
                          message.c_str(),
                          static_cast<int>(message.size()),
                          0,
                          reinterpret_cast<const SOCKADDR*>(&response.remoteAddr),
                          response.remoteLen);
            if (sent == SOCKET_ERROR) break;
        }
        const std::string st = i < response.logSt.size() ? response.logSt[i] : std::string();
        const std::string usn = i < response.logUsn.size() ? response.logUsn[i] : std::string();
        std::string destination = SockaddrToLiteral(reinterpret_cast<const SOCKADDR*>(&response.remoteAddr));
        if (sent == SOCKET_ERROR) {
            LogPrint(L"SSDP send failed: dst=%hs st=%hs usn=%hs err=%d", destination.c_str(), st.c_str(), usn.c_str(), WSAGetLastError());
            continue;
        }
        DiscoveryLog(L"SSDP response sent: dst=%hs st=%hs usn=%hs location=%hs", destination.c_str(), st.c_str(), usn.c_str(), response.endpoint.locationUrl.c_str());
    }
}

void SSDP::ResponseWorker() {
    while (true) {
        DelayedSearchResponse response = {};
        {
            std::unique_lock<std::mutex> lock(m_responseMutex);
            while (m_running.load() && m_delayedResponses.empty()) {
                m_responseCondition.wait(lock);
            }
            if (!m_running.load()) {
                m_delayedResponses.clear();
                break;
            }

            auto next = std::min_element(m_delayedResponses.begin(), m_delayedResponses.end(),
                [](const DelayedSearchResponse& a, const DelayedSearchResponse& b) {
                    return a.dueAt < b.dueAt;
                });
            auto now = std::chrono::steady_clock::now();
            if (next->dueAt > now) {
                m_responseCondition.wait_until(lock, next->dueAt);
                continue;
            }

            response = std::move(*next);
            m_delayedResponses.erase(next);
        }

        SendDelayedSearchResponse(response);
    }
}

void SSDP::HandleSearchRequest(SOCKET socket, const SOCKADDR* remoteAddr, int remoteLen, const std::string& request) {
    size_t firstLineEnd = request.find("\r\n");
    if (firstLineEnd == std::string::npos) {
        DiscoveryLog(L"SSDP request ignored: malformed start line");
        return;
    }

    std::string firstLine = request.substr(0, firstLineEnd);
    if (IsSsdpNotifyStartLine(firstLine)) return;
    if (ToLowerAscii(firstLine) != "m-search * http/1.1") {
        DiscoveryLog(L"SSDP request ignored: start line=%hs", firstLine.c_str());
        return;
    }

    std::string man = FindHeaderValueCaseInsensitive(request, "MAN");
    std::string st = FindHeaderValueCaseInsensitive(request, "ST");
    std::string mxStr = FindHeaderValueCaseInsensitive(request, "MX");
    int mx = 1;
    if (!mxStr.empty() && !TryParseIntStrict(TrimAscii(mxStr), mx)) {
        mx = 1;
    }
    std::string source = SockaddrToLiteral(remoteAddr);

    DiscoveryLog(L"SSDP search in: src=%hs st=%hs mx=%d man=%hs", source.c_str(), st.c_str(), mx, man.c_str());

    if (!IsDiscoverManHeader(man)) {
        DiscoveryLog(L"SSDP search ignored: invalid MAN from %hs", source.c_str());
        return;
    }

    const auto endpoints = EndpointsSnapshot();
    const NetworkEndpoint* endpoint = SelectBestEndpoint(endpoints, remoteAddr);
    if (!endpoint || endpoint->family != remoteAddr->sa_family) {
        // SelectBestEndpoint's final fallback can return an endpoint of
        // the wrong address family when no same family endpoint exists
        // mirrors the same re check already present in
        // posix_ssdp cpp HandleSearchRequest see F-DISCOVERY-01
        DiscoveryLog(L"SSDP search ignored: no endpoint match for %hs", source.c_str());
        return;
    }

    const std::vector<SSDPTarget>& targets = m_targets;
    std::vector<const SSDPTarget*> responses;
    if (_stricmp(st.c_str(), "ssdp:all") == 0) {
        for (const auto& target : targets) {
            responses.push_back(&target);
        }
    } else {
        const SSDPTarget* match = FindTarget(targets, st);
        if (!match) {
            DiscoveryLog(L"SSDP search ignored: unsupported ST=%hs", st.c_str());
            return;
        }
        responses.push_back(match);
    }

    DWORD delayMs = ComputeDelayMilliseconds(mx);
    DiscoveryLog(L"SSDP search match: src=%hs delayMs=%lu location=%hs", source.c_str(), delayMs, endpoint->locationUrl.c_str());

    std::string date = BuildHttpDateHeaderValue();
    std::string serverHeader = GetDlnaServerHeader();
    DelayedSearchResponse delayed = {};
    delayed.socket = socket;
    delayed.remoteLen = remoteLen;
    delayed.endpoint = *endpoint;
    delayed.dueAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(delayMs);
    memcpy(&delayed.remoteAddr, remoteAddr, remoteLen);
    for (const SSDPTarget* target : responses) {
        SsdpSearchResponseFields fields;
        fields.date = date;
        fields.serverHeader = serverHeader;
        fields.locationUrl = endpoint->locationUrl;
        fields.st = target->st;
        fields.usn = target->usn;
        fields.bootId = m_bootId;
        fields.configId = m_configId;

        delayed.messages.push_back(BuildSearchResponseMessage(fields));
        delayed.logSt.push_back(target->st);
        delayed.logUsn.push_back(target->usn);
        DiscoveryLog(L"SSDP response queued: dst=%hs st=%hs usn=%hs location=%hs", source.c_str(), target->st.c_str(), target->usn.c_str(), endpoint->locationUrl.c_str());
    }
    if (delayMs == 0) {
        SendDelayedSearchResponse(delayed);
    } else {
        QueueSearchResponses(std::move(delayed));
    }
}

DWORD WINAPI SSDP::ThreadWorker(LPVOID lpParam) {
    SSDP* pThis = reinterpret_cast<SSDP*>(lpParam);
    ULONGLONG lastNotifyTicks = GetTickCount64();
    const std::vector<NetworkEndpoint> startEndpoints = pThis->EndpointsSnapshot();
    const bool loopbackOnly = !startEndpoints.empty() && IsLoopbackEndpoint(startEndpoints.front());
    ULONGLONG nextAliveIntervalMs = SsdpAliveIntervalMilliseconds(loopbackOnly);

    while (pThis->m_running.load()) {
        fd_set readfds;
        FD_ZERO(&readfds);

        int socketCount = 0;
        if (pThis->m_ipv4Socket != INVALID_SOCKET) {
            FD_SET(pThis->m_ipv4Socket, &readfds);
            ++socketCount;
        }
        if (pThis->m_ipv6Socket != INVALID_SOCKET) {
            FD_SET(pThis->m_ipv6Socket, &readfds);
            ++socketCount;
        }
        if (socketCount == 0) {
            break;
        }

        timeval tv = { 1, 0 };
        int result = select(0, &readfds, NULL, NULL, &tv);
        if (!pThis->m_running.load()) {
            break;
        }

        ULONGLONG now = GetTickCount64();
        if (now - lastNotifyTicks > nextAliveIntervalMs) {
            pThis->SendNotifyRound("ssdp:alive");
            lastNotifyTicks = now;
            nextAliveIntervalMs = SsdpAliveIntervalMilliseconds(loopbackOnly);
        }

        if (result <= 0) {
            continue;
        }

        SOCKET sockets[] = { pThis->m_ipv4Socket, pThis->m_ipv6Socket };
        for (SOCKET socket : sockets) {
            if (socket == INVALID_SOCKET || !FD_ISSET(socket, &readfds)) {
                continue;
            }

            char buffer[4096];
            sockaddr_storage senderAddr = {};
            int senderAddrSize = sizeof(senderAddr);
            int bytesRead = recvfrom(socket, buffer, sizeof(buffer) - 1, 0, reinterpret_cast<SOCKADDR*>(&senderAddr), &senderAddrSize);
            if (bytesRead <= 0) {
                continue;
            }

            buffer[bytesRead] = '\0';
            pThis->HandleSearchRequest(socket, reinterpret_cast<const SOCKADDR*>(&senderAddr), senderAddrSize, std::string(buffer, bytesRead));
        }
    }

    pThis->m_workerThreadAlive.store(false, std::memory_order_release);
    return 0;
}
