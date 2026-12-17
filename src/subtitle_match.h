#ifndef SUBTITLE_MATCH_H
#define SUBTITLE_MATCH_H

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>
#include "dlna_utils.h"

// one folder listing built once and shared by album art and subtitle lookup
// names maps a lowercase file name to its original case file name
// subtitleKeys holds the sorted lowercase names with a taggable subtitle extension
struct FolderListing {
    std::unordered_map<std::wstring, std::wstring> names;
    std::vector<std::wstring> subtitleKeys;
};

inline const std::vector<std::wstring>& TaggableSubtitleExtensions() {
    static const std::vector<std::wstring> kExtensions = { L".srt", L".vtt", L".sub", L".ass", L".ssa", L".smi" };
    return kExtensions;
}

inline FolderListing BuildFolderListing(const std::vector<std::wstring>& fileNames) {
    FolderListing listing;
    listing.names.reserve(fileNames.size());
    for (const auto& name : fileNames) {
        const std::wstring lower = ToLowerWide(name);
        listing.names.emplace(lower, name);
        for (const auto& ext : TaggableSubtitleExtensions()) {
            if (lower.size() > ext.size() && lower.compare(lower.size() - ext.size(), ext.size(), ext) == 0) {
                listing.subtitleKeys.push_back(lower);
                break;
            }
        }
    }
    std::sort(listing.subtitleKeys.begin(), listing.subtitleKeys.end());
    return listing;
}

// exact stem plus a known extension wins over a language tagged name like movie dot en dot srt
// the tagged pick is the first sorted name so the result is stable
// a txt sidecar counts only as an exact match because plain txt files often sit beside movies
// returns the original case file name or an empty string
inline std::wstring PickSidecarSubtitleName(const std::wstring& stemLower, const FolderListing& listing) {
    for (const auto& ext : TaggableSubtitleExtensions()) {
        auto exact = listing.names.find(stemLower + ext);
        if (exact != listing.names.end()) return exact->second;
    }
    auto txt = listing.names.find(stemLower + L".txt");
    if (txt != listing.names.end()) return txt->second;
    const std::wstring prefix = stemLower + L".";
    auto tagged = std::lower_bound(listing.subtitleKeys.begin(), listing.subtitleKeys.end(), prefix);
    if (tagged != listing.subtitleKeys.end() && tagged->compare(0, prefix.size(), prefix) == 0) {
        return listing.names.at(*tagged);
    }
    return std::wstring();
}

#endif // SUBTITLE_MATCH_H
