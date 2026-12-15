#include "JamInvite.h"

#include <cctype>
#include <vector>

namespace wormhole::jam {

const char* const kHostedRelay = "https://wormhole-relay.kp1-wormhole.workers.dev";
const char* const kHostedOrigins[kHostedOriginCount] = {"https://wormhole.kp1.dev", "https://kernel-panic1.github.io",
                                                        "https://dreamwalkers.kp1.dev"};

namespace {

constexpr const char* kAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
constexpr size_t kCodeChars = 12;

std::string lower(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

// `cleanCode` in core/paircode.js: upper case, no spaces or dashes, O as 0, I and L as 1.
std::string cleanCode(const std::string& text) {
  std::string out;
  for (const char ch : text) {
    const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (std::isspace(static_cast<unsigned char>(c)) || c == '-') continue;
    out += c == 'O' ? '0' : (c == 'I' || c == 'L') ? '1' : c;
  }
  return out;
}

char checkChar(const std::vector<int>& digits) {
  int sum = 0;
  for (size_t i = 0; i < digits.size(); ++i) sum += static_cast<int>(i + 1) * digits[i];
  return kAlphabet[sum % 31];
}

int hexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Percent-decoding; `plus` reads + as a space, as a query's values are read.
std::string decode(const std::string& s, bool plus) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && hexDigit(s[i + 1]) >= 0 && hexDigit(s[i + 2]) >= 0) {
      out += static_cast<char>(hexDigit(s[i + 1]) * 16 + hexDigit(s[i + 2]));
      i += 2;
    } else if (plus && s[i] == '+') {
      out += ' ';
    } else {
      out += s[i];
    }
  }
  return out;
}

// An address as far as the plugin reads one: what WHATWG's URL gives for the
// http(s) and ws(s) schemes it is handed.
struct Url {
  std::string scheme;    // lower case, without the colon
  std::string host;      // lower case, with `:port` unless it is the scheme's default
  std::string hostname;  // lower case, without the port; an IPv6 address in brackets
  std::string path;      // "/" at least
  std::string query;     // without the `?`
  std::string fragment;  // without the `#`
  std::string origin() const { return scheme + "://" + host; }
};

std::optional<Url> parseUrl(const std::string& text) {
  const size_t colon = text.find("://");
  if (colon == std::string::npos || colon == 0) return std::nullopt;
  Url url;
  url.scheme = lower(text.substr(0, colon));
  for (const char c : url.scheme)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '.' || c == '-')) return std::nullopt;
  std::string rest = text.substr(colon + 3);
  const size_t hashAt = rest.find('#');
  if (hashAt != std::string::npos) {
    url.fragment = rest.substr(hashAt + 1);
    rest.resize(hashAt);
  }
  const size_t queryAt = rest.find('?');
  if (queryAt != std::string::npos) {
    url.query = rest.substr(queryAt + 1);
    rest.resize(queryAt);
  }
  const size_t slash = rest.find('/');
  std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
  url.path = slash == std::string::npos ? "/" : rest.substr(slash);
  const size_t at = authority.rfind('@');
  if (at != std::string::npos) authority = authority.substr(at + 1);
  std::string port;
  if (!authority.empty() && authority[0] == '[') {
    const size_t close = authority.find(']');
    if (close == std::string::npos) return std::nullopt;
    url.hostname = lower(authority.substr(0, close + 1));
    const std::string after = authority.substr(close + 1);
    if (!after.empty()) {
      if (after[0] != ':') return std::nullopt;
      port = after.substr(1);
    }
  } else {
    const size_t portAt = authority.find(':');
    url.hostname = lower(authority.substr(0, portAt));
    if (portAt != std::string::npos) port = authority.substr(portAt + 1);
  }
  if (url.hostname.empty()) return std::nullopt;
  for (const char c : url.hostname)
    if (std::isspace(static_cast<unsigned char>(c)) || c == '%' || c == '\\') return std::nullopt;
  for (const char c : port)
    if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
  if (port.size() > 5 || (!port.empty() && std::stoi(port) > 65535)) return std::nullopt;
  if (!port.empty()) port = std::to_string(std::stoi(port));
  const bool secure = url.scheme == "https" || url.scheme == "wss";
  const bool plain = url.scheme == "http" || url.scheme == "ws";
  const bool defaultPort = (secure && port == "443") || (plain && port == "80");
  url.host = url.hostname + (port.empty() || defaultPort ? "" : ":" + port);
  return url;
}

// `URLSearchParams.get`: the first value of `name`, or nothing.
std::optional<std::string> queryParam(const std::string& query, const std::string& name) {
  size_t start = 0;
  while (start <= query.size()) {
    size_t end = query.find('&', start);
    if (end == std::string::npos) end = query.size();
    const std::string pair = query.substr(start, end - start);
    if (!pair.empty()) {
      const size_t eq = pair.find('=');
      const std::string key = decode(pair.substr(0, eq), true);
      if (key == name) return eq == std::string::npos ? std::string() : decode(pair.substr(eq + 1), true);
    }
    start = end + 1;
  }
  return std::nullopt;
}

// `codeInHash`: `key=` at the fragment's start or after an `&`.
std::optional<std::string> codeInFragment(const std::string& fragment) {
  size_t at = 0;
  while ((at = fragment.find("key=", at)) != std::string::npos) {
    if (at == 0 || fragment[at - 1] == '&') {
      const size_t from = at + 4;
      const size_t end = fragment.find('&', from);
      const std::string value = fragment.substr(from, end == std::string::npos ? std::string::npos : end - from);
      if (!value.empty()) return decode(value, false);
    }
    at += 4;
  }
  return std::nullopt;
}

template <typename T>
Read<T> fail(std::string error) {
  Read<T> r;
  r.error = std::move(error);
  return r;
}

template <typename T>
Read<T> ok(T value) {
  Read<T> r;
  r.value = std::move(value);
  return r;
}

}  // namespace

bool validRoom(const std::string& room) {
  if (room.empty() || room.size() > 64) return false;
  for (const char c : room)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) return false;
  return true;
}

Read<std::string> readCode(const std::string& input) {
  const std::string text = cleanCode(input);
  if (text.size() != kCodeChars + 1)
    return fail<std::string>("A band key has " + std::to_string(kCodeChars + 1) + " characters; this has " + std::to_string(text.size()) + ".");
  std::vector<int> digits;
  for (size_t i = 0; i < kCodeChars; ++i) {
    const char* found = nullptr;
    for (const char* a = kAlphabet; *a; ++a)
      if (*a == text[i]) found = a;
    if (!found) return fail<std::string>(std::string("\"") + text[i] + "\" is not used in band keys.");
    digits.push_back(static_cast<int>(found - kAlphabet));
  }
  if (checkChar(digits) != text[kCodeChars]) return fail<std::string>("That key has a typo - check it against the one you were given.");
  std::string written;
  for (const int d : digits) written += kAlphabet[d];
  written += checkChar(digits);
  return ok(written.substr(0, 4) + "-" + written.substr(4, 4) + "-" + written.substr(8));
}

Read<std::string> relayBaseOf(const std::string& given) {
  const std::string text = trim(given);
  if (text.empty()) return ok(std::string());
  const auto url = parseUrl(text);
  if (!url) return fail<std::string>("the relay \"" + text + "\" is not an address (https://wormhole-relay.<you>.workers.dev)");
  std::string scheme;
  if (url->scheme == "https" || url->scheme == "wss") scheme = "wss";
  else if (url->scheme == "http" || url->scheme == "ws") scheme = "ws";
  else return fail<std::string>("the relay \"" + text + "\" is not http(s) or ws(s)");
  if (scheme == "ws" && url->hostname != "localhost" && url->hostname != "127.0.0.1" && url->hostname != "[::1]")
    return fail<std::string>("the relay \"" + text + "\": ws:// only to this machine; a deployed relay is https://");
  // The host again as a ws(s) address has it: the default port of the new scheme dropped.
  std::string path = url->path;
  while (!path.empty() && path.back() == '/') path.pop_back();
  if (path.size() >= 6 && path.compare(path.size() - 6, 6, "/relay") == 0) path.resize(path.size() - 6);
  return ok(scheme + "://" + url->host + path);
}

Read<Invite> inviteOf(const std::string& input) {
  const std::string text = trim(input);
  // A scheme first (`^[a-z][a-z0-9+.-]*:\/\/`, any case): a link; else a code.
  bool link = !text.empty() && std::isalpha(static_cast<unsigned char>(text[0]));
  if (link) {
    size_t i = 1;
    while (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '+' || text[i] == '.' || text[i] == '-')) ++i;
    link = text.compare(i, 3, "://") == 0;
  }
  if (!link) {
    auto code = readCode(text);
    if (!code) return fail<Invite>(code.error);
    return ok(Invite{*code.value, "", ""});
  }
  const auto url = parseUrl(text);
  if (!url) return fail<Invite>("That link is not an address.");
  if (url->scheme != "https" && url->scheme != "http") return fail<Invite>("A show's link starts with https://.");
  Invite invite;
  if (const auto hashed = codeInFragment(url->fragment)) {
    auto code = readCode(*hashed);
    if (!code) return fail<Invite>(code.error);
    invite.code = *code.value;
  }
  const auto room = queryParam(url->query, "room");
  if (room && !validRoom(*room)) return fail<Invite>("The show's name in that link is not one the relay takes.");
  if (invite.code.empty() && !room) return fail<Invite>("That link has no band key and no show in it.");
  invite.room = room.value_or("");
  const auto named = queryParam(url->query, "relay");
  std::string from;
  if (named && !named->empty()) {
    from = *named;
  } else {
    from = url->origin();
    for (const char* hosted : kHostedOrigins)
      if (from == hosted) from = kHostedRelay;
  }
  auto relay = relayBaseOf(from);
  if (!relay) return fail<Invite>(relay.error);
  invite.relay = *relay.value;
  return ok(invite);
}

std::string roomAddress(const std::string& relay, const std::string& room) { return relay + "/relay/" + room; }

}  // namespace wormhole::jam
