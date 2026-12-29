#ifndef WEB_CONTENT_H
#define WEB_CONTENT_H

#include <string>
#include <vector>

struct WebContentRow {
    std::wstring title;
    std::wstring category;
    std::string href;
    std::string duration;
};

namespace WebContent {
std::string RenderBrowsePage(const std::wstring& title, const std::string& backHref,
                             const std::vector<WebContentRow>& rows, long long lastScanMs);
std::string RenderPlayerPage(const std::wstring& title, const std::string& backHref,
                             const std::string& mediaUrl, const std::wstring& mimeType,
                             const std::string& previousUrl, const std::string& nextUrl);
}

#endif
