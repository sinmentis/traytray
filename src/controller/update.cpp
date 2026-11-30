#include "update.h"

#include <algorithm>
#include <cctype>

#include "json.h"

namespace tt::update {

namespace {

bool ParseNumber(std::string_view s, int* out) {
  if (s.empty() || s.size() > 9 || (s.size() > 1 && s[0] == '0')) return false;
  int v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + (c - '0');
  }
  *out = v;
  return true;
}

bool IsNumeric(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

int ComparePre(std::string_view a, std::string_view b) {
  if (a.empty() || b.empty()) return a.empty() == b.empty() ? 0 : a.empty() ? 1 : -1;
  for (;;) {
    size_t da = a.find('.'), db = b.find('.');
    std::string_view pa = a.substr(0, da), pb = b.substr(0, db);
    bool na = IsNumeric(pa), nb = IsNumeric(pb);
    int c = 0;
    if (na && nb) c = pa.size() != pb.size() ? (pa.size() < pb.size() ? -1 : 1) : pa.compare(pb);
    else if (na != nb) c = na ? -1 : 1;
    else c = pa.compare(pb);
    if (c) return c < 0 ? -1 : 1;
    if (da == std::string_view::npos || db == std::string_view::npos)
      return da == db ? 0 : da == std::string_view::npos ? -1 : 1;
    a.remove_prefix(da + 1);
    b.remove_prefix(db + 1);
  }
}

std::string Lower(std::string_view s) {
  std::string r(s);
  for (auto& c : r) c = (char)std::tolower((unsigned char)c);
  return r;
}

}  // namespace

bool ParseVersion(std::string_view s, Version* out) {
  if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.remove_prefix(1);
  if (size_t plus = s.find('+'); plus != std::string_view::npos) s = s.substr(0, plus);
  Version v;
  if (size_t dash = s.find('-'); dash != std::string_view::npos) {
    v.pre = std::string(s.substr(dash + 1));
    s = s.substr(0, dash);
    if (v.pre.empty()) return false;
  }
  size_t d1 = s.find('.');
  size_t d2 = d1 == std::string_view::npos ? d1 : s.find('.', d1 + 1);
  if (d2 == std::string_view::npos || s.find('.', d2 + 1) != std::string_view::npos) return false;
  if (!ParseNumber(s.substr(0, d1), &v.major) || !ParseNumber(s.substr(d1 + 1, d2 - d1 - 1), &v.minor) ||
      !ParseNumber(s.substr(d2 + 1), &v.patch))
    return false;
  *out = v;
  return true;
}

int Compare(const Version& a, const Version& b) {
  if (a.major != b.major) return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
  if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
  return ComparePre(a.pre, b.pre);
}

bool ParseRelease(std::string_view text, std::string_view assetPrefix, Release* out, std::string* err) {
  auto fail = [&](const char* m) {
    if (err) *err = m;
    return false;
  };
  json::Value v;
  if (!json::Parse(text, &v) || !v.IsObject()) return fail("release response is not a JSON object");
  if (v.Get("draft").AsBool() || v.Get("prerelease").AsBool()) return fail("latest release is a draft or pre-release");
  const std::string& tag = v.Get("tag_name").AsString();
  Version ver;
  if (!ParseVersion(tag, &ver) || !ver.pre.empty()) return fail("release tag is not a stable version");
  Release r;
  r.version = tag[0] == 'v' || tag[0] == 'V' ? tag.substr(1) : tag;
  r.notesUrl = v.Get("html_url").AsString();
  r.zipName = "TrayTray-" + r.version + "-win-x64.zip";
  for (const auto& a : v.Get("assets").Items()) {
    const std::string& name = a.Get("name").AsString();
    const std::string& url = a.Get("browser_download_url").AsString();
    if (url.compare(0, assetPrefix.size(), assetPrefix) != 0) continue;
    if (name == r.zipName) r.zipUrl = url;
    else if (name == "SHA256SUMS.txt") r.sumsUrl = url;
  }
  if (r.zipUrl.empty()) return fail("release has no TrayTray x64 package");
  if (r.sumsUrl.empty()) return fail("release has no SHA256SUMS.txt");
  *out = std::move(r);
  return true;
}

bool FindChecksum(std::string_view sums, std::string_view fileName, std::string* hex) {
  while (!sums.empty()) {
    size_t nl = sums.find('\n');
    std::string_view line = sums.substr(0, nl);
    sums = nl == std::string_view::npos ? std::string_view() : sums.substr(nl + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    size_t sp = line.find(' ');
    if (sp != 64) continue;
    std::string_view name = line.substr(sp);
    while (!name.empty() && (name[0] == ' ' || name[0] == '*')) name.remove_prefix(1);
    if (name != fileName) continue;
    std::string h = Lower(line.substr(0, 64));
    if (!std::all_of(h.begin(), h.end(), [](char c) { return std::isxdigit((unsigned char)c); })) return false;
    *hex = h;
    return true;
  }
  return false;
}

}  // namespace tt::update
