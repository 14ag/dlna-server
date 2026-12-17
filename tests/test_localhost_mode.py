from pathlib import Path
import os
import re
import socket
import subprocess
import time
import urllib.request



ROOT = Path(__file__).resolve().parent.parent


def run(binary, *args):
    env = os.environ.copy()
    env["DLNA_SERVER_SKIP_FIREWALL"] = "1"
    return subprocess.run([str(binary), *args], capture_output=True, text=True, timeout=60, env=env)


def test_force_localhost_flag_is_supported_by_both_entrypoints():
    for name in ("main.cpp", "posix_main.cpp"):
        text = (ROOT / "src" / name).read_text(encoding="utf-8")
        assert '"--force-localhost"' in text
        assert "ForceNoNetworkEndpointsForTest().store(true)" in text


def test_force_localhost_flag_starts_local_server(dlna_binary, tmp_path):
    source = tmp_path / "media"
    source.mkdir()
    (source / "clip.mp4").write_bytes(b"x")
    port = 19327
    env = os.environ.copy()
    env["DLNA_SERVER_SKIP_FIREWALL"] = "1"
    process = subprocess.Popen(
        [str(dlna_binary), "--force-localhost", "--headless", "--source", str(source), "--port", str(port)],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        env=env,
    )
    try:
        probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        probe.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton("127.0.0.1"))
        probe.bind(("127.0.0.1", 0))
        probe.settimeout(1)
        search = (
            "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
            "MAN: \"ssdp:discover\"\r\nMX: 1\r\n"
            "ST: urn:schemas-upnp-org:device:MediaServer:1\r\n\r\n"
        ).encode()
        location = None
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline and process.poll() is None and location is None:
            probe.sendto(search, ("239.255.255.250", 1900))
            try:
                response, _ = probe.recvfrom(4096)
            except socket.timeout:
                continue
            for line in response.decode("utf-8", "replace").split("\r\n"):
                if line.lower().startswith("location:"):
                    candidate = line.split(":", 1)[1].strip()
                    if f":{port}/description.xml" in candidate:
                        location = candidate
        assert location is not None
        assert urllib.request.urlopen(location, timeout=5).status == 200
        assert f":{port}/description.xml" in location
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
        probe.close()


def test_dynamic_loopback_ssdp_uses_default_multicast_route_only():
    header = (ROOT / "src" / "ssdp.h").read_text(encoding="utf-8")
    common = (ROOT / "src" / "server_common.cpp").read_text(encoding="utf-8")
    win = (ROOT / "src" / "ssdp.cpp").read_text(encoding="utf-8")
    posix = (ROOT / "src" / "posix_ssdp.cpp").read_text(encoding="utf-8")
    assert "useDefaultMulticastRouteForLoopback" in header
    assert "Start(loopback, cfg.port, cfg.serverName, cfg.deviceUUID," in common
    assert "false, useDefaultMulticastRoute" in common
    assert "m_useDefaultMulticastRouteForLoopback && IsLoopbackEndpoint(endpoint)" in win
    assert "m_useDefaultMulticastRouteForLoopback && IsLoopbackEndpoint(endpoint)" in posix
    assert re.search(
        r"if\s*\(\s*!IsLoopbackEndpoint\(response\.endpoint\)\s*&&\s*!SetOutboundInterface",
        win,
    )
    assert re.search(r"if\s*\(\s*!IsLoopbackEndpoint\(response\.endpoint\)\s*\)", posix)


def test_force_localhost_flag_makes_discovery_report_no_endpoints(dlna_binary):
    assert run(dlna_binary, "--force-localhost", "--print-network-endpoint-count", "8200").stdout.strip() == "0"


def test_explicit_localhost_whitelist_aliases_select_loopback(dlna_binary, tmp_path):
    network_count = int(run(dlna_binary, "--print-network-endpoint-count", "8200").stdout.strip())
    assert network_count > 0
    mode = (ROOT / "src" / "network_mode.h").read_text(encoding="utf-8")
    assert 'token == L"localhost"' in mode
    assert 'token == L"127.0.0.1"' in mode
    assert 'token == L"127.1"' in mode
    for alias in ("localhost", "127.0.0.1", "127.1"):
        result = run(dlna_binary, "--source", str(tmp_path), "--print-localhost-setting-lifecycle", alias)
        assert "start-ok=1" in result.stdout
        assert "localhost=1" in result.stdout
        assert "endpoint=127.0.0.1" in result.stdout
        assert "healthy=1" in result.stdout
    for name in ("server.cpp", "posix_server.cpp"):
        text = (ROOT / "src" / name).read_text(encoding="utf-8")
        assert "IsLocalhostWhitelist(cfg.ipWhiteList)" in text
        assert "EnumerateLoopbackEndpoints(cfg.port, endpoints)" in text
    common = (ROOT / "src" / "server_common.cpp").read_text(encoding="utf-8")
    assert "if (m_localhostForced.load(std::memory_order_acquire)) return;" in common


def test_localhost_mode_ui_and_network_loss_dialog_behavior():
    ui = (ROOT / "src" / "server_ui_state.h").read_text(encoding="utf-8")
    assert "Server running (localhost mode)" in ui


def test_network_loss_has_no_information_dialog():
    for name in ("mainwindow.cpp", "gtk4_gui_main.cpp"):
        text = (ROOT / "src" / name).read_text(encoding="utf-8")
        assert "StandbyEnteredGuiText()" not in text


def test_proxy_is_disabled_in_ui_and_ignored_by_server_in_localhost_mode():
    for name in ("config.cpp", "posix_config.cpp"):
        text = (ROOT / "src" / name).read_text(encoding="utf-8")
        assert "proxyStreams && !IsLocalhostWhitelist(ipWhiteList) && !DLNAServer.IsStandbyMode()" in text
    assert "EnableWindow(GetDlgItem(hwndDlg, IDC_CHK_PROXY_STREAMS)" in (ROOT / "src" / "settingsdlg.cpp").read_text(encoding="utf-8")
    assert "gtk_widget_set_sensitive(g_proxyStreamsCheck" in (ROOT / "src" / "gtk4_gui_main.cpp").read_text(encoding="utf-8")
