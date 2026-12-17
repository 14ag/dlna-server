#ifndef CONFIG_H
#define CONFIG_H

#include <string>
#include <vector>
#include <shared_mutex>
#include <mutex>
#ifdef _WIN32
#include <windows.h>
#endif

struct MediaSource {
    std::wstring path;
};

struct ConfigSnapshot {
    std::wstring serverName;
    int port;
    bool flatFolderStyle;
    bool showFileNamesInsteadOfTitles;
    bool proxyStreams;
    bool sortByTitle;
    bool doNotShowAllMediaFolders;
    bool addArtistAlbumFolders;
    bool debugLog;
    std::wstring ipWhiteList;
    std::wstring deviceUUID;
    std::wstring deviceManufacturer;
    std::wstring deviceModelName;
    std::wstring presentationUrl;
    bool runOnBoot;
    bool defaultPlaylistEnabled;
    std::wstring defaultPlaylistPath;
    bool backgroundScanEnabled;
    std::vector<MediaSource> mediaSources;
    std::wstring networkInterfaceAllowList;
    // the media sources that should actually be scanned right now
    // equals mediaSources unless a CLI supplied runtime override is active
    // never written by Save and never read by Load
    std::vector<MediaSource> effectiveMediaSources;
    // true iff effectiveMediaSources came from a runtime CLI override rather
    // than from mediaSources. Lets consumers (Scan, Start, the source
    // watcher) branch on override state without re-deriving it by comparing
    // the two vectors above.
    bool hasRuntimeSourceOverride = false;
};

struct DeviceDescriptionConfig {
    std::wstring deviceUUID;
    std::wstring serverName;
    std::wstring deviceManufacturer;
    std::wstring deviceModelName;
    std::wstring presentationUrl;
};

struct RuntimeFlags {
    int port;
    bool debugLog;
    bool sortByTitle;
    bool proxyStreams;
    bool backgroundScanEnabled;
};

class Config {
public:
    static Config& Get();

    void Load();
    void Save();
    ConfigSnapshot Snapshot() const;

    // Lightweight alternative to Snapshot() for callers (such as
    // ContentDirectory::GetDeviceDescriptionXML, invoked on every
    // /description.xml request) that only need these five fields and must
    // not pay for copying mediaSources/effectiveMediaSources on every call.
    DeviceDescriptionConfig GetDeviceDescriptionConfig() const {
        std::shared_lock<std::shared_mutex> lock(m_mutex);
        return DeviceDescriptionConfig{ deviceUUID, serverName, deviceManufacturer, deviceModelName, presentationUrl };
    }

    RuntimeFlags GetRuntimeFlags() const {
        std::shared_lock<std::shared_mutex> lock(m_mutex);
        return RuntimeFlags{ port, debugLog, sortByTitle, proxyStreams, backgroundScanEnabled };
    }
    
    // Properties
    std::wstring serverName;
    int port;
    bool flatFolderStyle;
    bool showFileNamesInsteadOfTitles;
    bool proxyStreams;
    bool sortByTitle;
    bool doNotShowAllMediaFolders;
    bool addArtistAlbumFolders;
    bool debugLog;
    std::wstring ipWhiteList;
    std::wstring deviceUUID;
    std::wstring deviceManufacturer;
    std::wstring deviceModelName;
    std::wstring presentationUrl;
    bool runOnBoot;
    bool defaultPlaylistEnabled;
    bool backgroundScanEnabled;
    std::wstring defaultPlaylistPath;
    
    // INVARIANT: as of this writing, every direct (unlocked) read of this
    // field happens only from the UI thread (MainWindow::RefreshSourceList,
    //  and every write to it happens only via Mutate()/Load() also called from the UI thread.
    //  That is what makes the direct-field-access pattern in those two files safe today
    // despite Config using a shared_mutex for its "official" thread-safe
    // surface (Snapshot()/Mutate()). If you are about to add ANY code path
    // that writes mediaSources from a background thread (an auto-import
    // feature, a remote-config-sync feature, etc.), every existing direct
    // read of this field must be converted to go through Snapshot() first
    // -- do not assume the existing direct reads are safe once this
    // invariant no longer holds.
    std::vector<MediaSource> mediaSources;
    std::wstring networkInterfaceAllowList;
    std::wstring GetDefaultPlaylistPath();
    std::wstring GetConfigPath();

    // Thread-safe mutation. Takes the same lock Snapshot()/Load()/Save() use,
    // so a Snapshot() call on another thread cannot observe a
    // partially-updated field or a std::vector mid-reallocation. Any write to
    // a Config field that can happen after DLNAServer.Start() (i.e. after the
    // background scan thread and HTTP worker threads exist) must go through
    // this instead of writing the public fields directly. One-time
    // command-line parsing before DLNAServer.Start() may continue to write
    // fields directly, since no other thread exists yet to race with it.
    template <typename F>
    void Mutate(F&& fn) {
        std::unique_lock<std::shared_mutex> lock(m_mutex);
        fn(*this);
    }

    // true when path was new and is now in mediaSources
    // caller saves and refreshes after a true result
    bool AddMediaSourceIfNew(const std::wstring& path) {
        bool added = false;
        Mutate([&](Config& cfg) {
            for (const auto& source : cfg.mediaSources) {
                if (source.path == path) return;
            }
            cfg.mediaSources.push_back({path});
            added = true;
        });
        return added;
    }

    bool IsDebugLogEnabled() const;
    int GetPort() const;
    bool IsSortByTitleEnabled() const;
    bool IsProxyStreamsEnabled() const;
    std::wstring GetNetworkInterfaceAllowList() const;

    std::vector<MediaSource> GetRuntimeSourceOverride() const {
        std::shared_lock<std::shared_mutex> lock(m_mutex);
        return m_runtimeSourceOverride;
    }

    bool HasRuntimeSourceOverride() const {
        std::shared_lock<std::shared_mutex> lock(m_mutex);
        return m_hasRuntimeSourceOverride;
    }

    void SetRuntimeSourceOverride(std::vector<MediaSource> sources) {
        std::unique_lock<std::shared_mutex> lock(m_mutex);
        m_runtimeSourceOverride = std::move(sources);
        m_hasRuntimeSourceOverride = true;
    }

    void ClearRuntimeSourceOverride() {
        std::unique_lock<std::shared_mutex> lock(m_mutex);
        m_runtimeSourceOverride.clear();
        m_hasRuntimeSourceOverride = false;
    }

private:
    Config();
    std::wstring GenerateUUID();
    void SetRunOnBoot(bool enable);

    // never call LogPrint or any other AppConfig locking method while
    // this mutex is already held by the calling thread
    // LogPrint calls AppConfig IsDebugLogEnabled which takes a shared
    // lock on this same mutex object
    // on linux std shared_mutex is backed by pthread rwlock which
    // detects same thread relock and throws system_error EDEADLK
    // this exact bug previously crashed Config Load on a fresh install
    // with no config file present through GenerateUUID logging a low
    // entropy warning while Load already held a write lock
    // see dlna-server-config-mutex-reentrancy-fix-workflow-22-7-26 md
    mutable std::shared_mutex m_mutex;
    std::vector<MediaSource> m_runtimeSourceOverride;
    bool m_hasRuntimeSourceOverride = false;
};

// Global config access
#define AppConfig Config::Get()

// folder that holds the running executable or empty when unknown
std::wstring GetExecutableFolder();

// POSIX bundled-resource path resolution. Searches standard locations for a
// resource file (icon PNG, etc.) and returns the first path found, or empty.
// Available on POSIX builds where DLNA_RESOURCE_DIR is defined.
#ifdef DLNA_POSIX
std::string ResolveBundledResourcePath(const std::string& fileName);
#endif

#endif // CONFIG_H
