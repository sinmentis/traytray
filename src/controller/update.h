// Pure logic for the one-click updater (docs/architecture.md, "Updates"). No Win32 I/O here so it is unit-tested.
#pragma once
#include <string>
#include <string_view>

namespace tt::update {

constexpr char kReleaseApiUrl[] = "https://api.github.com/repos/sinmentis/traytray/releases/latest";
constexpr char kAssetUrlPrefix[] = "https://github.com/sinmentis/traytray/releases/download/";
constexpr char kReleasesPageUrl[] = "https://github.com/sinmentis/traytray/releases/latest";

struct Version {
  int major = 0, minor = 0, patch = 0;
  std::string pre;  // "" for a stable release
};

// Accepts "2.3.0", "v2.3.0", "2.3.0-beta.1" and "2.3.0+build" (build metadata is ignored).
bool ParseVersion(std::string_view text, Version* out);
// <0 if a < b, 0 if equal, >0 if a > b (SemVer precedence; a pre-release sorts before its release).
int Compare(const Version& a, const Version& b);

struct Release {
  std::string version;   // without the leading "v"
  std::string notesUrl;  // html_url
  std::string zipName;   // TrayTray-<version>-win-x64.zip
  std::string zipUrl;
  std::string sumsUrl;   // SHA256SUMS.txt
};

// Parses a GitHub "get release" response. Rejects drafts, pre-releases and asset URLs outside assetPrefix.
bool ParseRelease(std::string_view json, std::string_view assetPrefix, Release* out, std::string* err);

// Finds the lowercase hex SHA-256 for fileName in a "sha256sum" style listing.
bool FindChecksum(std::string_view sums, std::string_view fileName, std::string* hex);

}  // namespace tt::update
