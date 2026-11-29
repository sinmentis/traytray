// Minimal JSON value, parser and serializer (UTF-8). Enough for config, ledger and IPC.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tt::json {

enum class Type { Null, Bool, Number, String, Array, Object };

class Value {
 public:
  Value() = default;
  Value(std::nullptr_t) {}
  Value(bool b) : type_(Type::Bool), b_(b) {}
  Value(int v) : type_(Type::Number), n_(v) {}
  Value(unsigned v) : type_(Type::Number), n_(v) {}
  Value(long v) : type_(Type::Number), n_(v) {}
  Value(unsigned long v) : type_(Type::Number), n_(v) {}
  Value(int64_t v) : type_(Type::Number), n_((double)v) {}
  Value(uint64_t v) : type_(Type::Number), n_((double)v) {}
  Value(double v) : type_(Type::Number), n_(v) {}
  Value(const char* s) : type_(Type::String), s_(s) {}
  Value(std::string s) : type_(Type::String), s_(std::move(s)) {}
  Value(std::string_view s) : type_(Type::String), s_(s) {}

  static Value MakeArray() { Value v; v.type_ = Type::Array; return v; }
  static Value MakeObject() { Value v; v.type_ = Type::Object; return v; }

  Type type() const { return type_; }
  bool IsNull() const { return type_ == Type::Null; }
  bool IsBool() const { return type_ == Type::Bool; }
  bool IsNumber() const { return type_ == Type::Number; }
  bool IsString() const { return type_ == Type::String; }
  bool IsArray() const { return type_ == Type::Array; }
  bool IsObject() const { return type_ == Type::Object; }

  bool AsBool(bool def = false) const { return type_ == Type::Bool ? b_ : def; }
  double AsNumber(double def = 0) const { return type_ == Type::Number ? n_ : def; }
  int64_t AsInt(int64_t def = 0) const { return type_ == Type::Number ? (int64_t)n_ : def; }
  const std::string& AsString() const;

  // Arrays
  const std::vector<Value>& Items() const { return a_; }
  void Push(Value v);
  // Objects (insertion order preserved)
  const std::vector<std::pair<std::string, Value>>& Members() const { return o_; }
  const Value* Find(std::string_view key) const;
  const Value& Get(std::string_view key) const;  // null if missing
  Value& operator[](std::string_view key);         // insert-or-get; null becomes object
  size_t Size() const { return type_ == Type::Array ? a_.size() : o_.size(); }

  std::string Dump() const;
  void DumpTo(std::string& out) const;

  bool operator==(const Value& o) const;

 private:
  Type type_ = Type::Null;
  bool b_ = false;
  double n_ = 0;
  std::string s_;
  std::vector<Value> a_;
  std::vector<std::pair<std::string, Value>> o_;
};

bool Parse(std::string_view text, Value* out, std::string* err = nullptr);
void EscapeString(std::string_view s, std::string& out);

}  // namespace tt::json
