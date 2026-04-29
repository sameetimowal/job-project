#include "json.h"

#include <cctype>
#include <fstream>
#include <sstream>

namespace json {

namespace {

class Parser {
 public:
  explicit Parser(const std::string& input) : input_(input) {}

  Value ParseDocument() {
    SkipWhitespace();
    Value value = ParseValue();
    SkipWhitespace();
    if (!IsAtEnd()) {
      throw Error("unexpected trailing characters");
    }
    return value;
  }

 private:
  const std::string& input_;
  std::size_t pos_ = 0;

  bool IsAtEnd() const { return pos_ >= input_.size(); }

  ParseError Error(const std::string& message) const {
    std::ostringstream out;
    out << "JSON parse error at position " << pos_ << ": " << message;
    return ParseError(out.str());
  }

  void SkipWhitespace() {
    while (!IsAtEnd() && std::isspace(static_cast<unsigned char>(input_[pos_]))) {
      ++pos_;
    }
  }

  char Peek() const {
    if (IsAtEnd()) {
      throw Error("unexpected end of input");
    }
    return input_[pos_];
  }

  char Advance() {
    char ch = Peek();
    ++pos_;
    return ch;
  }

  void Expect(char expected) {
    char actual = Advance();
    if (actual != expected) {
      std::ostringstream out;
      out << "expected '" << expected << "', found '" << actual << "'";
      throw Error(out.str());
    }
  }

  bool MatchLiteral(const std::string& literal) {
    if (input_.substr(pos_, literal.size()) == literal) {
      pos_ += literal.size();
      return true;
    }
    return false;
  }

  Value ParseValue() {
    SkipWhitespace();
    if (IsAtEnd()) {
      throw Error("expected a value");
    }

    switch (Peek()) {
      case '{':
        return ParseObject();
      case '[':
        return ParseArray();
      case '"':
        return Value(ParseString());
      case 't':
        if (MatchLiteral("true")) {
          return Value(true);
        }
        break;
      case 'f':
        if (MatchLiteral("false")) {
          return Value(false);
        }
        break;
      case 'n':
        if (MatchLiteral("null")) {
          return Value();
        }
        break;
      default:
        if (Peek() == '-' || std::isdigit(static_cast<unsigned char>(Peek()))) {
          return Value(ParseNumber());
        }
    }

    throw Error("invalid value");
  }

  Value ParseObject() {
    Expect('{');
    Value::Object object;
    SkipWhitespace();
    if (!IsAtEnd() && Peek() == '}') {
      Advance();
      return Value(std::move(object));
    }

    while (true) {
      SkipWhitespace();
      if (Peek() != '"') {
        throw Error("expected string key");
      }
      std::string key = ParseString();
      SkipWhitespace();
      Expect(':');
      SkipWhitespace();
      object.emplace(std::move(key), ParseValue());
      SkipWhitespace();
      if (Peek() == '}') {
        Advance();
        break;
      }
      Expect(',');
    }

    return Value(std::move(object));
  }

  Value ParseArray() {
    Expect('[');
    Value::Array array;
    SkipWhitespace();
    if (!IsAtEnd() && Peek() == ']') {
      Advance();
      return Value(std::move(array));
    }

    while (true) {
      array.push_back(ParseValue());
      SkipWhitespace();
      if (Peek() == ']') {
        Advance();
        break;
      }
      Expect(',');
      SkipWhitespace();
    }

    return Value(std::move(array));
  }

  std::string ParseString() {
    Expect('"');
    std::string result;

    while (true) {
      if (IsAtEnd()) {
        throw Error("unterminated string");
      }
      char ch = Advance();
      if (ch == '"') {
        break;
      }
      if (ch == '\\') {
        if (IsAtEnd()) {
          throw Error("unterminated escape sequence");
        }
        char escaped = Advance();
        switch (escaped) {
          case '"':
          case '\\':
          case '/':
            result.push_back(escaped);
            break;
          case 'b':
            result.push_back('\b');
            break;
          case 'f':
            result.push_back('\f');
            break;
          case 'n':
            result.push_back('\n');
            break;
          case 'r':
            result.push_back('\r');
            break;
          case 't':
            result.push_back('\t');
            break;
          default:
            throw Error("unsupported escape sequence");
        }
      } else {
        result.push_back(ch);
      }
    }

    return result;
  }

  double ParseNumber() {
    std::size_t start = pos_;
    if (Peek() == '-') {
      ++pos_;
    }
    while (!IsAtEnd() && std::isdigit(static_cast<unsigned char>(input_[pos_]))) {
      ++pos_;
    }
    if (!IsAtEnd() && input_[pos_] == '.') {
      ++pos_;
      while (!IsAtEnd() && std::isdigit(static_cast<unsigned char>(input_[pos_]))) {
        ++pos_;
      }
    }
    if (!IsAtEnd() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
      ++pos_;
      if (!IsAtEnd() && (input_[pos_] == '+' || input_[pos_] == '-')) {
        ++pos_;
      }
      while (!IsAtEnd() && std::isdigit(static_cast<unsigned char>(input_[pos_]))) {
        ++pos_;
      }
    }

    try {
      return std::stod(input_.substr(start, pos_ - start));
    } catch (const std::exception&) {
      throw Error("invalid number");
    }
  }
};

}  // namespace

Value::Value() : storage_(nullptr) {}

Value::Value(bool value) : storage_(value) {}

Value::Value(double value) : storage_(value) {}

Value::Value(std::string value) : storage_(std::move(value)) {}

Value::Value(Array value) : storage_(std::move(value)) {}

Value::Value(Object value) : storage_(std::move(value)) {}

Value::Type Value::type() const {
  switch (storage_.index()) {
    case 0:
      return Type::kNull;
    case 1:
      return Type::kBool;
    case 2:
      return Type::kNumber;
    case 3:
      return Type::kString;
    case 4:
      return Type::kArray;
    case 5:
      return Type::kObject;
    default:
      throw std::logic_error("invalid JSON value type");
  }
}

bool Value::isNull() const { return std::holds_alternative<std::nullptr_t>(storage_); }
bool Value::isBool() const { return std::holds_alternative<bool>(storage_); }
bool Value::isNumber() const { return std::holds_alternative<double>(storage_); }
bool Value::isString() const { return std::holds_alternative<std::string>(storage_); }
bool Value::isArray() const { return std::holds_alternative<Array>(storage_); }
bool Value::isObject() const { return std::holds_alternative<Object>(storage_); }

bool Value::asBool() const {
  if (!isBool()) {
    throw std::runtime_error("JSON value is not a bool");
  }
  return std::get<bool>(storage_);
}

double Value::asNumber() const {
  if (!isNumber()) {
    throw std::runtime_error("JSON value is not a number");
  }
  return std::get<double>(storage_);
}

const std::string& Value::asString() const {
  if (!isString()) {
    throw std::runtime_error("JSON value is not a string");
  }
  return std::get<std::string>(storage_);
}

const Value::Array& Value::asArray() const {
  if (!isArray()) {
    throw std::runtime_error("JSON value is not an array");
  }
  return std::get<Array>(storage_);
}

const Value::Object& Value::asObject() const {
  if (!isObject()) {
    throw std::runtime_error("JSON value is not an object");
  }
  return std::get<Object>(storage_);
}

bool Value::hasKey(const std::string& key) const {
  if (!isObject()) {
    return false;
  }
  return asObject().find(key) != asObject().end();
}

const Value& Value::at(const std::string& key) const {
  const auto& object = asObject();
  auto it = object.find(key);
  if (it == object.end()) {
    throw std::runtime_error("missing JSON key: " + key);
  }
  return it->second;
}

Value Parse(const std::string& input) {
  Parser parser(input);
  return parser.ParseDocument();
}

std::string ReadFile(const std::string& path) {
  std::ifstream input(path);
  if (!input.is_open()) {
    throw std::runtime_error("failed to open file: " + path);
  }

  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

}  // namespace json
