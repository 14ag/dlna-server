#ifndef HTTP_COMMON_H
#define HTTP_COMMON_H

#include <functional>
#include <string>

// 1 MiB cap on a single SOAP request body, shared by every
// ContentDirectory/ConnectionManager POST handler on both platforms.
constexpr size_t kMaxSoapBodyBytes = 1024 * 1024;
constexpr size_t kHttpBufSize = 8192;

// Shared by httpserver.cpp (Win32) and posix_httpserver.cpp (POSIX): the
// maximum number of simultaneously handled client connections. One
// canonical definition so the two platforms cannot silently drift apart
// (they previously carried two hand-synced literals with a comment
// asking maintainers to keep them equal by hand).
constexpr size_t kMaxClientThreads = 64;

std::string BuildSubtitleUrl(const std::string& hostUrl, int itemId);
// empty string when the item has no subtitle
std::string BuildCaptionInfoHeader(const std::string& hostUrl, int itemId, bool hasSubtitle);
std::string ConnectionHeader(bool keepAlive);
bool ShouldKeepAlive(const std::string& req);
std::string SplitRequestTarget(const std::string& requestTarget);
bool ValidateHostHeader(const std::string& host);

// strips an optional trailing dot extension segment for example
// turns 123 dot mkv into 123 leaving only the leading digits so
// the caller can hand the result to TryParseIntStrict the media
// subtitle and albumart routes all share this parsing shape
std::string StripResourceIdExtension(const std::string& idAndSuffix);

// recvOnce must behave like POSIX recv()/Winsock recv(): read up to the
// requested byte count into the buffer, return the byte count read, 0 on
// orderly shutdown, or a negative value on error. Callers supply a lambda
// closing over their platform socket handle so this file stays
// socket-API-agnostic.
bool ReadHttpRequestHeaders(const std::function<int(char*, int)>& recvOnce, std::string& req);

#endif // HTTP_COMMON_H