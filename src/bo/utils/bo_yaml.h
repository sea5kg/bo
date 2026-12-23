/**********************************************************************************
 *
 * bo v0.2.3
 *
 * ______
 * ___  /_______    ____________  _______________
 * __  __ \  __ \   __  ___/_  / / /_  __ \  ___/
 * _  /_/ / /_/ /   _(__  )_  /_/ /_  / / / /__
 * /_.___/\____/    /____/ _\__, / /_/ /_/\___/
 *                         /____/
 *
 * MIT License
 *
 * Copyright (c) 2025-2026 Evgenii Sopov
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Original repository: https://github.com/sea5kg/bo
 *
 ***********************************************************************************/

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
  // a scalar that says nothing: 'key:' without a value, null or ~ (not quoted) — what a
  // mapping that is not written out looks like
  bool isNull() const {
    return type == Scalar && !quoted && (scalar.empty() || scalar == "null" || scalar == "~");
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
