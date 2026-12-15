// The relay's words are JSON; so is the plugin's key store. A small value and
// a strict reader and writer for both, in plain C++17 with no JUCE, so the
// relay client, the key store and their tests share one and build anywhere
// (*The Jam Plugin joins the show* in docs/design/band-audio.md).
//
// Strict where it matters for a socket: a document nested past `kMaxDepth`,
// a lone surrogate, a control character in a string or trailing text is not
// read. An object keeps its members in the order they came, as JavaScript's
// `JSON.stringify` writes them.

#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace wormhole::jam {

class Json {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };
  using Members = std::vector<std::pair<std::string, Json>>;

  static constexpr int kMaxDepth = 32;

  Json() = default;
  Json(std::nullptr_t) {}
  Json(bool b) : type_(Type::Bool), bool_(b) {}
  Json(int n) : type_(Type::Number), number_(n) {}
  Json(double n) : type_(Type::Number), number_(n) {}
  Json(const char* s) : type_(Type::String), string_(s) {}
  Json(std::string s) : type_(Type::String), string_(std::move(s)) {}

  static Json array(std::vector<Json> items = {});
  static Json object(Members members = {});

  Type type() const { return type_; }
  bool isNull() const { return type_ == Type::Null; }
  bool isBool() const { return type_ == Type::Bool; }
  bool isNumber() const { return type_ == Type::Number; }
  bool isString() const { return type_ == Type::String; }
  bool isArray() const { return type_ == Type::Array; }
  bool isObject() const { return type_ == Type::Object; }

  // The value, or the fallback where it is another type.
  bool boolOr(bool fallback) const { return isBool() ? bool_ : fallback; }
  double numberOr(double fallback) const { return isNumber() ? number_ : fallback; }
  const std::string& stringOr(const std::string& fallback) const { return isString() ? string_ : fallback; }
  std::string str() const { return isString() ? string_ : std::string(); }
  const std::vector<Json>& items() const;
  const Members& members() const;

  // A member by name, or a null value where there is none or this is not an object.
  const Json& operator[](const std::string& name) const;
  bool has(const std::string& name) const;

  // Set a member (replacing one of the same name, else added last), or add an item.
  Json& set(const std::string& name, Json value);
  Json& push(Json value);

  // Compact, as `JSON.stringify` writes it: no spaces, integers without a
  // decimal point, `/` and non-ASCII left as they are.
  std::string dump() const;

  // A whole document, or nothing where it is not one.
  static std::optional<Json> parse(const std::string& text);

 private:
  Type type_ = Type::Null;
  bool bool_ = false;
  double number_ = 0;
  std::string string_;
  std::vector<Json> items_;
  Members members_;

  void dumpTo(std::string& out) const;
  friend class JsonReader;
};

}  // namespace wormhole::jam
