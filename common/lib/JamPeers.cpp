#include "JamPeers.h"

#include <cctype>
#include <cstdio>

namespace wormhole::jam {

namespace {

constexpr std::uint32_t kCookie = 0x2112A442;

bool isIpv4(const std::string& ip) {
  int parts = 0;
  size_t i = 0;
  while (i <= ip.size()) {
    size_t end = ip.find('.', i);
    if (end == std::string::npos) end = ip.size();
    const std::string part = ip.substr(i, end - i);
    if (part.empty() || part.size() > 3) return false;
    for (const char c : part)
      if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    if (part.size() > 1 && part[0] == '0') return false;  // as `IPV4`: no leading zero
    if (std::stoi(part) > 255) return false;
    ++parts;
    i = end + 1;
    if (end == ip.size()) break;
  }
  return parts == 4;
}

std::vector<int> ipv4Parts(const std::string& ip) {
  std::vector<int> out;
  size_t i = 0;
  while (i < ip.size()) {
    size_t end = ip.find('.', i);
    if (end == std::string::npos) end = ip.size();
    out.push_back(std::stoi(ip.substr(i, end - i)));
    i = end + 1;
  }
  return out;
}

bool privateV4(const std::vector<int>& p) {
  return p[0] == 10 || (p[0] == 172 && p[1] >= 16 && p[1] <= 31) || (p[0] == 192 && p[1] == 168) || (p[0] == 100 && p[1] >= 64 && p[1] <= 127);
}

// A host address worth saying: 0 a private IPv4, 1 another IPv4, 2 a global
// IPv6; -1 none (loopback, link-local, unspecified, multicast, a ULA's peers
// unreachable from another home anyway but kept as global's rank).
int rankOf(const std::string& ip) {
  if (ip.find(':') == std::string::npos) {
    const auto p = ipv4Parts(ip);
    if (p[0] == 127 || p[0] == 0 || (p[0] == 169 && p[1] == 254) || p[0] >= 224) return -1;
    return privateV4(p) ? 0 : 1;
  }
  if (ip == "::1" || ip == "::" || ip.rfind("fe8", 0) == 0 || ip.rfind("fe9", 0) == 0 || ip.rfind("fea", 0) == 0 || ip.rfind("feb", 0) == 0 || ip.rfind("ff", 0) == 0) return -1;
  return 2;
}

std::string ipv6Text(const std::uint8_t* b) {
  std::uint16_t g[8];
  for (int i = 0; i < 8; ++i) g[i] = static_cast<std::uint16_t>((b[2 * i] << 8) | b[2 * i + 1]);
  // RFC 5952: the longest run of two or more zero groups as `::`, the first if tied.
  int best = -1, bestLen = 0;
  for (int i = 0; i < 8;) {
    if (g[i] != 0) { ++i; continue; }
    int j = i;
    while (j < 8 && g[j] == 0) ++j;
    if (j - i > bestLen && j - i >= 2) { best = i; bestLen = j - i; }
    i = j;
  }
  std::string out;
  for (int i = 0; i < 8; ++i) {
    if (i == best) {
      out += "::";
      i += bestLen - 1;
      continue;
    }
    if (!out.empty() && out.back() != ':') out += ':';
    char buf[8];
    std::snprintf(buf, sizeof buf, "%x", g[i]);
    out += buf;
  }
  return out;
}

}  // namespace

std::optional<std::string> candidateIp(const std::string& ip) {
  if (isIpv4(ip)) return ip;
  if (ip.size() < 2 || ip.size() > 39 || ip.find(':') == std::string::npos) return std::nullopt;
  for (const char c : ip)
    if (!(std::isxdigit(static_cast<unsigned char>(c)) || c == ':')) return std::nullopt;
  // As `candidateIp`: halves around one `::`, groups of 1 to 4 digits, 8 without `::`, at most 7 with.
  const size_t dbl = ip.find("::");
  if (dbl != std::string::npos && ip.find("::", dbl + 1) != std::string::npos) return std::nullopt;
  std::vector<std::string> halves;
  if (dbl == std::string::npos) halves = {ip};
  else halves = {ip.substr(0, dbl), ip.substr(dbl + 2)};
  size_t groups = 0;
  for (const auto& half : halves) {
    if (half.empty()) continue;
    size_t i = 0;
    while (i <= half.size()) {
      size_t end = half.find(':', i);
      if (end == std::string::npos) end = half.size();
      const size_t len = end - i;
      if (len == 0 || len > 4) return std::nullopt;
      ++groups;
      if (end == half.size()) break;
      i = end + 1;
    }
  }
  if (dbl == std::string::npos ? groups != 8 : groups > 7) return std::nullopt;
  std::string out = ip;
  for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::vector<Candidate> candidatesOf(const std::vector<std::string>& lanIps, int port, const std::optional<Candidate>& mapped) {
  std::vector<Candidate> out;
  if (port < 1 || port > 65535) return out;
  for (int rank = 0; rank <= 2 && out.size() < kMaxHostCandidates; ++rank) {
    for (const auto& raw : lanIps) {
      if (out.size() >= kMaxHostCandidates) break;
      const auto ip = candidateIp(raw);
      if (!ip || rankOf(*ip) != rank) continue;
      const Candidate c{"host", *ip, port};
      bool seen = false;
      for (const auto& had : out) seen = seen || had == c;
      if (!seen) out.push_back(c);
    }
  }
  if (mapped && out.size() < kMaxCandidates) {
    const auto ip = candidateIp(mapped->ip);
    bool same = false;
    for (const auto& had : out) same = same || (ip && had.ip == *ip && had.port == mapped->port);
    if (ip && !same && mapped->port >= 1 && mapped->port <= 65535) out.push_back({"srflx", *ip, mapped->port});
  }
  return out;
}

Json candidatesJson(const std::vector<Candidate>& list) {
  Json out = Json::array();
  for (const auto& c : list) out.push(Json::object({{"kind", c.kind}, {"ip", c.ip}, {"port", c.port}}));
  return out;
}

std::vector<Candidate> candidatesFrom(const Json& list) {
  std::vector<Candidate> out;
  for (const auto& one : list.items()) {
    const auto ip = candidateIp(one["ip"].str());
    const double port = one["port"].numberOr(0);
    const std::string kind = one["kind"].str();
    if (!ip || port < 1 || port > 65535 || port != static_cast<int>(port)) continue;
    if (kind != "host" && kind != "srflx" && kind != "relay") continue;
    out.push_back({kind, *ip, static_cast<int>(port)});
  }
  return out;
}

std::optional<StunServer> stunServerOf(const std::string& uri) {
  if (uri.rfind("stun:", 0) != 0) return std::nullopt;
  std::string rest = uri.substr(5);
  StunServer server;
  if (!rest.empty() && rest[0] == '[') {
    const size_t close = rest.find(']');
    if (close == std::string::npos) return std::nullopt;
    server.host = rest.substr(1, close - 1);
    rest = rest.substr(close + 1);
    if (!rest.empty() && rest[0] != ':') return std::nullopt;
    if (!rest.empty()) rest = rest.substr(1);
    else rest.clear();
  } else {
    const size_t colon = rest.rfind(':');
    server.host = rest.substr(0, colon);
    rest = colon == std::string::npos ? "" : rest.substr(colon + 1);
  }
  if (server.host.empty()) return std::nullopt;
  if (!rest.empty()) {
    for (const char c : rest)
      if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
    if (rest.size() > 5) return std::nullopt;
    server.port = std::stoi(rest);
    if (server.port < 1 || server.port > 65535) return std::nullopt;
  }
  return server;
}

std::vector<std::uint8_t> stunRequest(const StunId& id) {
  std::vector<std::uint8_t> out = {0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xA4, 0x42};
  out.insert(out.end(), id.begin(), id.end());
  return out;
}

std::optional<Candidate> stunMapped(const std::uint8_t* b, size_t size, const StunId& id) {
  if (size < 20 || (b[0] & 0xC0) != 0) return std::nullopt;
  const unsigned type = static_cast<unsigned>((b[0] << 8) | b[1]);
  const size_t length = static_cast<size_t>((b[2] << 8) | b[3]);
  const std::uint32_t cookie = (static_cast<std::uint32_t>(b[4]) << 24) | (b[5] << 16) | (b[6] << 8) | b[7];
  if (type != 0x0101 || cookie != kCookie || length % 4 != 0 || 20 + length > size) return std::nullopt;
  for (int i = 0; i < 12; ++i)
    if (b[8 + i] != id[static_cast<size_t>(i)]) return std::nullopt;
  std::optional<Candidate> plain;
  for (size_t at = 20; at + 4 <= 20 + length;) {
    const unsigned attr = static_cast<unsigned>((b[at] << 8) | b[at + 1]);
    const size_t len = static_cast<size_t>((b[at + 2] << 8) | b[at + 3]);
    const std::uint8_t* v = b + at + 4;
    if (at + 4 + len > 20 + length) return std::nullopt;
    const bool xored = attr == 0x0020;
    if ((xored || attr == 0x0001) && len >= 8 && v[0] == 0) {
      const int family = v[1];
      int port = (v[2] << 8) | v[3];
      if (xored) port ^= 0x2112;
      Candidate c{"srflx", "", port};
      if (family == 0x01 && len == 8) {
        std::uint8_t a[4];
        for (int i = 0; i < 4; ++i) a[i] = static_cast<std::uint8_t>(v[4 + i] ^ (xored ? b[4 + i] : 0));
        char buf[16];
        std::snprintf(buf, sizeof buf, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
        c.ip = buf;
      } else if (family == 0x02 && len == 20) {
        std::uint8_t a[16];
        for (int i = 0; i < 16; ++i) a[i] = static_cast<std::uint8_t>(v[4 + i] ^ (xored ? b[4 + i] : 0));  // cookie, then the transaction id
        c.ip = ipv6Text(a);
      } else {
        c.ip.clear();
      }
      if (!c.ip.empty() && port > 0) {
        if (xored) return c;
        plain = c;
      }
    }
    at += 4 + ((len + 3) & ~static_cast<size_t>(3));
  }
  return plain;
}

}  // namespace wormhole::jam
