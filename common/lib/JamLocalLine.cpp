#include "JamLocalLine.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <random>
#include <sstream>
#include <system_error>

namespace wormhole::jam::line {

namespace {

std::string lower(std::string text) {
  for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

std::string trim(const std::string& text) {
  const auto a = text.find_first_not_of(" \t");
  if (a == std::string::npos) return {};
  const auto b = text.find_last_not_of(" \t\r");
  return text.substr(a, b - a + 1);
}

bool allDigits(const std::string& text) {
  return !text.empty() && text.size() <= 5 && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// An IPv4 address in a private range (10/8, 172.16/12, 192.168/16).
bool privateIpv4(const std::string& host) {
  int parts[4];
  std::size_t at = 0;
  for (int i = 0; i < 4; ++i) {
    const auto end = i < 3 ? host.find('.', at) : host.size();
    if (end == std::string::npos) return false;
    const auto part = host.substr(at, end - at);
    if (!allDigits(part) || part.size() > 3) return false;
    parts[i] = std::stoi(part);
    if (parts[i] > 255) return false;
    at = end + 1;
  }
  return parts[0] == 10 || (parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31) || (parts[0] == 192 && parts[1] == 168);
}

// SHA-1 (FIPS 180-1), for the handshake's accept alone.
std::array<std::uint8_t, 20> sha1(const std::string& text) {
  std::uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
  std::string data = text;
  const std::uint64_t bits = static_cast<std::uint64_t>(text.size()) * 8u;
  data.push_back(static_cast<char>(0x80));
  while (data.size() % 64 != 56) data.push_back('\0');
  for (int i = 7; i >= 0; --i) data.push_back(static_cast<char>((bits >> (i * 8)) & 0xFF));
  const auto rol = [](std::uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
  for (std::size_t chunk = 0; chunk < data.size(); chunk += 64) {
    std::uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
      w[i] = 0;
      for (int b = 0; b < 4; ++b) w[i] = (w[i] << 8) | static_cast<std::uint8_t>(data[chunk + i * 4 + b]);
    }
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; ++i) {
      std::uint32_t f, k;
      if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999u;
      else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1u;
      else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDCu;
      else f = b ^ c ^ d, k = 0xCA62C1D6u;
      const std::uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d, d = c, c = rol(b, 30), b = a, a = t;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
  }
  std::array<std::uint8_t, 20> out{};
  for (int i = 0; i < 5; ++i)
    for (int b = 0; b < 4; ++b) out[static_cast<std::size_t>(i * 4 + b)] = static_cast<std::uint8_t>(h[i] >> (24 - b * 8));
  return out;
}

std::string base64(const std::uint8_t* bytes, std::size_t size) {
  static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (std::size_t i = 0; i < size; i += 3) {
    std::uint32_t v = static_cast<std::uint32_t>(bytes[i]) << 16;
    if (i + 1 < size) v |= static_cast<std::uint32_t>(bytes[i + 1]) << 8;
    if (i + 2 < size) v |= bytes[i + 2];
    out.push_back(table[(v >> 18) & 63]);
    out.push_back(table[(v >> 12) & 63]);
    out.push_back(i + 1 < size ? table[(v >> 6) & 63] : '=');
    out.push_back(i + 2 < size ? table[v & 63] : '=');
  }
  return out;
}

std::string refusal(int status, const char* why) {
  std::ostringstream out;
  out << "HTTP/1.1 " << status << " " << why << "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  return out.str();
}

template <typename T>
Read<T> fail(std::string why) {
  Read<T> out;
  out.error = std::move(why);
  return out;
}

}  // namespace

bool validToken(const std::string& token) {
  return token.size() == 32 && std::all_of(token.begin(), token.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::string loadOrMakeToken(const std::filesystem::path& file) {
  {
    std::ifstream in(file);
    std::string token;
    if (in && std::getline(in, token) && validToken(trim(token))) return trim(token);
  }
  std::random_device random;
  static const char* hex = "0123456789abcdef";
  std::string token;
  for (int i = 0; i < 32; ++i) token.push_back(hex[random() & 15u]);
  std::error_code error;
  std::filesystem::create_directories(file.parent_path(), error);
  const auto temp = file.string() + ".tmp";
  {
    std::ofstream out(temp, std::ios::trunc);
    if (!out) return {};
    out << token << "\n";
    if (!out) return {};
  }
  std::filesystem::rename(temp, file, error);
  if (error) return {};
  // Another program may have written its own at the same moment: the file's is the one.
  std::ifstream in(file);
  std::string kept;
  return in && std::getline(in, kept) && validToken(trim(kept)) ? trim(kept) : std::string();
}

bool originAllowed(const std::string& origin) {
  for (const char* hosted : kHostedOrigins)
    if (origin == hosted) return true;
  const auto scheme = origin.find("://");
  if (scheme == std::string::npos) return false;
  const auto protocol = origin.substr(0, scheme);
  if (protocol != "http" && protocol != "https") return false;
  const auto rest = origin.substr(scheme + 3);
  if (rest.empty() || rest.find_first_of("/?#@") != std::string::npos) return false;
  // Host and port; an IPv6 host in brackets.
  std::string host, port;
  if (rest[0] == '[') {
    const auto close = rest.find(']');
    if (close == std::string::npos) return false;
    host = rest.substr(0, close + 1);
    const auto after = rest.substr(close + 1);
    if (!after.empty()) {
      if (after[0] != ':') return false;
      port = after.substr(1);
    }
  } else {
    const auto colon = rest.find(':');
    host = rest.substr(0, colon);
    if (colon != std::string::npos) port = rest.substr(colon + 1);
  }
  if (host.empty() || lower(host) != host) return false;
  if (!port.empty() && !allDigits(port)) return false;
  // A URL's origin leaves a scheme's own port out, and a port of 0s is not one a page has.
  const bool defaultPort = (protocol == "http" && port == "80") || (protocol == "https" && port == "443");
  if (defaultPort || (!port.empty() && ((port[0] == '0' && port.size() > 1) || std::stoi(port) > 65535))) return false;
  if (host == "localhost" || host == "127.0.0.1" || host == "[::1]") return true;
  return protocol == "https" && privateIpv4(host) && (port == "8760" || port == "8791");
}

std::string acceptOf(const std::string& key) {
  const auto digest = sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
  return base64(digest.data(), digest.size());
}

Upgrade readUpgrade(const std::string& bytes) {
  Upgrade out;
  const auto end = bytes.find("\r\n\r\n");
  if (end == std::string::npos) {
    if (bytes.size() > kMaxRequest) {
      out.state = Upgrade::State::Refused;
      out.response = refusal(431, "Request Header Fields Too Large");
    }
    return out;
  }
  out.used = end + 4;
  std::istringstream lines(bytes.substr(0, end));
  std::string line;
  std::getline(lines, line);
  const bool get = line.rfind("GET ", 0) == 0 && line.find(" HTTP/1.1") != std::string::npos;
  std::string upgrade, key, version;
  bool hasOrigin = false;
  while (std::getline(lines, line)) {
    const auto colon = line.find(':');
    if (colon == std::string::npos) continue;
    const auto name = lower(trim(line.substr(0, colon)));
    const auto value = trim(line.substr(colon + 1));
    if (name == "upgrade") upgrade = lower(value);
    else if (name == "sec-websocket-key") key = value;
    else if (name == "sec-websocket-version") version = value;
    else if (name == "origin") hasOrigin = true, out.origin = value;
  }
  out.state = Upgrade::State::Refused;
  if (!get || upgrade != "websocket" || key.size() != 24 || version != "13") {
    out.response = refusal(400, "Bad Request");
    return out;
  }
  // A browser always says its page's origin; a program with none is let in by its token, said in its hello.
  if (hasOrigin && !originAllowed(out.origin)) {
    out.response = refusal(403, "Forbidden");
    return out;
  }
  out.state = Upgrade::State::Ok;
  out.response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                 acceptOf(key) + "\r\n\r\n";
  return out;
}

FrameRead readFrame(std::string& buffer, Frame& out) {
  if (buffer.size() < 2) return FrameRead::Need;
  const auto byte = [&](std::size_t i) { return static_cast<std::uint8_t>(buffer[i]); };
  const bool fin = (byte(0) & 0x80) != 0;
  const int opcode = byte(0) & 0x0F;
  if ((byte(0) & 0x70) != 0) return FrameRead::Bad;  // no extensions were agreed
  const bool masked = (byte(1) & 0x80) != 0;
  if (!masked) return FrameRead::Bad;  // a client's frames are masked
  std::uint64_t size = byte(1) & 0x7F;
  std::size_t at = 2;
  if (size == 126) {
    if (buffer.size() < 4) return FrameRead::Need;
    size = (static_cast<std::uint64_t>(byte(2)) << 8) | byte(3);
    at = 4;
  } else if (size == 127) {
    if (buffer.size() < 10) return FrameRead::Need;
    size = 0;
    for (int i = 0; i < 8; ++i) size = (size << 8) | byte(2 + static_cast<std::size_t>(i));
    at = 10;
  }
  if (size > kMaxPayload || !fin || opcode == 0) return FrameRead::Bad;
  if (buffer.size() < at + 4 + size) return FrameRead::Need;
  const std::uint8_t mask[4] = {byte(at), byte(at + 1), byte(at + 2), byte(at + 3)};
  at += 4;
  out.opcode = opcode;
  out.fin = fin;
  out.payload.assign(buffer, at, static_cast<std::size_t>(size));
  for (std::size_t i = 0; i < out.payload.size(); ++i) out.payload[i] = static_cast<char>(static_cast<std::uint8_t>(out.payload[i]) ^ mask[i & 3]);
  buffer.erase(0, at + static_cast<std::size_t>(size));
  return FrameRead::Got;
}

std::string writeFrame(int opcode, const std::string& payload) {
  std::string out;
  out.push_back(static_cast<char>(0x80 | (opcode & 0x0F)));
  const auto size = payload.size();
  if (size < 126) {
    out.push_back(static_cast<char>(size));
  } else if (size < 65536) {
    out.push_back(static_cast<char>(126));
    out.push_back(static_cast<char>((size >> 8) & 0xFF));
    out.push_back(static_cast<char>(size & 0xFF));
  } else {
    out.push_back(static_cast<char>(127));
    for (int i = 7; i >= 0; --i) out.push_back(static_cast<char>((static_cast<std::uint64_t>(size) >> (i * 8)) & 0xFF));
  }
  return out + payload;
}

std::string writeClose(int code) {
  std::string payload;
  payload.push_back(static_cast<char>((code >> 8) & 0xFF));
  payload.push_back(static_cast<char>(code & 0xFF));
  return writeFrame(kClose, payload);
}

Read<Give> giveOf(const Json& message) {
  if (message["type"].str() != "give") return fail<Give>("line: not a give");
  const auto relay = relayBaseOf(message["relay"].str());
  if (!relay || relay.value->empty()) return fail<Give>("line: a give names the show's relay");
  const auto& roomValue = message["room"];
  if (!roomValue.isString() || !validRoom(roomValue.str())) return fail<Give>("line: the show's name is not one the relay takes");
  Give give;
  give.relay = *relay.value;
  give.room = roomValue.str();
  const auto& code = message["code"];
  if (!code.isNull() && !(code.isString() && code.str().empty())) {
    if (!code.isString()) return fail<Give>("line: a code is text");
    const auto read = readCode(code.str());
    if (!read) return fail<Give>(read.error);
    give.code = *read.value;
  }
  Read<Give> out;
  out.value = give;
  return out;
}

Json hereOf(const std::string& program, const std::string& version, const RelayClient::Status& status, const KeyStore& store,
            bool left) {
  auto keys = Json::array();
  for (const auto& [relay, entry] : store.relays) {
    if (!entry.key) continue;
    keys.push(Json::object({{"relay", relay}, {"id", entry.key->id}, {"name", entry.key->name}, {"conducts", entry.key->conductor}}));
  }
  return Json::object({{"type", "here"},
                       {"v", kVersion},
                       {"program", program},
                       {"version", version},
                       {"phase", phaseName(status.phase)},
                       {"relay", status.relay},
                       {"room", status.room},
                       {"words", status.words},
                       {"left", left},
                       {"keys", keys}});
}

}  // namespace wormhole::jam::line
