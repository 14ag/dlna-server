#include "contentdirectory.h"
#include "config.h"
#include "dlna_utils.h"
#include "version.h"
#include "log.h"
#include "netutils.h"
#include "network_sources.h"
#include "server.h"
#include "browse_page_cap.h"
#include "http_common.h"
#include <algorithm>
#include <atomic>
#include <sstream>
#include <vector>
#include <cwctype>

namespace {
std::atomic<long> g_searchRecomputeCount{0};

size_t FindXmlTagEnd(const std::string& xml, size_t openAt) {
    char quote = '\0';
    for (size_t i = openAt + 1; i < xml.size(); ++i) {
        const char ch = xml[i];
        if (quote != '\0') {
            if (ch == quote) quote = '\0';
            continue;
        }
        if (ch == '"' || ch == '\'') {
            quote = ch;
            continue;
        }
        if (ch == '>') return i;
    }
    return std::string::npos;
}

std::string LocalXmlName(std::string name) {
    const size_t colon = name.find(':');
    if (colon != std::string::npos) name = name.substr(colon + 1);
    return name;
}

bool IsSoapWrapperTag(const std::string& localName) {
    return localName == "Envelope" || localName == "Body";
}

std::string ExtractSoapActionName(const std::string& xml, bool& malformed) {
    malformed = false;
    size_t pos = 0;
    while (pos < xml.size()) {
        const size_t openAt = xml.find('<', pos);
        if (openAt == std::string::npos) return {};

        if (xml.compare(openAt, 4, "<!--") == 0) {
            const size_t end = xml.find("-->", openAt + 4);
            if (end == std::string::npos) {
                malformed = true;
                return {};
            }
            pos = end + 3;
            continue;
        }
        if (xml.compare(openAt, 9, "<![CDATA[") == 0) {
            const size_t end = xml.find("]]>", openAt + 9);
            if (end == std::string::npos) {
                malformed = true;
                return {};
            }
            pos = end + 3;
            continue;
        }

        const size_t closeAt = FindXmlTagEnd(xml, openAt);
        if (closeAt == std::string::npos) {
            malformed = true;
            return {};
        }

        std::string tag = TrimAscii(xml.substr(openAt + 1, closeAt - openAt - 1));
        pos = closeAt + 1;
        if (tag.empty()) {
            malformed = true;
            return {};
        }
        if (tag[0] == '/' || tag[0] == '?' || tag[0] == '!') {
            continue;
        }
        const size_t nameEnd = tag.find_first_of(" \t\r\n/");
        std::string localName = LocalXmlName(nameEnd == std::string::npos ? tag : tag.substr(0, nameEnd));
        if (localName.empty()) {
            malformed = true;
            return {};
        }
        if (!IsSoapWrapperTag(localName)) {
            return localName;
        }
    }
    return {};
}

bool FindStartTagWithAttributes(const std::string& req, const char* tag, size_t from, size_t& tagStart, size_t& valueStart) {
    size_t pos = from;
    while (pos < req.size()) {
        tagStart = req.find('<', pos);
        if (tagStart == std::string::npos) return false;
        const size_t tagEnd = FindXmlTagEnd(req, tagStart);
        if (tagEnd == std::string::npos) return false;
        std::string body = TrimAscii(req.substr(tagStart + 1, tagEnd - tagStart - 1));
        pos = tagEnd + 1;
        if (body.empty() || body[0] == '/' || body[0] == '!' || body[0] == '?') continue;
        const size_t nameEnd = body.find_first_of(" \t\r\n/");
        const std::string name = LocalXmlName(nameEnd == std::string::npos ? body : body.substr(0, nameEnd));
        if (name == tag) {
            if (!body.empty() && body.back() == '/') return false;
            valueStart = tagEnd + 1;
            return true;
        }
    }
    return false;
}

bool ExtractTagValue(const std::string& req, const char* tag, std::string& value) {
    size_t tagStart = 0;
    size_t valueStart = 0;
    if (!FindStartTagWithAttributes(req, tag, 0, tagStart, valueStart)) return false;

    size_t pos = valueStart;
    while (pos < req.size()) {
        const size_t closeStart = req.find("</", pos);
        if (closeStart == std::string::npos) return false;
        const size_t closeEnd = FindXmlTagEnd(req, closeStart);
        if (closeEnd == std::string::npos) return false;
        std::string body = TrimAscii(req.substr(closeStart + 2, closeEnd - closeStart - 2));
        const size_t nameEnd = body.find_first_of(" \t\r\n");
        const std::string name = LocalXmlName(nameEnd == std::string::npos ? body : body.substr(0, nameEnd));
        if (name == tag) {
            value = req.substr(valueStart, closeStart - valueStart);
            return true;
        }
        pos = closeEnd + 1;
    }
    return false;
}

std::unordered_map<std::string, std::string> ParseSoapTags(const std::string& req) {
    std::unordered_map<std::string, std::string> tags;
    size_t pos = 0;
    while (pos < req.size()) {
        const size_t closeStart = req.find("</", pos);
        if (closeStart == std::string::npos) break;
        const size_t closeEnd = FindXmlTagEnd(req, closeStart);
        if (closeEnd == std::string::npos) break;
        std::string body = TrimAscii(req.substr(closeStart + 2, closeEnd - closeStart - 2));
        const size_t nameEnd = body.find_first_of(" \t\r\n");
        const std::string name = LocalXmlName(nameEnd == std::string::npos ? body : body.substr(0, nameEnd));
        const std::string openTag = "<" + name;
        const size_t openStart = req.rfind(openTag, closeStart);
        if (openStart != std::string::npos) {
            const size_t valueStart = req.find('>', openStart);
            if (valueStart != std::string::npos && valueStart < closeStart) {
                tags[name] = req.substr(valueStart + 1, closeStart - valueStart - 1);
            }
        }
        pos = closeEnd + 1;
    }
    return tags;
}

std::string SoapEnvelope(const std::string& body) {
    return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
           "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">\n"
           "  <s:Body>\n" + body + "\n  </s:Body>\n</s:Envelope>";
}

std::string SoapFault(int code, const std::string& message) {
    std::stringstream ss;
    ss << "<s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring>"
       << "<detail><UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\">"
       << "<errorCode>" << code << "</errorCode>"
       << "<errorDescription>" << XMLEscapeUtf8(message) << "</errorDescription>"
       << "</UPnPError></detail></s:Fault>";
    return SoapEnvelope(ss.str());
}

bool IsTitleSort(const std::string& criteria) {
    return ToLowerAscii(criteria).find("dc:title") != std::string::npos;
}

bool IsClassSort(const std::string& criteria) {
    return ToLowerAscii(criteria).find("upnp:class") != std::string::npos;
}

bool IsDescendingSort(const std::string& criteria) {
    return TrimAscii(criteria).rfind("-", 0) == 0;
}

std::string EscapeWide(const std::wstring& value) {
    return XMLEscapeUtf8(WideToUtf8(value));
}

bool ShouldProxyRemoteUrl(const std::wstring& url) {
    std::string text = WideToUtf8(url);
    size_t schemeEnd = text.find("://");
    if (schemeEnd == std::string::npos) return true;
    std::string scheme = text.substr(0, schemeEnd);
    if (scheme != "http" && scheme != "https") return true;
    size_t authorityStart = schemeEnd + 3;
    size_t authorityEnd = text.find_first_of("?/#", authorityStart);
    size_t at = text.find('@', authorityStart);
    if (at != std::string::npos && (authorityEnd == std::string::npos || at < authorityEnd)) {
        return true;
    }
    return false;
}

std::string ItemProtocolInfo(const MediaItem& item) {
    // HLS manifests must not go through kFormats (which excludes .m3u8 intentionally).
    // Emit OP=01 (time-seek available) and CI=0 matching the android proxy pattern
    // from j.java contentFeatures.dlna.org header. OP=00 (no seek) causes strict
    // DLNA renderers to reject the <res> element and show the item as empty.
    if (item.mimeType == L"video/mpegurl") {
        return BuildHlsProtocolInfo();
    }
    return BuildProtocolInfoForExtension(SourceExtension(item.path), item.mimeType, item.sizeBytes > 0);
}

void SortItems(std::vector<MediaItem>& items, const std::string& sortCriteria) {
    if (IsTitleSort(sortCriteria) || IsClassSort(sortCriteria) || (sortCriteria.empty() && AppConfig.IsSortByTitleEnabled())) {
        const bool desc = IsDescendingSort(sortCriteria);
        const bool classSort = IsClassSort(sortCriteria);
        std::sort(items.begin(), items.end(), [desc, classSort](const MediaItem& a, const MediaItem& b) {
            const std::wstring& left = classSort ? a.upnpClass : a.title;
            const std::wstring& right = classSort ? b.upnpClass : b.title;
            if (left == right) return NaturalLessWide(a.title, b.title);
            bool less = NaturalLessWide(left, right);
            return desc ? !less : less;
        });
    }
}

bool ContainsNoCase(const std::wstring& haystack, const std::wstring& loweredNeedle) {
    if (loweredNeedle.empty()) return true;
    return std::search(haystack.begin(), haystack.end(),
                       loweredNeedle.begin(), loweredNeedle.end(),
                       [](wchar_t a, wchar_t b) {
                           return std::towlower(a) == std::towlower(b);
                       }) != haystack.end();
}

bool StartsWithNoCase(const std::wstring& value, const std::wstring& loweredPrefix) {
    if (value.size() < loweredPrefix.size()) return false;
    return ContainsNoCase(value.substr(0, loweredPrefix.size()), loweredPrefix);
}

std::string ExtractQuotedCriteriaValue(const std::string& criteria) {
    size_t first = criteria.find('"');
    size_t last = criteria.rfind('"');
    if (first == std::string::npos || last == first) {
        first = criteria.find('\'');
        last = criteria.rfind('\'');
    }
    if (first == std::string::npos || last == first) return {};
    return criteria.substr(first + 1, last - first - 1);
}

// Supports exactly one of: dc:title contains "...", upnp:class derivedfrom
// "...", or upnp:class = "...". Per the ContentDirectory:1 spec's Search
// Criteria String Syntax (Appendix B), a SearchCriteria string may combine
// multiple property expressions with "and"/"or" -- that combined form is
// NOT parsed here and falls through to the final return false below,
// meaning a combined-criteria Search silently returns zero matches instead
// of a partial or best-effort match. This is a known, accepted limitation:
// the DLNA renderers this project targets in practice send single-clause
// criteria almost exclusively (title-contains or class-derivedFrom), and
// implementing a real boolean-expression parser for the full grammar is a
// larger scope than this function's current callers need. If a renderer
// in the wild is observed sending combined criteria and getting an
// unexpectedly empty result, that is this code path -- start here.
bool MatchesSearchCriteria(const MediaItem& item, const std::string& criteria) {
    const std::string normalized = ToLowerAscii(TrimAscii(criteria));
    if (normalized.empty() || normalized == "*" || normalized == "true") return true;
    if (normalized.find("dc:title") != std::string::npos && normalized.find("contains") != std::string::npos) {
        std::string needle = ExtractQuotedCriteriaValue(criteria);
        if (needle.empty()) return true;
        const std::wstring loweredNeedle = ToLowerWide(Utf8ToWide(needle));
        return ContainsNoCase(item.title, loweredNeedle);
    }
    if (normalized.find("upnp:class") != std::string::npos && normalized.find("derivedfrom") != std::string::npos) {
        std::string value = ExtractQuotedCriteriaValue(criteria);
        if (value.empty()) return true;
        const std::wstring loweredValue = ToLowerWide(Utf8ToWide(value));
        return StartsWithNoCase(item.upnpClass, loweredValue);
    }
    const bool classEquals = normalized.find("upnp:class =") != std::string::npos ||
                             normalized.find("upnp:class=") != std::string::npos;
    if (classEquals) {
        std::string value = ExtractQuotedCriteriaValue(criteria);
        return value.empty() ? true : ToLowerWide(item.upnpClass) == ToLowerWide(Utf8ToWide(value));
    }
    return false;
}

bool ApplyDidlFilter(const std::string& filter, const char* field) {
    const std::string normalized = ToLowerAscii(TrimAscii(filter));
    if (normalized.empty() || normalized == "*") return true;
    return normalized.find(ToLowerAscii(field)) != std::string::npos;
}

std::string BuildDIDL(const std::vector<MediaItem>& items, int startingIndex, int requestedCount, const std::string& hostUrl, const std::string& filter, int& returnCount) {
    returnCount = 0;
    const int safeStart = (std::max)(0, startingIndex);
    const int available = safeStart >= static_cast<int>(items.size()) ? 0 : static_cast<int>(items.size()) - safeStart;
    const int requested = ClampBrowseRequestedCount(requestedCount, available);
    const auto childCounts = AppMedia.GetChildCounts(items, static_cast<size_t>(safeStart), static_cast<size_t>(requested));
    const bool proxyStreams = AppConfig.IsProxyStreamsEnabled();
    const bool includeTitle = ApplyDidlFilter(filter, "dc:title");
    const bool includeClass = ApplyDidlFilter(filter, "upnp:class");
    const bool includeAlbumArt = ApplyDidlFilter(filter, "upnp:albumArtURI");
    const bool includeResource = ApplyDidlFilter(filter, "res");
    const bool includeDate = ApplyDidlFilter(filter, "dc:date");
    std::string didl;
    didl.reserve(256 + (static_cast<size_t>((std::max)(0, requested)) * 512));
    didl.append("<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\" xmlns:dlna=\"urn:schemas-dlna-org:metadata-1-0/\" xmlns:sec=\"http://www.sec.co.kr/dlna\" xmlns:pv=\"http://www.pv.com/pvns/\">");
    std::ostringstream entry;
    for (int i = safeStart; i < static_cast<int>(items.size()) && returnCount < requested; ++i) {
        const auto& it = items[i];
        if (it.id == -1) continue;
        entry.str(std::string());
        entry.clear();
        if (it.isFolder) {
            auto countIt = childCounts.find(it.id);
            int childCount = countIt == childCounts.end() ? 0 : countIt->second;
            entry << "<container id=\"" << it.id << "\" parentID=\"" << it.parentId << "\" childCount=\"" << childCount << "\" restricted=\"1\">"
                  << (includeTitle ? ("<dc:title>" + EscapeWide(it.title) + "</dc:title>") : std::string())
                  << (includeClass ? ("<upnp:class>" + EscapeWide(it.upnpClass) + "</upnp:class>") : std::string())
                  << "</container>";
            didl += entry.str();
        } else {
            const bool hasKnownSize = it.sizeBytes > 0;
            const std::string subtitleUrl = it.subtitlePath.empty() ? std::string() : BuildSubtitleUrl(hostUrl, it.id);
            const std::wstring subtitleExt = it.subtitlePath.empty() ? std::wstring() : SourceExtension(it.subtitlePath);
            entry << "<item id=\"" << it.id << "\" parentID=\"" << it.parentId << "\" restricted=\"1\"";
            if (!it.dcDate.empty() && it.rawDateMs > 0) {
                entry << " rawDate=\"" << it.rawDateMs << "\"";
            }
            entry << ">"
                  << (includeTitle ? ("<dc:title>" + EscapeWide(it.title) + "</dc:title>") : std::string())
                  << (includeClass ? ("<upnp:class>" + EscapeWide(it.upnpClass) + "</upnp:class>") : std::string());
            if (includeDate && !it.dcDate.empty()) {
                entry << "<dc:date>" << it.dcDate << "</dc:date>";
            }
            if (includeAlbumArt && !it.albumArtPath.empty()) {
                entry << "<upnp:albumArtURI dlna:profileID=\"JPEG_TN\">http://" << hostUrl << "/albumart/" << it.id << "</upnp:albumArtURI>";
            }
            if (includeResource) {
                entry << "<res protocolInfo=\"" << ItemProtocolInfo(it) << "\"";
                if (hasKnownSize) {
                    entry << " size=\"" << it.sizeBytes << "\"";
                }
                if (subtitleExt == L".srt") {
                    entry << " pv:subtitleFileType=\"SRT\" pv:subtitleFileUri=\"" << XMLEscapeUtf8(subtitleUrl) << "\"";
                }
                 const bool exposeRemoteDirect = IsRemoteMediaUrl(it.path) && !proxyStreams && !ShouldProxyRemoteUrl(it.path);
                 entry << ">" << (exposeRemoteDirect ? XMLEscapeUtf8(WideToUtf8(it.path)) : ("http://" + hostUrl + "/media/" + std::to_string(it.id) + BuildMediaResourceUrlExtensionSuffix(it.path))) << "</res>";
            }
            if (!subtitleUrl.empty()) {
                std::string subMime = SubtitleMimeForExtension(subtitleExt);
                subMime = subMime.substr(0, subMime.find(';'));
                std::string subType = WideToUtf8(subtitleExt);
                if (!subType.empty() && subType.front() == '.') subType.erase(0, 1);
                const std::string escapedUrl = XMLEscapeUtf8(subtitleUrl);
                if (includeResource) {
                    entry << "<res protocolInfo=\"http-get:*:" << subMime << ":*\">" << escapedUrl << "</res>";
                }
                entry << "<sec:CaptionInfoEx sec:type=\"" << subType << "\">" << escapedUrl << "</sec:CaptionInfoEx>";
            }
            entry << "</item>";
            didl += entry.str();
        }
        returnCount++;
    }
    didl += "</DIDL-Lite>";
    return didl;
}

std::string BrowseSearchResponse(const std::string& actionName, const std::vector<MediaItem>& items, int startingIndex, int requestedCount, const std::string& hostUrl, const std::string& filter, int totalMatches) {
    int returnCount = 0;
    std::string didl = BuildDIDL(items, startingIndex, requestedCount, hostUrl, filter, returnCount);
    std::stringstream ss;
    ss << "    <u:" << actionName << "Response xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:1\">\n"
       << "      <Result>" << XMLEscapeUtf8(didl) << "</Result>\n"
       << "      <NumberReturned>" << returnCount << "</NumberReturned>\n"
       << "      <TotalMatches>" << totalMatches << "</TotalMatches>\n"
       << "      <UpdateID>" << AppMedia.GetSystemUpdateID() << "</UpdateID>\n"
       << "    </u:" << actionName << "Response>";
    return SoapEnvelope(ss.str());
}
}

namespace {
// every url on the page is relative so it works from any host name including loopback
const char* const kWebPageStyle =
    "body{font-family:sans-serif;margin:2em;background:#111;color:#eee}"
    "a{color:#8cf;text-decoration:none;display:block;padding:.6em .8em}"
    "a:focus,a:hover{outline:3px solid #fc0;background:#222}"
    "a.dir::before{content:\"\\25B8\";margin-right:.5em}"
    "video,audio{width:100%;max-height:80vh}img{max-width:100%}";

// up and down move focus between links for keyboard and tv remote
// keyCode is the fallback for old tv browsers
const char* const kWebPageKeys =
    "<script>document.addEventListener('keydown',function(e){"
    "var d=e.key==='ArrowDown'||e.keyCode===40;var u=e.key==='ArrowUp'||e.keyCode===38;"
    "if(!d&&!u)return;"
    "var l=[].slice.call(document.querySelectorAll('a'));"
    "var i=l.indexOf(document.activeElement);"
    "var n=l[d?Math.min(i+1,l.length-1):Math.max(i-1,0)];"
    "if(n){n.focus();e.preventDefault();}});"
    "var f=document.querySelector('a');if(f)f.focus();</script></body></html>";

std::string WebPageHead(const std::wstring& title) {
    return "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
           "<title>" + EscapeWide(title) + "</title><style>" + kWebPageStyle + "</style></head><body>";
}

std::string BrowseLink(int containerId) {
    return containerId == 0 ? std::string("/browse") : "/browse/" + std::to_string(containerId);
}
}

int ContentDirectory::HandleWebRoute(const std::string& path, std::string& body, std::string& location) {
    if (path == "/") {
        // older config files saved presentation url as slash
        location = "/browse";
        return 302;
    }
    int id = 0;
    const bool isBrowse = path == "/browse" || (path.rfind("/browse/", 0) == 0 && TryParseIntStrict(path.substr(8), id));
    const bool isPlay = path.rfind("/play/", 0) == 0 && TryParseIntStrict(path.substr(6), id);
    if (!isBrowse && !isPlay) return 0;

    const MediaItem item = AppMedia.GetItem(id);
    std::vector<MediaItem> children;
    const bool found = item.id != -1 &&
        (isPlay ? !item.isFolder
                : AppMedia.TryGetChildren(id, children) == MediaSources::GetChildrenResult::Success);
    if (!found) {
        body = WebPageHead(L"Not found") + "<h1>Not found</h1><a href=\"/browse\">Home</a></body></html>";
        return 404;
    }

    if (isPlay) {
        const std::string src = XMLEscapeUtf8("/media/" + std::to_string(item.id) + BuildMediaResourceUrlExtensionSuffix(item.path));
        body = WebPageHead(item.title) + "<a href=\"" + BrowseLink(item.parentId) + "\">Back</a><h1>" + EscapeWide(item.title) + "</h1>";
        if (item.mimeType.rfind(L"image/", 0) == 0) {
            body += "<img src=\"" + src + "\">";
        } else {
            const std::string tag = item.mimeType.rfind(L"audio/", 0) == 0 ? "audio" : "video";
            body += "<" + tag + " src=\"" + src + "\" controls autoplay playsinline></" + tag + ">";
        }
        body += "</body></html>";
        return 200;
    }

    std::stable_partition(children.begin(), children.end(), [](const MediaItem& child) { return child.isFolder; });
    const std::wstring title = id == 0 ? AppConfig.GetDeviceDescriptionConfig().serverName : item.title;
    body = WebPageHead(title) + "<h1>" + EscapeWide(title) + "</h1>";
    if (id != 0) body += "<a href=\"" + BrowseLink(item.parentId) + "\">..</a>";
    if (children.empty()) body += "<p>No media yet</p>";
    for (const auto& child : children) {
        body += child.isFolder
            ? "<a class=\"dir\" href=\"" + BrowseLink(child.id) + "\">"
            : "<a href=\"/play/" + std::to_string(child.id) + "\">";
        body += EscapeWide(child.title) + "</a>";
    }
    body += kWebPageKeys;
    return 200;
}

ContentDirectory& ContentDirectory::Get() {
    static ContentDirectory instance;
    return instance;
}

std::string ContentDirectory::GetDeviceDescriptionXML(const std::string& hostUrl) {
    const DeviceDescriptionConfig cfg = AppConfig.GetDeviceDescriptionConfig();
    std::string deviceUUID = XMLEscapeUtf8(WideToUtf8(cfg.deviceUUID));
    std::string serverName = XMLEscapeUtf8(WideToUtf8(cfg.serverName));
    std::string manufacturer = XMLEscapeUtf8(WideToUtf8(cfg.deviceManufacturer));
    std::string modelName = XMLEscapeUtf8(WideToUtf8(cfg.deviceModelName));
    const std::string presentationPath = WideToUtf8(cfg.presentationUrl);
    const std::string presentationUrl = XMLEscapeUtf8(presentationPath.rfind("http", 0) == 0 ? presentationPath : "http://" + hostUrl + presentationPath);
    std::stringstream ss;
    ss << "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
       << "<root xmlns=\"urn:schemas-upnp-org:device-1-0\" xmlns:dlna=\"urn:schemas-dlna-org:device-1-0\">\n"
       << "  <URLBase>http://" << hostUrl << "</URLBase>\n";
    ss << "  <device>\n"
       << "    <specVersion><major>1</major><minor>0</minor></specVersion>\n"
       << "    <deviceType>urn:schemas-upnp-org:device:MediaServer:1</deviceType>\n"
       << "    <friendlyName>" << serverName << "</friendlyName>\n"
       << "    <manufacturer>" << manufacturer << "</manufacturer>\n"
       << "    <modelName>" << modelName << "</modelName>\n"
       << "    <modelNumber>" DLNA_SERVER_VERSION_STRING "</modelNumber>\n"
       << "    <modelURL>https://github.com/14ag/dlna-server</modelURL>\n"
       << "    <manufacturerURL>https://github.com/14ag/dlna-server</manufacturerURL>\n"
       << "    <serialNumber>12345</serialNumber>\n"
       << "    <UPC></UPC>\n"
       << "    <UDN>uuid:" << deviceUUID << "</UDN>\n"
       << "    <dlna:X_DLNADOC xmlns:dlna=\"urn:schemas-dlna-org:device-1-0\">DMS-1.50</dlna:X_DLNADOC>\n"
       << "    <presentationURL>" << presentationUrl << "</presentationURL>\n"
       << "    <iconList>\n"
       << "      <icon><mimetype>image/png</mimetype><width>48</width><height>48</height><depth>24</depth><url>/icons/server_icon_48.png</url></icon>\n"
       << "      <icon><mimetype>image/png</mimetype><width>120</width><height>120</height><depth>24</depth><url>/icons/server_icon_120.png</url></icon>\n"
       << "      <icon><mimetype>image/png</mimetype><width>256</width><height>256</height><depth>24</depth><url>/icons/server_icon_256.png</url></icon>\n"
       << "    </iconList>\n"
       << "    <serviceList>\n"
       << "      <service>\n"
       << "        <serviceType>urn:schemas-upnp-org:service:ContentDirectory:1</serviceType>\n"
       << "        <serviceId>urn:upnp-org:serviceId:ContentDirectory</serviceId>\n"
       << "        <SCPDURL>/ContentDirectory.xml</SCPDURL>\n"
       << "        <controlURL>/upnp/control/content_directory</controlURL>\n"
       << "        <eventSubURL>/upnp/event/content_directory</eventSubURL>\n"
       << "      </service>\n"
       << "      <service>\n"
       << "        <serviceType>urn:schemas-upnp-org:service:ConnectionManager:1</serviceType>\n"
       << "        <serviceId>urn:upnp-org:serviceId:ConnectionManager</serviceId>\n"
       << "        <SCPDURL>/ConnectionManager.xml</SCPDURL>\n"
       << "        <controlURL>/upnp/control/connection_manager</controlURL>\n"
       << "        <eventSubURL>/upnp/event/connection_manager</eventSubURL>\n"
       << "      </service>\n"
       << "    </serviceList>\n"
       << "  </device>\n"
       << "</root>";
    return ss.str();
}

std::string ContentDirectory::GetContentDirectoryXML() {
    return "<?xml version=\"1.0\"?>\n"
           "<scpd xmlns=\"urn:schemas-upnp-org:service-1-0\">\n"
           "<specVersion><major>1</major><minor>0</minor></specVersion>\n"
           "<actionList>\n"
           "<action><name>GetSystemUpdateID</name><argumentList><argument><name>Id</name><direction>out</direction><relatedStateVariable>SystemUpdateID</relatedStateVariable></argument></argumentList></action>\n"
           "<action><name>GetSearchCapabilities</name><argumentList><argument><name>SearchCaps</name><direction>out</direction><relatedStateVariable>SearchCapabilities</relatedStateVariable></argument></argumentList></action>\n"
           "<action><name>GetSortCapabilities</name><argumentList><argument><name>SortCaps</name><direction>out</direction><relatedStateVariable>SortCapabilities</relatedStateVariable></argument></argumentList></action>\n"
           "<action><name>Search</name><argumentList>\n"
           "<argument><name>ContainerID</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_ObjectID</relatedStateVariable></argument>\n"
           "<argument><name>SearchCriteria</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_SearchCriteria</relatedStateVariable></argument>\n"
           "<argument><name>Filter</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_Filter</relatedStateVariable></argument>\n"
           "<argument><name>StartingIndex</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_Index</relatedStateVariable></argument>\n"
           "<argument><name>RequestedCount</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_Count</relatedStateVariable></argument>\n"
           "<argument><name>SortCriteria</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_SortCriteria</relatedStateVariable></argument>\n"
           "<argument><name>Result</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_Result</relatedStateVariable></argument>\n"
           "<argument><name>NumberReturned</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_Count</relatedStateVariable></argument>\n"
           "<argument><name>TotalMatches</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_Count</relatedStateVariable></argument>\n"
           "<argument><name>UpdateID</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_UpdateID</relatedStateVariable></argument>\n"
           "</argumentList></action>\n"
           "<action><name>Browse</name><argumentList>\n"
           "<argument><name>ObjectID</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_ObjectID</relatedStateVariable></argument>\n"
           "<argument><name>BrowseFlag</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_BrowseFlag</relatedStateVariable></argument>\n"
           "<argument><name>Filter</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_Filter</relatedStateVariable></argument>\n"
           "<argument><name>StartingIndex</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_Index</relatedStateVariable></argument>\n"
           "<argument><name>RequestedCount</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_Count</relatedStateVariable></argument>\n"
           "<argument><name>SortCriteria</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_SortCriteria</relatedStateVariable></argument>\n"
           "<argument><name>Result</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_Result</relatedStateVariable></argument>\n"
           "<argument><name>NumberReturned</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_Count</relatedStateVariable></argument>\n"
           "<argument><name>TotalMatches</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_Count</relatedStateVariable></argument>\n"
           "<argument><name>UpdateID</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_UpdateID</relatedStateVariable></argument>\n"
           "</argumentList></action>\n"
           "</actionList>\n"
           "<serviceStateTable>\n"
           "<stateVariable sendEvents=\"yes\"><name>SystemUpdateID</name><dataType>ui4</dataType></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>SearchCapabilities</name><dataType>string</dataType></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>SortCapabilities</name><dataType>string</dataType></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>A_ARG_TYPE_ObjectID</name><dataType>string</dataType></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>A_ARG_TYPE_BrowseFlag</name><dataType>string</dataType><allowedValueList><allowedValue>BrowseMetadata</allowedValue><allowedValue>BrowseDirectChildren</allowedValue></allowedValueList></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>A_ARG_TYPE_Filter</name><dataType>string</dataType></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>A_ARG_TYPE_SortCriteria</name><dataType>string</dataType></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>A_ARG_TYPE_SearchCriteria</name><dataType>string</dataType></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>A_ARG_TYPE_Index</name><dataType>ui4</dataType></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>A_ARG_TYPE_Count</name><dataType>ui4</dataType></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>A_ARG_TYPE_UpdateID</name><dataType>ui4</dataType></stateVariable>\n"
           "<stateVariable sendEvents=\"no\"><name>A_ARG_TYPE_Result</name><dataType>string</dataType></stateVariable>\n"
           "</serviceStateTable>\n</scpd>";
}

std::string ContentDirectory::GetConnectionManagerXML() {
    return R"xml(<?xml version="1.0"?>
<scpd xmlns="urn:schemas-upnp-org:service-1-0">
  <specVersion><major>1</major><minor>0</minor></specVersion>
  <actionList>
    <action>
      <name>GetProtocolInfo</name>
      <argumentList>
        <argument><name>Source</name><direction>out</direction><relatedStateVariable>SourceProtocolInfo</relatedStateVariable></argument>
        <argument><name>Sink</name><direction>out</direction><relatedStateVariable>SinkProtocolInfo</relatedStateVariable></argument>
      </argumentList>
    </action>
    <action>
      <name>GetCurrentConnectionIDs</name>
      <argumentList>
        <argument><name>ConnectionIDs</name><direction>out</direction><relatedStateVariable>CurrentConnectionIDs</relatedStateVariable></argument>
      </argumentList>
    </action>
    <action>
      <name>GetCurrentConnectionInfo</name>
      <argumentList>
        <argument><name>ConnectionID</name><direction>in</direction><relatedStateVariable>A_ARG_TYPE_ConnectionID</relatedStateVariable></argument>
        <argument><name>RcsID</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_RcsID</relatedStateVariable></argument>
        <argument><name>AVTransportID</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_AVTransportID</relatedStateVariable></argument>
        <argument><name>ProtocolInfo</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_ProtocolInfo</relatedStateVariable></argument>
        <argument><name>PeerConnectionManager</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_ConnectionManager</relatedStateVariable></argument>
        <argument><name>PeerConnectionID</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_ConnectionID</relatedStateVariable></argument>
        <argument><name>Direction</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_Direction</relatedStateVariable></argument>
        <argument><name>Status</name><direction>out</direction><relatedStateVariable>A_ARG_TYPE_ConnectionStatus</relatedStateVariable></argument>
      </argumentList>
    </action>
  </actionList>
  <serviceStateTable>
    <stateVariable sendEvents="yes"><name>SourceProtocolInfo</name><dataType>string</dataType></stateVariable>
    <stateVariable sendEvents="yes"><name>SinkProtocolInfo</name><dataType>string</dataType></stateVariable>
    <stateVariable sendEvents="yes"><name>CurrentConnectionIDs</name><dataType>string</dataType></stateVariable>
    <stateVariable sendEvents="no">
      <name>A_ARG_TYPE_ConnectionStatus</name>
      <dataType>string</dataType>
      <allowedValueList>
        <allowedValue>OK</allowedValue>
        <allowedValue>ContentFormatMismatch</allowedValue>
        <allowedValue>InsufficientBandwidth</allowedValue>
        <allowedValue>UnreliableChannel</allowedValue>
        <allowedValue>Unknown</allowedValue>
      </allowedValueList>
    </stateVariable>
    <stateVariable sendEvents="no"><name>A_ARG_TYPE_ConnectionManager</name><dataType>string</dataType></stateVariable>
    <stateVariable sendEvents="no">
      <name>A_ARG_TYPE_Direction</name>
      <dataType>string</dataType>
      <allowedValueList>
        <allowedValue>Input</allowedValue>
        <allowedValue>Output</allowedValue>
      </allowedValueList>
    </stateVariable>
    <stateVariable sendEvents="no"><name>A_ARG_TYPE_ProtocolInfo</name><dataType>string</dataType></stateVariable>
    <stateVariable sendEvents="no"><name>A_ARG_TYPE_ConnectionID</name><dataType>i4</dataType></stateVariable>
    <stateVariable sendEvents="no"><name>A_ARG_TYPE_AVTransportID</name><dataType>i4</dataType></stateVariable>
    <stateVariable sendEvents="no"><name>A_ARG_TYPE_RcsID</name><dataType>i4</dataType></stateVariable>
  </serviceStateTable>
</scpd>)xml";
}

std::string ContentDirectory::HandleConnectionManagerControl(const std::string& req) {
    bool malformed = false;
    const std::string action = ExtractSoapActionName(req, malformed);
    if (malformed) {
        return SoapFault(400, "Bad Request");
    }

    if (action == "GetProtocolInfo") {
        std::stringstream ss;
        ss << "    <u:GetProtocolInfoResponse xmlns:u=\"urn:schemas-upnp-org:service:ConnectionManager:1\">"
           << "<Source>" << XMLEscapeUtf8(BuildSourceProtocolInfoList()) << "</Source>"
           << "<Sink></Sink>"
           << "</u:GetProtocolInfoResponse>";
        return SoapEnvelope(ss.str());
    }

    if (action == "GetCurrentConnectionIDs") {
        return SoapEnvelope("    <u:GetCurrentConnectionIDsResponse xmlns:u=\"urn:schemas-upnp-org:service:ConnectionManager:1\"><ConnectionIDs>0</ConnectionIDs></u:GetCurrentConnectionIDsResponse>");
    }

    if (action == "GetCurrentConnectionInfo") {
        std::string idText;
        if (!ExtractTagValue(req, "ConnectionID", idText)) {
            return SoapFault(402, "Invalid Args");
        }
        int connectionId = 0;
        if (!TryParseIntStrict(idText, connectionId) || connectionId != 0) {
            return SoapFault(706, "No such connection");
        }
        std::stringstream ss;
        ss << "    <u:GetCurrentConnectionInfoResponse xmlns:u=\"urn:schemas-upnp-org:service:ConnectionManager:1\">"
           << "<RcsID>-1</RcsID><AVTransportID>-1</AVTransportID><ProtocolInfo></ProtocolInfo>"
           << "<PeerConnectionManager></PeerConnectionManager><PeerConnectionID>-1</PeerConnectionID>"
           << "<Direction>Output</Direction><Status>OK</Status>"
           << "</u:GetCurrentConnectionInfoResponse>";
        return SoapEnvelope(ss.str());
    }

    return SoapFault(401, "Invalid Action");
}

long ContentDirectory::GetSearchRecomputeCountForTest() {
    return g_searchRecomputeCount.load(std::memory_order_relaxed);
}

void ContentDirectory::ClearSearchCache() {
    std::lock_guard<std::mutex> lock(m_searchCacheMutex);
    m_searchCacheByContainer.clear();
    m_searchCacheTotalItems = 0;
}

long ContentDirectory::GetSearchCacheTotalItemsForTest() {
    std::lock_guard<std::mutex> lock(m_searchCacheMutex);
    return static_cast<long>(m_searchCacheTotalItems);
}

long ContentDirectory::GetSearchCacheSizeForTest() {
    std::lock_guard<std::mutex> lock(m_searchCacheMutex);
    return static_cast<long>(m_searchCacheByContainer.size());
}

std::string ContentDirectory::HandleContentDirectoryControl(const std::string& req, const std::string& hostUrl) {
    bool malformed = false;
    const std::string action = ExtractSoapActionName(req, malformed);
    if (malformed) {
        return SoapFault(400, "Bad Request");
    }

    if (action == "GetSystemUpdateID") {
        std::stringstream ss;
        ss << "    <u:GetSystemUpdateIDResponse xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:1\">\n"
           << "      <Id>" << AppMedia.GetSystemUpdateID() << "</Id>\n"
           << "    </u:GetSystemUpdateIDResponse>";
       return SoapEnvelope(ss.str());
    }

    if (action == "GetSearchCapabilities") {
        return SoapEnvelope("    <u:GetSearchCapabilitiesResponse xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:1\"><SearchCaps>dc:title,upnp:class</SearchCaps></u:GetSearchCapabilitiesResponse>");
    }

    if (action == "GetSortCapabilities") {
        return SoapEnvelope("    <u:GetSortCapabilitiesResponse xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:1\"><SortCaps>dc:title,upnp:class</SortCaps></u:GetSortCapabilitiesResponse>");
    }

    if (action == "Search") {
        if (!DLNAServer.IsInitialScanComplete()) {
            // No content index exists yet at all (Start() has not reached
            // ResetForRescan()). This is the only case 710 should represent --
            // an in-progress-but-partially-populated index is a valid Browse
            // target, not an error (see remediation workflow S1).
            return SoapFault(710, "Content directory not yet initialized");
        }
        const auto tags = ParseSoapTags(req);
        static const std::string emptyStr;
        const std::string& containerIdStr = tags.count("ContainerID") ? tags.at("ContainerID") : emptyStr;
        const std::string& searchCriteria = tags.count("SearchCriteria") ? tags.at("SearchCriteria") : emptyStr;
        const std::string& filter = tags.count("Filter") ? tags.at("Filter") : emptyStr;
        const std::string& startingIndexStr = tags.count("StartingIndex") ? tags.at("StartingIndex") : emptyStr;
        const std::string& requestedCountStr = tags.count("RequestedCount") ? tags.at("RequestedCount") : emptyStr;
        if (containerIdStr.empty() || startingIndexStr.empty() || requestedCountStr.empty() || tags.count("SearchCriteria") == 0) {
            return SoapFault(402, "Invalid Args");
        }

        int containerId = 0;
        int startingIndex = 0;
        int requestedCount = 0;
        if (!TryParseIntStrict(containerIdStr, containerId) ||
            !TryParseIntStrict(startingIndexStr, startingIndex) ||
            !TryParseIntStrict(requestedCountStr, requestedCount) ||
            startingIndex < 0 ||
            requestedCount < 0) {
            return SoapFault(402, "Invalid Args");
        }
        if (AppMedia.GetItem(containerId).id == -1) return SoapFault(701, "No such object");

        const std::string& sortCriteria = tags.count("SortCriteria") ? tags.at("SortCriteria") : emptyStr;

        const int currentUpdateId = AppMedia.GetSystemUpdateID();
        const std::wstring cacheKey = Utf8ToWide(searchCriteria) + L"\x1f" + Utf8ToWide(sortCriteria);
        {
            std::lock_guard<std::mutex> lock(m_searchCacheMutex);
            auto found = m_searchCacheByContainer.find(containerId);
            if (found != m_searchCacheByContainer.end() &&
                found->second.systemUpdateId == currentUpdateId &&
                found->second.key == cacheKey) {
                return BrowseSearchResponse("Search", found->second.results, startingIndex, requestedCount, hostUrl, filter, static_cast<int>(found->second.results.size()));
            }
        }

        std::vector<MediaItem> descendants = AppMedia.GetDescendants(containerId);
        std::vector<MediaItem> results;
        for (const auto& item : descendants) {
            if (MatchesSearchCriteria(item, searchCriteria)) {
                results.push_back(item);
            }
        }
        SortItems(results, sortCriteria);
        const std::string response = BrowseSearchResponse("Search", results, startingIndex, requestedCount, hostUrl, filter, static_cast<int>(results.size()));
        {
            std::lock_guard<std::mutex> lock(m_searchCacheMutex);
            auto existingEntry = m_searchCacheByContainer.find(containerId);
            const bool containerAlreadyCached = existingEntry != m_searchCacheByContainer.end();
            const size_t previousItemCount = containerAlreadyCached ? existingEntry->second.results.size() : 0;
            const size_t incomingItemCount = results.size();

            // evict oldest by systemUpdateId entries never the slot this
            // Search is about to overwrite until both the container
            // count cap and the total cached item budget are satisfied
            // container count alone does not bound memory each cached
            // results vector is a full descendant subtree with no size
            // limit of its own see F-CACHE-01
            while (!m_searchCacheByContainer.empty() &&
                   SearchCacheNeedsEviction(m_searchCacheByContainer.size(), m_searchCacheTotalItems,
                                            previousItemCount, incomingItemCount, containerAlreadyCached,
                                            kMaxSearchCacheContainers, kMaxSearchCacheTotalItems)) {
                auto oldest = m_searchCacheByContainer.end();
                for (auto it = m_searchCacheByContainer.begin(); it != m_searchCacheByContainer.end(); ++it) {
                    if (it->first == containerId) continue;
                    if (oldest == m_searchCacheByContainer.end() || it->second.systemUpdateId < oldest->second.systemUpdateId) {
                        oldest = it;
                    }
                }
                if (oldest == m_searchCacheByContainer.end()) break;
                m_searchCacheTotalItems -= oldest->second.results.size();
                m_searchCacheByContainer.erase(oldest);
            }

            m_searchCacheTotalItems = m_searchCacheTotalItems - previousItemCount + incomingItemCount;
            m_searchCacheByContainer[containerId] = SearchCacheEntry{ currentUpdateId, cacheKey, std::move(results) };
            ++g_searchRecomputeCount;
        }
        LogPrint(L"[search-cache] recompute count now %ld total-items=%zu", g_searchRecomputeCount.load(), m_searchCacheTotalItems);
        return response;
    }

    if (action != "Browse") {
        return SoapFault(401, "Invalid Action");
    }

    if (!DLNAServer.IsInitialScanComplete()) {
        // No content index exists yet at all (Start() has not reached
        // ResetForRescan()). This is the only case 710 should represent --
        // an in-progress-but-partially-populated index is a valid Browse
        // target, not an error (see remediation workflow S1).
        return SoapFault(710, "Content directory not yet initialized");
    }

    const auto tags = ParseSoapTags(req);
    static const std::string emptyStr;
    const std::string& objIdStr = tags.count("ObjectID") ? tags.at("ObjectID") : emptyStr;
    const std::string& browseFlag = tags.count("BrowseFlag") ? tags.at("BrowseFlag") : emptyStr;
    const std::string& filter = tags.count("Filter") ? tags.at("Filter") : emptyStr;
    const std::string& startingIndexStr = tags.count("StartingIndex") ? tags.at("StartingIndex") : emptyStr;
    const std::string& requestedCountStr = tags.count("RequestedCount") ? tags.at("RequestedCount") : emptyStr;
    if (objIdStr.empty() || browseFlag.empty()) {
        return SoapFault(401, "Invalid XML");
    }
    if (startingIndexStr.empty() || requestedCountStr.empty()) {
        return SoapFault(402, "Invalid Args");
    }

    int objId = 0;
    int startingIndex = 0;
    int requestedCount = 0;
    if (!TryParseIntStrict(objIdStr, objId) ||
        !TryParseIntStrict(startingIndexStr, startingIndex) ||
        !TryParseIntStrict(requestedCountStr, requestedCount) ||
        startingIndex < 0 ||
        requestedCount < 0) {
        return SoapFault(402, "Invalid Args");
    }

    std::vector<MediaItem> results;
    if (browseFlag == "BrowseMetadata") {
        MediaItem item = AppMedia.GetItem(objId);
        if (item.id == -1) return SoapFault(701, "No such object");
        results.push_back(item);
    } else if (browseFlag == "BrowseDirectChildren") {
        std::vector<MediaItem> childrenResult;
        auto status = AppMedia.TryGetChildren(objId, childrenResult);
        if (status == MediaSources::GetChildrenResult::NotFound) {
            return SoapFault(701, "No such object");
        } else if (status == MediaSources::GetChildrenResult::NotAContainer) {
            return SoapFault(706, "Not a container");
        }
        results = std::move(childrenResult);
    } else {
        return SoapFault(402, "Invalid Args");
    }

    const std::string& sortCriteria = tags.count("SortCriteria") ? tags.at("SortCriteria") : emptyStr;
    SortItems(results, sortCriteria);
    int totalMatches = browseFlag == "BrowseMetadata" ? 1 : static_cast<int>(results.size());
    return BrowseSearchResponse("Browse", results, startingIndex, requestedCount, hostUrl, filter, totalMatches);
}
