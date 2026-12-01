#pragma once

#include <string>
#include <utility>
#include <vector>

namespace bo {

// A small YAML subset used by bo. The reader accepts what PyYAML yaml.dump writes
// (existing config.yml files were created by it) and what bo writes itself:
// block mappings, block sequences, scalars (plain, 'single', "double" quoted).
struct YamlValue {
  enum Type { Scalar, Map, Sequence };

  Type type = Scalar;
  std::string scalar;  // Type::Scalar: the value without quotes
  bool quoted = false; // Type::Scalar: was quoted in the source, so it is a string, not a number
  std::vector<std::pair<std::string, YamlValue>> map; // Type::Map: in the order of the document
  std::vector<YamlValue> seq;                         // Type::Sequence

  bool isScalar() const {
    return type == Scalar;
  }
  bool isMap() const {
    return type == Map;
  }
  bool isSequence() const {
    return type == Sequence;
  }

  // Type::Map: the element with the key or nullptr
  YamlValue *find(const std::string &key);
  const YamlValue *find(const std::string &key) const;

  // Type::Map: replace the element or append it
  void set(const std::string &key, const YamlValue &value);

  // Type::Map: remove the element, return false if there is no such key
  bool remove(const std::string &key);

  bool toLongLong(long long &value) const;

  static YamlValue makeMap();
  static YamlValue makeSequence();
  static YamlValue makeString(const std::string &value);
  static YamlValue makeNumber(long long value);
};

bool yamlParse(const std::string &text, YamlValue &root, std::string &error);
std::string yamlToString(const YamlValue &root);

// the value as a double-quoted YAML scalar (with escapes)
std::string yamlQuote(const std::string &value);

} // namespace bo
