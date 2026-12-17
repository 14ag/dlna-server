import subprocess
from pathlib import Path

import pytest


SRC = Path(__file__).resolve().parents[1] / "src"


CASES = [
    ("ftp://user:secret@host/a.mp3", "ftp://[redacted]@host/a.mp3"),
    ("https://user@host:8443/p/a.m3u8", "https://[redacted]@host:8443/p/a.m3u8"),
    ("http://host/a.mp3", "http://host/a.mp3"),
    ("http://host/p?x=a@b", "http://host/p?x=a@b"),
    (r"D:\Media\a.mkv", r"D:\Media\a.mkv"),
]


@pytest.mark.parametrize("raw,expected", CASES)
def test_redact_url_for_log_hook(dlna_binary, raw, expected):
    result = subprocess.run(
        [dlna_binary, "--print-redact-url-for-log", raw],
        capture_output=True,
        text=True,
        timeout=10,
    )
    assert result.returncode == 0, result.stderr
    assert result.stdout.strip() == expected


@pytest.mark.parametrize("filename,marker", [
    ("httpserver.cpp", "HTTP media request"),
    ("posix_httpserver.cpp", "HTTP media request"),
    ("media_sources_common.cpp", "Skipping missing source"),
])
def test_url_log_lines_are_redacted(filename, marker):
    lines = [
        line for line in (SRC / filename).read_text(encoding="utf-8").splitlines()
        if marker in line and "LogPrint" in line
    ]
    assert lines, f"log line {marker!r} not found in {filename}"
    assert all("RedactUrlForLog(" in line for line in lines)
