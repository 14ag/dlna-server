#include "web_content.h"
#include "web_content_template.h"
#include "http_common.h"
#include "netutils.h"

#include <algorithm>

namespace {
const char* const kWebContentOverrides = R"css(
#up-back{--x:46;--y:52;--fs:30}
#up-title{--x:70;--y:54;--fs:29;font-weight:600}
#up-meta{--x:703;--y:57;--fs:18;transform:translate(-100%,-50%)}
.p{position:absolute;left:calc(var(--x)*var(--u));top:calc(var(--y)*var(--u));width:calc(var(--w)*var(--u));height:calc(var(--h)*var(--u))}
.cx{transform:translate(-50%,-50%)}
.cy{transform:translateY(-50%)}
.t{font-size:calc(var(--fs)*var(--u));line-height:1.2;white-space:nowrap;margin:0;font-weight:400}
a{color:inherit;text-decoration:none}
a:focus-visible{outline:3px solid #fff;outline-offset:4px;border-radius:12px}
.ico{font-size:calc(var(--fs)*var(--u));filter:drop-shadow(0 calc(2*var(--u)) calc(2*var(--u)) rgba(0,25,35,.5));color:#eefcfd;line-height:1}
.ico svg{display:inline-block;width:1em;height:1em}
.sub{color:rgba(225,247,250,.72)}
.queue{position:absolute;left:0;top:calc(90*var(--u));width:100%;height:calc(470*var(--u));padding-top:calc(12.5*var(--u));display:flex;flex-direction:column;gap:0;overflow-x:hidden;overflow-y:auto;scrollbar-color:rgba(255,255,255,.2) transparent;scrollbar-width:thin}
.row{position:relative;left:calc(27*var(--u));top:auto;width:calc(697*var(--u));height:calc(83*var(--u));flex:0 0 calc(83*var(--u));padding:0 calc(21*var(--u));display:flex;align-items:center;gap:calc(24*var(--u));border-radius:calc(24*var(--u));transition:background .3s,box-shadow .3s}
.row:hover{background:rgba(150,222,230,.16);box-shadow:none}
.dv{position:relative;left:calc(48*var(--u));width:calc(655*var(--u));height:calc(1.5*var(--u));flex:0 0 calc(1.5*var(--u));margin-top:calc(11.5*var(--u));margin-bottom:calc(1*var(--u));background:rgba(235,252,254,.2)}
.tx{flex:1;min-width:0;display:flex;flex-direction:column;gap:calc(5*var(--u))}
.tx b{font-weight:500;font-size:calc(24*var(--u));line-height:1.15;white-space:nowrap}
.tx span{font-size:calc(18*var(--u));line-height:1.15;color:rgba(225,247,250,.68);white-space:nowrap}
.bars{font-size:calc(21*var(--u));margin-right:calc(24*var(--u))}
.dur{font-size:calc(18*var(--u));color:rgba(225,247,250,.78);width:calc(44*var(--u));text-align:right}
.player{display:grid;grid-template-columns:auto minmax(0,1fr) auto auto;align-items:center;gap:16px;margin-top:14px;padding:12px 16px;border:1px solid rgba(210,250,255,.27);border-radius:20px;background:rgba(210,250,255,.07)}
.control{display:grid;place-items:center;width:44px;height:44px;border:0;border-radius:50%;color:inherit;font:inherit;cursor:pointer;background:rgba(210,250,255,.1)}
.control:disabled{opacity:.35;cursor:default}
.control.main{width:56px;height:56px;color:#0d4a58;background:radial-gradient(circle at 35% 25%,#fff,#dff5f7)}
.seek{width:100%;min-width:0;accent-color:#e8fcff}
.time{color:rgba(225,247,250,.72);font-size:13px;white-space:nowrap}
.media-player{width:100%;max-height:68vh;border:0;border-radius:20px;background:#001820}
@media(max-width:640px){.player{grid-template-columns:auto minmax(0,1fr) auto auto;gap:8px}.time{display:none}}
)css";

const std::string& TemplateSource() {
    static const std::string source = [] {
        std::string value;
        for (const char* chunk : kWebContentTemplateParts) {
            if (!chunk) break;
            value += chunk;
        }
        return value;
    }();
    return source;
}

void ReplaceFirst(std::string& value, const std::string& before, const std::string& after) {
    const size_t at = value.find(before);
    if (at != std::string::npos) value.replace(at, before.size(), after);
}

void ReplaceElementText(std::string& html, const std::string& id, const std::string& text) {
    const size_t idAt = html.find("id=\"" + id + "\"");
    if (idAt == std::string::npos) return;
    const size_t open = html.find('>', idAt);
    const size_t close = html.find('<', open + 1);
    if (open != std::string::npos && close != std::string::npos) {
        html.replace(open + 1, close - open - 1, text);
    }
}

void SetAttribute(std::string& html, const std::string& id, const std::string& name,
                  const std::string& value) {
    const size_t idAt = html.find("id=\"" + id + "\"");
    if (idAt == std::string::npos) return;
    const size_t start = html.rfind('<', idAt);
    const size_t end = html.find('>', idAt);
    const std::string key = name + "=\"";
    const size_t attr = html.find(key, start);
    if (attr != std::string::npos && attr < end) {
        const size_t valueStart = attr + key.size();
        const size_t valueEnd = html.find('"', valueStart);
        html.replace(valueStart, valueEnd - valueStart, value);
    } else {
        html.insert(end, " " + key + value + "\"");
    }
}

std::string Escape(const std::wstring& value) {
    return XMLEscapeUtf8(WideToUtf8(value));
}

std::string EscapeUtf8(const std::string& value) {
    return XMLEscapeUtf8(value);
}

std::string TemplateRow(const std::string& source, const WebContentRow& item) {
    const size_t start = source.find("class=\"row\"");
    const size_t anchorStart = source.rfind("<a ", start);
    const size_t anchorEnd = source.find("</a>", start);
    if (start == std::string::npos || anchorStart == std::string::npos || anchorEnd == std::string::npos) return {};
    std::string row = source.substr(anchorStart, anchorEnd + 4 - anchorStart);
    ReplaceFirst(row, "href=\"#\"", "href=\"" + EscapeUtf8(item.href) + "\"");
    ReplaceFirst(row, "$content1", Escape(item.title));
    ReplaceFirst(row, "$content2", Escape(item.category));
    ReplaceFirst(row, "<span class=\"dur\">--:--</span>",
                 "<span class=\"dur\">" + EscapeUtf8(item.duration) + "</span>");
    return row;
}

std::string TemplateDivider(const std::string& source) {
    const size_t start = source.find("<i class=\"dv\"></i>");
    if (start == std::string::npos) return {};
    const size_t end = source.find("</i>", start);
    return end == std::string::npos ? std::string() : source.substr(start, end + 4 - start);
}

std::string RenderPanel(const std::wstring& title, const std::string& backHref,
                        const std::string& meta, long long lastScanMs,
                        const std::vector<WebContentRow>& rows) {
    std::string html = TemplateSource();
    const size_t headEnd = html.find("</head>");
    if (headEnd != std::string::npos) {
        html.insert(headEnd, "<link rel=\"icon\" type=\"image/png\" href=\"/icons/server_icon_48.png\">");
        const size_t updatedHeadEnd = html.find("</head>");
        html.insert(updatedHeadEnd, "<style>" + std::string(kWebContentOverrides) + "</style>");
    }
    ReplaceFirst(html, "<title>Glass Music Player</title>", "<title>" + Escape(title) + "</title>");
    ReplaceFirst(html, "$contentdir", Escape(title));
    ReplaceElementText(html, "up-meta", meta);
    SetAttribute(html, "up-meta", "data-refreshed-ms", std::to_string(lastScanMs));
    SetAttribute(html, "up-back", "href", EscapeUtf8(backHref));

    const std::string queueTag = "<div class=\"queue\">";
    const size_t queue = html.find(queueTag);
    if (queue != std::string::npos) {
        const size_t contentStart = queue + queueTag.size();
        const size_t contentEnd = html.find("</div>", contentStart);
        std::string items;
        const std::string divider = TemplateDivider(html);
        for (size_t i = 0; i < rows.size(); ++i) {
            items += TemplateRow(html, rows[i]);
            if (i + 1 < rows.size()) items += divider;
        }
        if (contentEnd != std::string::npos) html.replace(contentStart, contentEnd - contentStart, items);
    }
    return html;
}

void AppendScript(std::string& html, const std::string& script) {
    const size_t bodyEnd = html.rfind("</body>");
    if (bodyEnd != std::string::npos) html.insert(bodyEnd, "<script>" + script + "</script>");
}

const std::string kRefreshScript =
    "(function(){var e=document.getElementById('up-meta');if(!e)return;"
    "var n=Number(e.getAttribute('data-refreshed-ms')),m=n?Math.floor(Math.max(0,Date.now()-n)/60000):0;"
    "var age=!n?'waiting for scan':m<1?'just now':m+' min'+(m===1?'':'s')+' ago';"
    "e.textContent=e.textContent.replace('Last refreshed','Last refreshed '+age)})();"
    "document.addEventListener('keydown',function(e){var d=e.key==='ArrowDown'||e.keyCode===40,u=e.key==='ArrowUp'||e.keyCode===38;"
    "if(!d&&!u)return;var a=[].slice.call(document.querySelectorAll('.queue a')),i=a.indexOf(document.activeElement),n=a[d?Math.min(i+1,a.length-1):Math.max(i-1,0)];"
    "if(n){n.focus();e.preventDefault()}});";
}

namespace WebContent {
std::string RenderBrowsePage(const std::wstring& title, const std::string& backHref,
                             const std::vector<WebContentRow>& rows, long long lastScanMs) {
    std::string html = RenderPanel(title, backHref,
        std::to_string(rows.size()) + " items · Last refreshed", lastScanMs, rows);
    AppendScript(html, kRefreshScript);
    return html;
}

std::string RenderPlayerPage(const std::wstring& title, const std::string& backHref,
                             const std::string& mediaUrl, const std::wstring& mimeType,
                             const std::string& previousUrl, const std::string& nextUrl) {
    std::string html = RenderPanel(title, backHref, "1 item · Last refreshed", 0, {});
    const size_t queue = html.find("<div class=\"queue\">");
    if (queue != std::string::npos) {
        const size_t start = queue + std::string("<div class=\"queue\">").size();
        const size_t end = html.find("</div>", start);
        const bool image = mimeType.rfind(L"image/", 0) == 0;
        const std::string tag = mimeType.rfind(L"audio/", 0) == 0 ? "audio" : "video";
        std::string player = image
            ? "<img class=\"media-player\" src=\"" + EscapeUtf8(mediaUrl) + "\">"
            : "<" + tag + " class=\"media-player\" id=\"media\" src=\"" + EscapeUtf8(mediaUrl) + "\" autoplay playsinline></" + tag + "><div class=\"player\">";
        if (!image) {
        player += previousUrl.empty()
            ? "<button class=\"control\" aria-label=\"Previous\" id=\"player-prev\" disabled>&#x23EE;</button>"
            : "<a class=\"control\" aria-label=\"Previous\" id=\"player-prev\" href=\"" + EscapeUtf8(previousUrl) + "\">&#x23EE;</a>";
        player += "<span><input class=\"seek\" id=\"player-seek\" aria-label=\"Seek\" type=\"range\" min=\"0\" max=\"1000\" value=\"0\"><span class=\"time\" id=\"player-time\">0:00 / --:--</span></span>"
            "<button class=\"control main\" id=\"player-play\" aria-label=\"Pause\">&#x275A;&#x275A;</button>";
            player += nextUrl.empty()
                ? "<button class=\"control\" aria-label=\"Next\" id=\"player-next\" disabled>&#x23ED;</button>"
                : "<a class=\"control\" aria-label=\"Next\" id=\"player-next\" href=\"" + EscapeUtf8(nextUrl) + "\">&#x23ED;</a>";
            player += "</div>";
        }
        if (end != std::string::npos) html.replace(start, end - start, player);
    }
    const std::string script =
        "(function(){var m=document.getElementById('media'),b=document.getElementById('player-play'),s=document.getElementById('player-seek'),t=document.getElementById('player-time');"
        "function f(n){if(!isFinite(n))return '--:--';n=Math.floor(n);return Math.floor(n/60)+':'+('0'+n%60).slice(-2)}"
        "function d(){s.value=m.duration?Math.round(m.currentTime/m.duration*1000):0;t.textContent=f(m.currentTime)+' / '+f(m.duration);b.textContent=m.paused?'\u25B6':'\u275A\u275A';b.setAttribute('aria-label',m.paused?'Play':'Pause')}"
        "b.onclick=function(){m.paused?m.play():m.pause()};s.oninput=function(){if(m.duration)m.currentTime=m.duration*s.value/1000};"
        "['timeupdate','play','pause','loadedmetadata'].forEach(function(x){m.addEventListener(x,d)});d()})();";
    if (mimeType.rfind(L"image/", 0) != 0) AppendScript(html, script);
    return html;
}
}
