from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
POLICY = ROOT / "docs" / "Privacy.md"


def _identity():
    values = {}
    for line in (ROOT / "identity.env").read_text(encoding="utf-8").splitlines():
        if "=" in line and not line.startswith("#"):
            key, value = line.split("=", 1)
            values[key.strip()] = value.strip()
    return values


def test_policy_covers_persisted_data_and_privacy_topics():
    text = POLICY.read_text(encoding="utf-8")
    for needle in (
        "config.ini", "default.m3u", "media-cache.tsv", "debug.log",
        "Remove-NetFirewallRule", "dlna_server_14ag", "Retention and deletion",
        "Sharing on your network", "Remote sources", "Logs", "telemetry",
        "https://github.com/14ag/dlna-server/issues",
    ):
        assert needle.lower() in text.lower(), needle


def test_privacy_url_is_https_and_not_a_branch_url():
    url = _identity().get("DLNA_PRIVACY_URL", "")
    assert url.startswith("https://"), "DLNA_PRIVACY_URL missing or not https"
    assert "<" not in url and "PENDING" not in url.upper()
    assert "/blob/review/" not in url and "/tree/review/" not in url
    assert "/blob/main/" not in url


def test_winget_privacy_url_fragment_matches_identity():
    url = _identity()["DLNA_PRIVACY_URL"]
    fragment = (ROOT / "packaging" / "winget" /
                "defaultLocale.PrivacyUrl.yaml").read_text(encoding="utf-8")
    assert f"PrivacyUrl: {url}" in fragment.splitlines()


def test_every_repo_default_locale_manifest_has_privacy_url():
    url = _identity()["DLNA_PRIVACY_URL"]
    for manifest in (ROOT / "manifests").rglob("*.yaml"):
        text = manifest.read_text(encoding="utf-8")
        if "ManifestType: defaultLocale" in text or "ManifestType: singleton" in text:
            assert f"PrivacyUrl: {url}" in text.splitlines(), manifest
