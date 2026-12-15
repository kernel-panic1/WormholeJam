#include "JamSavedState.h"

#include <cstdint>
#include <sstream>

namespace wormhole::jam::saved {

std::string header(const char* magic, int version) { return std::string(magic) + ' ' + std::to_string(version) + '\n'; }

bool readLines(const std::string& saved, const char* magic, const std::function<void(const std::string&, const std::string&)>& field) {
  if (saved.size() > kMaxSaved) return false;
  std::istringstream in(saved);
  std::string line;
  if (!std::getline(in, line) || line.rfind(magic, 0) != 0) return false;
  // The word alone, or followed by its version: "wormhole-jam" is not "wormhole-jamx".
  const size_t after = std::string(magic).size();
  if (line.size() > after && line[after] != ' ' && line[after] != '\r') return false;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    field(line.substr(0, eq), line.substr(eq + 1));
  }
  return true;
}

bool readSwitch(const std::string& value, bool& out) {
  if (value != "0" && value != "1") return false;
  out = value == "1";
  return true;
}

bool validTrack(const std::string& id) {
  // Count UTF-8 code points, refusing a malformed sequence and the controls
  // U+0000-U+001F and U+007F, as `TRACK_ID`'s /^[^\u0000-\u001f\u007f]{1,32}$/u.
  size_t points = 0;
  for (size_t i = 0; i < id.size();) {
    const auto c = static_cast<std::uint8_t>(id[i]);
    int len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
    if (len == 0 || i + len > id.size()) return false;
    for (int k = 1; k < len; ++k)
      if ((static_cast<std::uint8_t>(id[i + k]) >> 6) != 0x2) return false;
    if (len == 1 && (c < 0x20 || c == 0x7F)) return false;
    i += len;
    ++points;
  }
  return points >= 1 && points <= 32;
}

std::string notesText(int notes) {
  // A value out of range written as the default, every channel.
  return notes == 0 ? std::string("off") : notes >= 1 && notes <= 16 ? std::to_string(notes) : std::string("all");
}

bool readNotes(const std::string& value, int& out) {
  if (value == "all") out = -1;
  else if (value == "off") out = 0;
  else if (value.size() <= 2 && !value.empty() && value.find_first_not_of("0123456789") == std::string::npos && value[0] != '0') {
    const int ch = std::stoi(value);
    if (ch < 1 || ch > 16) return false;
    out = ch;
  } else return false;
  return true;
}

}  // namespace wormhole::jam::saved
