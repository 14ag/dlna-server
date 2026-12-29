import html
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import pytest


def _find_binary():
    env_path = os.environ.get("DLNA_SERVER")
    if env_path and Path(env_path).exists():
        return Path(env_path)
    root = Path(__file__).resolve().parent.parent
    if os.name == "nt":
        candidates = [
            root / "output" / "winx64" / "dlna-server.exe",
            root / "output" / "winx86" / "dlna-server.exe",
        ]
    else:
        candidates = [root / "output" / "linux" / "dlna-server"]
    for candidate in candidates:
        if candidate.exists():
            return candidate
    return candidates[0]


BINARY = _find_binary()
ENV = os.environ.copy()
ENV["DLNA_SERVER_SKIP_FIREWALL"] = "1"
if os.name != "nt":
    _config_root = tempfile.mkdtemp(prefix="dlna-zeroconfig-config-")
    _runtime_root = tempfile.mkdtemp(prefix="dlna-zeroconfig-runtime-")
    ENV["XDG_CONFIG_HOME"] = _config_root
    ENV["HOME"] = _config_root
    ENV["XDG_RUNTIME_DIR"] = _runtime_root

SRC = Path(__file__).resolve().parent.parent / "src"


def run(args):
    result = subprocess.run([str(BINARY), *args], capture_output=True, env=ENV, timeout=60)
    assert result.returncode == 0, result.stderr.decode("utf-8", errors="replace")
    return result.stdout.decode("utf-8", errors="replace")


# subtitle matching ported from ZeroConfigDLNA test_dlna.py SubtitleSupportTest

def pick(stem, names):
    return run(["--print-pick-subtitle", stem, ",".join(names)]).strip()


def test_exact_sidecar_beats_language_variant():
    assert pick("Movie", ["Movie.en.srt"]) == "Movie.en.srt"
    assert pick("Movie", ["Movie.en.srt", "Movie.srt"]) == "Movie.srt"


def test_pick_returns_original_case():
    assert pick("movie", ["MOVIE.SRT"]) == "MOVIE.SRT"


def test_pick_is_stable_between_language_variants():
    assert pick("Movie", ["Movie.fr.srt", "Movie.en.srt"]) == "Movie.en.srt"


def test_pick_ignores_other_stems_and_tagged_txt():
    assert pick("Movie", ["Movie2.srt", "Movie.notes.txt", "Other.srt"]) == "none"


# DIDL hints ported from test_didl_advertises_common_subtitle_extensions

@pytest.fixture
def movie_with_subtitle(tmp_path):
    video = tmp_path / "Movie.mkv"
    video.write_bytes(b"video")
    (tmp_path / "Movie.en.srt").write_bytes(b"1\n00:00:01,000 --> 00:00:02,000\nhi\n")
    return video


def test_didl_advertises_subtitle_hints(movie_with_subtitle):
    out = html.unescape(run(["--source", str(movie_with_subtitle), "--print-browse-response"]))
    assert 'xmlns:pv="http://www.pv.com/pvns/"' in out
    assert 'pv:subtitleFileType="SRT"' in out
    assert re.search(r'pv:subtitleFileUri="http://[^"]+/subtitle/\d+"', out)
    assert re.search(r'<res protocolInfo="http-get:\*:text/srt:\*">http://[^<]+/subtitle/\d+</res>', out)
    assert re.search(r'<sec:CaptionInfoEx sec:type="srt">http://[^<]+/subtitle/\d+</sec:CaptionInfoEx>', out)


# header ported from test_subtitle_url_is_added_to_media_response

def header(args):
    return re.sub(r"\r+\n", "\n", run(["--print-caption-info-header", *args]))


def test_caption_info_header_present_with_subtitle():
    assert header(["h:1", "7", "1"]) == "[CaptionInfo.sec: http://h:1/subtitle/7\n]\n"


def test_caption_info_header_absent_without_subtitle():
    assert header(["h:1", "7", "0"]) == "[]\n"


@pytest.mark.parametrize("name", ["httpserver.cpp", "posix_httpserver.cpp"])
def test_subtitle_responses_use_interactive_transfer_mode(name):
    text = (SRC / name).read_text(encoding="utf-8", errors="replace")
    assert text.count("transferMode.dlna.org: Interactive") == 2
    assert text.count("BuildCaptionInfoHeader(hostUrl, item.id") == 2


# device web page

@pytest.fixture
def media_folder(tmp_path):
    folder = tmp_path / "Filmek-\u00e1rv\u00edzt\u0171r\u0151"
    folder.mkdir()
    (folder / "clip.mp4").write_bytes(b"x")
    (folder / "clip-two.mp4").write_bytes(b"x")
    return folder


def route(path, source):
    out = run(["--source", str(source), "--print-web-route", path])
    status = int(re.search(r"^status=(\d+)", out, re.M).group(1))
    location = re.search(r"^location=(.*)$", out, re.M).group(1).strip()
    return status, location, out


def test_root_redirects_to_browse(media_folder):
    status, location, _ = route("/", media_folder)
    assert (status, location) == (302, "/browse")


def test_browse_page_is_utf8_with_no_mojibake_or_emoji(media_folder):
    status, _, out = route("/browse", media_folder)
    assert status == 200
    assert re.search(r'<meta charset="utf-8">', out, re.I)
    assert "\u00e1rv\u00edzt\u0171r\u0151" in out
    assert "\u00f0\u0178" not in out
    assert not any(ord(c) > 0xFFFF for c in out)
    assert "ArrowDown" in out
    assert "?path=" not in out
    assert '<section id="up" class="glass">' in out and "last refreshed" in out.lower()
    assert re.search(r'data-refreshed-ms="\d+"', out)
    assert "--:--" in out
    assert "Blue Horizon" not in out
    assert "$contentdir" not in out


def test_browse_to_play_chain(media_folder):
    _, _, root = route("/browse", media_folder)
    folder_id = re.search(r'<a href="/browse/(\d+)" class="row', root).group(1)
    status, _, listing = route(f"/browse/{folder_id}", media_folder)
    assert status == 200
    assert listing.count('class="row"') == 2
    assert listing.count('<i class="dv"></i>') == 1
    play_id = re.search(r'href="/play/(\d+)"', listing).group(1)
    status, _, page = route(f"/play/{play_id}", media_folder)
    assert status == 200
    assert "<video" in page and "class=\"media-player\"" in page
    assert 'id="up-back"' in page
    assert "id=\"player-play\"" in page and "id=\"player-seek\"" in page
    assert "player-next" in page and "player-prev" in page
    assert " controls" not in page
    assert f'src="/media/{play_id}.mp4"' in page


def test_web_content_template_is_embedded_and_route_renderer_is_separate():
    template = (Path(__file__).resolve().parents[1] / "web_content.html").read_text(encoding="utf-8")
    content_directory = (SRC / "contentdirectory.cpp").read_text(encoding="utf-8")
    web_content = (SRC / "web_content.cpp").read_text(encoding="utf-8")
    cmake = (Path(__file__).resolve().parents[1] / "CMakeLists.txt").read_text(encoding="utf-8")

    assert '<section id="up" class="glass">' in template
    assert '<div class="panel-clip">' in template
    assert '<div class="queue">' in template
    assert 'class="row"' in template and "$content1" in template and "$content2" in template
    assert "$contentdir" in template and template.count('class="row"') == 1
    assert template.count('class="dv"') == 1
    assert "Blue Horizon" not in template
    assert not re.search(r'class="row r[1-5]|\.r[1-5]|\.d[1-4]', template)
    assert "data-uxp-preview-bridge" not in template
    assert "kWebPageStyle" not in content_directory
    assert "HandleWebRoute" in content_directory and "WebContent" in content_directory
    assert "RenderBrowsePage" in web_content and "RenderPlayerPage" in web_content
    assert "web_content.cpp" in cmake and "web_content_template.h.in" in cmake


def test_unknown_web_routes(media_folder):
    assert route("/browse/999999999", media_folder)[0] == 404
    assert route("/play/0", media_folder)[0] == 404
    assert route("/browse/abc", media_folder)[0] == 0


def test_device_page_points_at_browse():
    out = run(["--print-device-description", "192.168.1.68:8200"])
    assert "<presentationURL>http://192.168.1.68:8200/browse</presentationURL>" in out


@pytest.mark.parametrize("name", ["config.cpp", "posix_config.cpp"])
def test_presentation_url_default_is_browse(name):
    text = (SRC / name).read_text(encoding="utf-8", errors="replace")
    assert 'presentationUrl(L"/browse")' in text


# offline local access

def allowed(whitelist, ip):
    return run(["--print-ip-allowed", whitelist, ip]).strip()


def test_whitelist_never_blocks_loopback():
    assert allowed("192.168.1.5", "127.0.0.1") == "1"
    assert allowed("192.168.1.5", "::1") == "1"


def test_whitelist_still_blocks_other_hosts():
    assert allowed("192.168.1.5", "10.0.0.9") == "0"
    assert allowed("192.168.1.5", "192.168.1.5") == "1"
    assert allowed("", "10.0.0.9") == "1"


# share own folder popup decision

@pytest.mark.parametrize("args,expected", [
    (["0", "0", "1"], "1"),
    (["1", "0", "1"], "0"),
    (["0", "1", "1"], "0"),
    (["0", "0", "0"], "0"),
])
def test_share_policy_truth_table(args, expected):
    assert run(["--print-should-offer-share-folder", *args]).strip() == expected


def test_loopback_endpoint_is_built():
    out = run(["--print-loopback-endpoint", "8200"])
    assert "ok=1" in out
    assert "address=127.0.0.1" in out
    assert "location=http://127.0.0.1:8200/description.xml" in out


def test_loopback_ssdp_wiring_is_in_the_sources():
    common = (SRC / "server_common.cpp").read_text(encoding="utf-8", errors="replace")
    assert common.count("StartLoopbackSsdp(") == 3
    for name in ["server.cpp", "posix_server.cpp"]:
        text = (SRC / name).read_text(encoding="utf-8", errors="replace")
        assert text.count("StartLoopbackSsdp(cfg)") == 1
    # leaving standby must stop the loopback instance first
    assert "loopback only SSDP is still running" in common


# a linux network namespace has only lo so this is a real offline machine
# the probe script runs inside it brings lo up starts the server and sends an msearch

OFFLINE_PROBE = r'''
import fcntl, signal, socket, struct, subprocess, sys, time, urllib.request
binary, source, port = sys.argv[1], sys.argv[2], sys.argv[3]
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
flags = struct.unpack("16sh", fcntl.ioctl(sock, 0x8913, struct.pack("16sh", b"lo", 0)))[1]
fcntl.ioctl(sock, 0x8914, struct.pack("16sh", b"lo", flags | 1))
server = subprocess.Popen([binary, "--foreground", "--port", port, "--source", source],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    location = None
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    probe.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton("127.0.0.1"))
    probe.bind(("127.0.0.1", 0))
    probe.settimeout(1)
    search = ("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
              "MAN: \"ssdp:discover\"\r\nMX: 1\r\n"
              "ST: urn:schemas-upnp-org:device:MediaServer:1\r\n\r\n").encode()
    deadline = time.time() + 30
    while time.time() < deadline and location is None:
        probe.sendto(search, ("239.255.255.250", 1900))
        try:
            data, _ = probe.recvfrom(4096)
        except socket.timeout:
            continue
        for line in data.decode("utf-8", "replace").split("\r\n"):
            if line.lower().startswith("location:"):
                location = line.split(":", 1)[1].strip()
    print("LOCATION=" + str(location))
    if location:
        print("DESCRIPTION=" + str(urllib.request.urlopen(location, timeout=5).status))
        base = location.rsplit("/", 1)[0]
        print("BROWSE=" + str(urllib.request.urlopen(base + "/browse", timeout=5).status))
finally:
    server.send_signal(signal.SIGTERM)
    try:
        server.wait(timeout=10)
    except subprocess.TimeoutExpired:
        server.kill()
'''


@pytest.mark.posix_only
@pytest.mark.skipif(sys.platform != "linux", reason="needs a linux network namespace")
def test_discoverable_on_loopback_with_no_network(tmp_path, media_folder):
    if shutil.which("unshare") is None:
        pytest.skip("unshare is not installed")
    if subprocess.run(["unshare", "-rn", "true"], capture_output=True).returncode != 0:
        pytest.skip("network namespaces are not allowed here")
    script = tmp_path / "offline_probe.py"
    script.write_text(OFFLINE_PROBE, encoding="utf-8")
    port = "18200"
    result = subprocess.run(
        ["unshare", "-rn", sys.executable, str(script), str(BINARY), str(media_folder), port],
        capture_output=True, env=ENV, timeout=90)
    out = result.stdout.decode("utf-8", errors="replace")
    assert f"LOCATION=http://127.0.0.1:{port}/description.xml" in out, out
    assert "DESCRIPTION=200" in out, out
    assert "BROWSE=200" in out, out
