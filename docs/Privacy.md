# Privacy Policy

Last updated: 17 December 2026

This policy explains how dlna-server handles information on Windows and Linux. The app includes a UPnP/DLNA media server, which shares media with players that can reach it.

## At a glance

dlna-server has no accounts, advertising, analytics or telemetry. It does not check for updates or send information to its developers. Settings and logs stay on your computer. The server does share your media with players on your network, as described below.

## Information the app stores

| Information | Why the app uses it | Where it stays |
|---|---|---|
| Media source paths and URLs, including any user name and password in a URL | To find and serve your media | `config.ini` |
| Server name, port, IP whitelist, device UUID and other settings | To run the server | `config.ini` |
| Media and subtitle paths and titles added to the default playlist | To share those items | `default.m3u` |
| Scanned file and folder paths or URLs, plus short scan errors | To keep item IDs stable between runs | `media-cache.tsv` |
| Client IP addresses, request paths and media paths, when Debug log is enabled | To help troubleshoot requests | `debug.log` |
| The latest 1,000 log lines | To show the Logs dialog | Memory only; cleared when the app exits |
| Program path, if you enable Run on Windows startup | To start the app when you sign in | Current user's Windows Run registry key, value `dlna_server_14ag` |
| Program path used by Windows Firewall rules | To allow local-subnet HTTP and SSDP traffic | Windows Firewall rules named `DLNA Server-<number> HTTP TCP` and `DLNA Server-<number> SSDP UDP` |
| A lock file and local socket | To allow one running copy | Linux: `/tmp/dlna_server_14ag-<user id>/`; these contain no personal data |
| Window-launcher error output | To help troubleshoot startup | Linux: `~/.cache/dlna-server/gui-launch.log` |

On Windows, `config.ini`, `default.m3u`, `media-cache.tsv` and `debug.log` are stored next to the program. On Linux, they are stored in `$XDG_CONFIG_HOME/dlna-server/` when `XDG_CONFIG_HOME` is an absolute path, or otherwise in `~/.config/dlna-server/`.

Source URL credentials are saved as plain text in `config.ini`. They can also appear in lower case in `media-cache.tsv` keys. These files are not encrypted, so anyone who can read your user files can read the credentials. Use only an account with the access the server needs. The app hides URL user names and passwords in log lines.

The app reads file and folder names, file sizes, and the names of nearby subtitle and cover-image files. It does not read media tags or the contents of your media files.

## Sharing on your network

When running in normal network mode, the server announces its presence using SSDP on UDP port 1900. The announcements and device description can include your computer's network address, device UUID, operating-system name, app version, server name, manufacturer and model. Players that can reach the HTTP server can browse source and folder names, titles, file sizes, and media files, including subtitles and cover images.

The server uses HTTP without a password. An empty IP whitelist allows every address that can reach the HTTP port. A configured whitelist limits HTTP clients, but does not filter SSDP announcements. Windows firewall rules created by the app are limited to the local subnet. Linux does not change firewall rules. Do not expose the HTTP port to the internet.

If no network address is available, the server switches to localhost mode automatically. SSDP discovery then runs on loopback, so local players can find the server; the app does not show a warning dialog. When a network address becomes available, normal discovery resumes. You can also select localhost mode with `localhost`, `127.0.0.1` or `127.1` in the IP whitelist. In this explicit mode, network checks are skipped and the whitelist limits HTTP access to loopback. Proxy streams are disabled in localhost mode.

## Remote sources

When you add an FTP, FTPS, HTTP or HTTPS source, or a playlist that points to remote files, the app contacts the configured hosts to read playlists, list FTP folders, check file sizes and stream media.

Those hosts can receive your computer's IP address, the requested URL, the `DLNA-Server/<version>` User-Agent and any credentials included in the URL. FTP and HTTP do not encrypt credentials; use FTPS or HTTPS when supported. For proxied playback, the app forwards the requested byte range and, for radio streams, the `Icy-MetaData` header. It does not forward the player's IP address or other request headers. With Proxy streams off, an HTTP or HTTPS media URL without credentials may be given directly to the player, which then contacts that host itself.

The app also contacts callback addresses supplied by network devices when they subscribe to server change events.

## Logs

The Logs dialog shows up to 1,000 recent lines held in memory. They disappear when the app exits. If Debug log is enabled, the app also writes `debug.log`; it empties that file the first time it opens it in each run. The file remains on disk after exit and can include client IP addresses, request paths and media paths. URL user names and passwords are hidden in log lines.

## Retention and deletion

The app does not upload or back up its stored files. They remain on your computer until you delete them. A completed media scan removes cache entries for items it no longer finds. You can delete `media-cache.tsv` at any time; the app will assign new item IDs. Removing a source in the app removes it from `config.ini`.

To remove files and settings created by the app, close it first (use `dlna-server --kill-server` where available), then delete `config.ini`, `default.m3u`, `media-cache.tsv` and `debug.log`, along with `~/.cache/dlna-server/` on Linux. On Windows, remove the app's firewall rules with `Remove-NetFirewallRule -Group "DLNA Server"` in an administrator PowerShell window. If you enabled startup at sign-in, remove the `dlna_server_14ag` value from `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`. Uninstalling the app does not remove these files, firewall rules or registry value.

## Third parties and children

The app uses libcurl to access remote sources and sends data only to hosts needed for those sources and network-device callbacks. Windows Firewall is accessed through the Windows API. No other service receives app data. The app has no accounts and collects no information from children.

## Changes and contact

When this policy changes, the updated text will be published at this same address with a new date. For questions or privacy concerns, [open an issue](https://github.com/14ag/dlna-server/issues).
