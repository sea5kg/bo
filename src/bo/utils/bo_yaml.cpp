/**********************************************************************************
 *
 * bo v0.2.1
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

#include "bo_yaml.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>

namespace bo {

// ---------------------------------------------------------------------
// YamlValue

YamlValue *YamlValue::find(const std::string &key) {
  for (auto &item : map) {
    if (item.first == key) {
      return &item.second;
    }
  }
  return nullptr;
}

const YamlValue *YamlValue::find(const std::string &key) const {
  for (const auto &item : map) {
    if (item.first == key) {
      return &item.second;
    }
  }
  return nullptr;
}

void YamlValue::set(const std::string &key, const YamlValue &value) {
  type = Map;
  for (auto &item : map) {
    if (item.first == key) {
      item.second = value;
      return;
    }
  }
  map.push_back(std::make_pair(key, value));
}

bool YamlValue::remove(const std::string &key) {
  for (size_t i = 0; i < map.size(); i++) {
    if (map[i].first == key) {
      map.erase(map.begin() + static_cast<long>(i));
      return true;
    }
  }
  return false;
}

bool YamlValue::toLongLong(long long &value) const {
  if (type != Scalar || quoted || scalar.empty()) {
    return false;
  }
  char *end = nullptr;
  errno = 0;
  long long result = std::strtoll(scalar.c_str(), &end, 10);
  if (errno != 0 || end == nullptr || *end != '\0') {
    return false;
  }
  value = result;
  return true;
}

YamlValue YamlValue::makeMap() {
  YamlValue value;
  value.type = Map;
  return value;
}

YamlValue YamlValue::makeSequence() {
  YamlValue value;
  value.type = Sequence;
  return value;
}

YamlValue YamlValue::makeString(const std::string &text) {
  YamlValue value;
  value.type = Scalar;
  value.scalar = text;
  value.quoted = true;
  return value;
}

YamlValue YamlValue::makeNumber(long long number) {
  YamlValue value;
  value.type = Scalar;
  value.scalar = std::to_string(number);
  value.quoted = false;
  return value;
}

// ---------------------------------------------------------------------
// strings: utf-8, escapes

namespace {

std::string rtrim(const std::string &s) {
  size_t pos = s.find_last_not_of(" \t");
  return pos == std::string::npos ? "" : s.substr(0, pos + 1);
}

std::string ltrim(const std::string &s) {
  size_t pos = s.find_first_not_of(" \t");
  return pos == std::string::npos ? "" : s.substr(pos);
}

int hexValue(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

std::string hex(unsigned int value, int digits) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%0*x", digits, value);
  return std::string(buf);
}

std::string utf8FromCodePoint(unsigned int codepoint) {
  std::string out;
  if (codepoint <= 0x7F) {
    out += static_cast<char>(codepoint);
  } else if (codepoint <= 0x7FF) {
    out += static_cast<char>(0xC0 | (codepoint >> 6));
    out += static_cast<char>(0x80 | (codepoint & 0x3F));
  } else if (codepoint <= 0xFFFF) {
    out += static_cast<char>(0xE0 | (codepoint >> 12));
    out += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (codepoint & 0x3F));
  } else if (codepoint <= 0x10FFFF) {
    out += static_cast<char>(0xF0 | (codepoint >> 18));
    out += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (codepoint & 0x3F));
  }
  return out;
}

// length of the utf-8 sequence starting at s[pos], 0 if it is not a valid sequence
size_t utf8SequenceLength(const std::string &s, size_t pos, unsigned int &codepoint) {
  unsigned char c = static_cast<unsigned char>(s[pos]);
  size_t len = 0;
  unsigned int cp = 0;
  if (c < 0x80) {
    len = 1;
    cp = c;
  } else if ((c & 0xE0) == 0xC0) {
    len = 2;
    cp = c & 0x1F;
  } else if ((c & 0xF0) == 0xE0) {
    len = 3;
    cp = c & 0x0F;
  } else if ((c & 0xF8) == 0xF0) {
    len = 4;
    cp = c & 0x07;
  }
  if (len == 0 || pos + len > s.size()) {
    return 0;
  }
  for (size_t i = 1; i < len; i++) {
    unsigned char cc = static_cast<unsigned char>(s[pos + i]);
    if ((cc & 0xC0) != 0x80) {
      return 0;
    }
    cp = (cp << 6) | (cc & 0x3F);
  }
  codepoint = cp;
  return len;
}

bool readHexEscape(const std::string &s, size_t &pos, int digits, unsigned int &codepoint) {
  if (pos + digits > s.size()) {
    return false;
  }
  unsigned int value = 0;
  for (int i = 0; i < digits; i++) {
    int v = hexValue(s[pos + static_cast<size_t>(i)]);
    if (v < 0) {
      return false;
    }
    value = (value << 4) | static_cast<unsigned int>(v);
  }
  pos += static_cast<size_t>(digits);
  codepoint = value;
  return true;
}

// decode a '\x', '\u' or '\U' escape (pos points to the letter after the backslash)
bool readUnicodeEscape(const std::string &s, size_t &pos, std::string &out) {
  char kind = s[pos];
  pos++;
  unsigned int codepoint = 0;
  int digits = kind == 'x' ? 2 : (kind == 'u' ? 4 : 8);
  if (!readHexEscape(s, pos, digits, codepoint)) {
    return false;
  }
  if (codepoint >= 0xD800 && codepoint <= 0xDBFF && pos + 1 < s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
    size_t save = pos;
    pos += 2;
    unsigned int low = 0;
    if (readHexEscape(s, pos, 4, low) && low >= 0xDC00 && low <= 0xDFFF) {
      codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
    } else {
      pos = save;
    }
  }
  out += utf8FromCodePoint(codepoint);
  return true;
}

// unescape the content of a double-quoted scalar
bool unescapeDouble(const std::string &s, std::string &out) {
  for (size_t i = 0; i < s.size(); i++) {
    char c = s[i];
    if (c != '\\') {
      out += c;
      continue;
    }
    i++;
    if (i >= s.size()) {
      return false;
    }
    switch (s[i]) {
    case '0':
      out += '\0';
      break;
    case 'a':
      out += '\a';
      break;
    case 'b':
      out += '\b';
      break;
    case 't':
    case '\t':
      out += '\t';
      break;
    case 'n':
      out += '\n';
      break;
    case 'v':
      out += '\v';
      break;
    case 'f':
      out += '\f';
      break;
    case 'r':
      out += '\r';
      break;
    case 'e':
      out += static_cast<char>(0x1B);
      break;
    case ' ':
      out += ' ';
      break;
    case '/':
      out += '/';
      break;
    case '\\':
      out += '\\';
      break;
    case '"':
      out += '"';
      break;
    case '\'':
      out += '\'';
      break;
    case 'N':
      out += utf8FromCodePoint(0x85);
      break;
    case '_':
      out += utf8FromCodePoint(0xA0);
      break;
    case 'L':
      out += utf8FromCodePoint(0x2028);
      break;
    case 'P':
      out += utf8FromCodePoint(0x2029);
      break;
    case 'x':
    case 'u':
    case 'U':
      if (!readUnicodeEscape(s, i, out)) {
        return false;
      }
      i--; // the position is already after the escape sequence
      break;
    default:
      return false;
    }
  }
  return true;
}

} // namespace

std::string yamlQuote(const std::string &value) {
  std::string out = "\"";
  size_t i = 0;
  while (i < value.size()) {
    unsigned char c = static_cast<unsigned char>(value[i]);
    if (c == '\\') {
      out += "\\\\";
      i++;
    } else if (c == '"') {
      out += "\\\"";
      i++;
    } else if (c == '\n') {
      out += "\\n";
      i++;
    } else if (c == '\r') {
      out += "\\r";
      i++;
    } else if (c == '\t') {
      out += "\\t";
      i++;
    } else if (c < 0x20 || c == 0x7F) {
      out += "\\x" + hex(c, 2);
      i++;
    } else if (c < 0x80) {
      out += static_cast<char>(c);
      i++;
    } else {
      unsigned int codepoint = 0;
      size_t len = utf8SequenceLength(value, i, codepoint);
      if (len == 0) {
        out += "\\x" + hex(c, 2);
        i++;
      } else if (
        (codepoint >= 0x80 && codepoint <= 0x9F) || codepoint == 0xFEFF || (codepoint >= 0xFFFE && codepoint <= 0xFFFF)
      ) {
        out += "\\u" + hex(codepoint, 4);
        i += len;
      } else {
        out.append(value, i, len);
        i += len;
      }
    }
  }
  out += "\"";
  return out;
}

// ---------------------------------------------------------------------
// parser

namespace {

struct Line {
  int indent = 0;
  std::string text;
  int number = 0;
};

bool isSequenceItem(const std::string &text) {
  return text == "-" || (text.size() > 1 && text[0] == '-' && text[1] == ' ');
}

std::string spaces(int count) {
  return std::string(static_cast<size_t>(count), ' ');
}

class YamlParser {
public:
  explicit YamlParser(const std::string &text) {
    splitLines(text);
    joinContinuations();
    expandExplicitKeys();
  }

  bool parse(YamlValue &root, std::string &error) {
    m_error.clear();
    if (m_tabLine > 0) {
      m_error = "yaml: line " + std::to_string(m_tabLine) + ": tabs are not allowed for indentation";
    }
    if (m_error.empty() && m_lines.empty()) {
      root = YamlValue(); // empty document: not a mapping
      return true;
    }
    size_t i = 0;
    if (m_error.empty() && m_lines.size() == 1 && m_lines[0].indent == 0) {
      if (m_lines[0].text == "{}") {
        root = YamlValue::makeMap();
        return true;
      }
      if (m_lines[0].text == "[]") {
        root = YamlValue::makeSequence();
        return true;
      }
    }
    if (m_error.empty()) {
      root = parseNode(i, m_lines[0].indent);
    }
    if (m_error.empty() && i != m_lines.size()) {
      m_error = "yaml: line " + std::to_string(m_lines[i].number) + ": unexpected indentation";
    }
    error = m_error;
    return m_error.empty();
  }

private:
  std::vector<Line> m_lines;
  std::string m_error;
  int m_tabLine = 0;

  void fail(int number, const std::string &message) {
    if (m_error.empty()) {
      m_error = "yaml: line " + std::to_string(number) + ": " + message;
    }
  }

  void splitLines(const std::string &text) {
    size_t pos = 0;
    int number = 0;
    while (pos < text.size()) {
      size_t end = text.find('\n', pos);
      std::string raw = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
      pos = (end == std::string::npos) ? text.size() : end + 1;
      number++;
      if (!raw.empty() && raw.back() == '\r') {
        raw.pop_back();
      }
      size_t indent = 0;
      while (indent < raw.size() && raw[indent] == ' ') {
        indent++;
      }
      std::string body = raw.substr(indent);
      if (body.empty()) {
        continue;
      }
      if (body[0] == '\t') {
        if (m_tabLine == 0) {
          m_tabLine = number;
        }
        continue;
      }
      if (body[0] == '#') {
        continue;
      }
      if (body == "---") {
        continue;
      }
      if (body == "...") {
        break;
      }
      Line line;
      line.indent = static_cast<int>(indent);
      line.text = rtrim(body);
      line.number = number;
      m_lines.push_back(line);
    }
  }

  // is the quoted scalar starting at pos closed within the text
  bool isQuotedClosed(const std::string &text, size_t pos) const {
    char quote = text[pos];
    for (size_t i = pos + 1; i < text.size(); i++) {
      if (quote == '"' && text[i] == '\\') {
        i++;
        continue;
      }
      if (quote == '\'' && text[i] == '\'' && i + 1 < text.size() && text[i + 1] == '\'') {
        i++;
        continue;
      }
      if (text[i] == quote) {
        return true;
      }
    }
    return false;
  }

  // state of the first quoted scalar of the line (a key or a value): 0 none, 1 not closed
  bool hasOpenQuote(const std::string &text) const {
    size_t pos = 0;
    if (isSequenceItem(text)) {
      pos = 1;
      while (pos < text.size() && text[pos] == ' ') {
        pos++;
      }
    }
    if (pos < text.size() && (text[pos] == '"' || text[pos] == '\'')) {
      return !isQuotedClosed(text, pos);
    }
    std::string key;
    std::string rest;
    size_t restPos = 0;
    if (splitKey(text, key, rest, restPos) && !rest.empty()) {
      if (rest[0] == '"' || rest[0] == '\'') {
        return !isQuotedClosed(rest, 0);
      }
    }
    return false;
  }

  // split "key: value"; for a quoted key the key keeps its quotes
  bool splitKey(const std::string &text, std::string &key, std::string &rest, size_t &restPos) const {
    size_t pos = 0;
    if (text[0] == '"' || text[0] == '\'') {
      char quote = text[0];
      size_t i = 1;
      bool closed = false;
      for (; i < text.size(); i++) {
        if (quote == '"' && text[i] == '\\') {
          i++;
          continue;
        }
        if (quote == '\'' && text[i] == '\'' && i + 1 < text.size() && text[i + 1] == '\'') {
          i++;
          continue;
        }
        if (text[i] == quote) {
          closed = true;
          i++;
          break;
        }
      }
      if (!closed) {
        return false;
      }
      key = text.substr(0, i);
      pos = i;
      while (pos < text.size() && text[pos] == ' ') {
        pos++;
      }
      if (pos >= text.size() || text[pos] != ':') {
        return false;
      }
      pos++;
    } else {
      size_t k = text.find(':');
      while (k != std::string::npos) {
        if (k + 1 == text.size() || text[k + 1] == ' ') {
          break;
        }
        k = text.find(':', k + 1);
      }
      if (k == std::string::npos) {
        return false;
      }
      key = rtrim(text.substr(0, k));
      pos = k + 1;
    }
    while (pos < text.size() && text[pos] == ' ') {
      pos++;
    }
    restPos = pos;
    rest = text.substr(pos);
    return true;
  }

  // the content of a quoted scalar that starts at text[pos]; endPos is set after the closing quote
  bool readQuoted(const std::string &text, size_t pos, std::string &out, size_t &endPos) {
    char quote = text[pos];
    std::string raw;
    for (size_t i = pos + 1; i < text.size(); i++) {
      char c = text[i];
      if (quote == '"' && c == '\\') {
        if (i + 1 >= text.size()) {
          return false;
        }
        raw += c;
        raw += text[i + 1];
        i++;
        continue;
      }
      if (quote == '\'' && c == '\'') {
        if (i + 1 < text.size() && text[i + 1] == '\'') {
          raw += '\'';
          i++;
          continue;
        }
        endPos = i + 1;
        out = raw;
        return true;
      }
      if (quote == '"' && c == '"') {
        endPos = i + 1;
        return unescapeDouble(raw, out);
      }
      raw += c;
    }
    return false;
  }

  void joinContinuations() {
    std::vector<Line> joined;
    for (const Line &line : m_lines) {
      if (!joined.empty() && continuesPrevious(joined.back(), line)) {
        std::string &prev = joined.back().text;
        size_t backslashes = 0;
        for (size_t k = prev.size(); k > 0 && prev[k - 1] == '\\'; k--) {
          backslashes++;
        }
        if (backslashes % 2 == 1) {
          prev.pop_back(); // an escaped line break
        } else {
          prev += ' '; // a folded line break
        }
        prev += ltrim(line.text);
      } else {
        joined.push_back(line);
      }
    }
    m_lines = joined;
  }

  // PyYAML writes a key longer than 128 characters as "? key" / ": value"
  void expandExplicitKeys() {
    std::vector<Line> out;
    for (size_t i = 0; i < m_lines.size(); i++) {
      Line line = m_lines[i];
      if (line.text.size() > 1 && line.text[0] == '?' && line.text[1] == ' ') {
        if (
          i + 1 >= m_lines.size() || m_lines[i + 1].indent != line.indent || m_lines[i + 1].text.empty() ||
          m_lines[i + 1].text[0] != ':'
        ) {
          fail(line.number, "expected ':' after '? key'");
          out.push_back(line);
          continue;
        }
        Line valueLine = m_lines[i + 1];
        i++;
        std::string rest = valueLine.text.size() > 1 ? ltrim(valueLine.text.substr(1)) : "";
        std::string firstKey;
        std::string firstRest;
        size_t firstPos = 0;
        Line keyLine = line;
        if (rest.empty() || splitKey(rest, firstKey, firstRest, firstPos)) {
          keyLine.text = ltrim(line.text.substr(1)) + ":";
          out.push_back(keyLine);
          if (!rest.empty()) {
            valueLine.indent = line.indent + 2;
            valueLine.text = rest;
            out.push_back(valueLine);
          }
        } else {
          keyLine.text = ltrim(line.text.substr(1)) + ": " + rest;
          out.push_back(keyLine);
        }
        continue;
      }
      out.push_back(line);
    }
    m_lines = out;
  }

  // a long scalar written by PyYAML is continued on the next, more indented line
  bool continuesPrevious(const Line &prev, const Line &cur) const {
    if (hasOpenQuote(prev.text)) {
      return true;
    }
    const std::string &text = prev.text;
    if (text.size() > 1 && text[0] == ':' && text[1] == ' ') {
      // ": key: value" is the value line of an explicit key ("? key"): its block is indented by 2
      if (cur.indent <= prev.indent + 2) {
        return false;
      }
      std::string innerKey;
      std::string innerRest;
      size_t innerPos = 0;
      return splitKey(text.substr(2), innerKey, innerRest, innerPos) && !innerRest.empty() && innerRest[0] != '"' &&
             innerRest[0] != '\'';
    }
    if (cur.indent <= prev.indent) {
      return false;
    }
    if (isSequenceItem(text)) {
      return text.size() > 1;
    }
    std::string key;
    std::string rest;
    size_t restPos = 0;
    if (!splitKey(text, key, rest, restPos)) {
      return true; // a plain key without a colon yet
    }
    if (rest.empty() || rest[0] == '"' || rest[0] == '\'' || rest[0] == '#') {
      return false; // no value, a quoted one, or a comment: the next line is not its continuation
    }
    return true; // a plain value
  }

  YamlValue parseNode(size_t &i, int indent) {
    if (isSequenceItem(m_lines[i].text)) {
      return parseSequence(i, indent);
    }
    return parseMapping(i, indent);
  }

  YamlValue parseMapping(size_t &i, int indent) {
    YamlValue node = YamlValue::makeMap();
    while (i < m_lines.size() && m_lines[i].indent == indent && !isSequenceItem(m_lines[i].text)) {
      const Line &line = m_lines[i];
      std::string key;
      std::string rest;
      size_t restPos = 0;
      i++;
      if (!splitKey(line.text, key, rest, restPos)) {
        fail(line.number, "expected 'key:' or 'key: value'");
        return node;
      }
      if (key.size() > 1 && (key[0] == '"' || key[0] == '\'')) {
        std::string unquoted;
        size_t endPos = 0;
        if (!readQuoted(key, 0, unquoted, endPos)) {
          fail(line.number, "wrong quoted key");
          return node;
        }
        key = unquoted;
      }
      // a comment right after 'key:': the value is the block that follows, or nothing
      if (!rest.empty() && rest[0] == '#') {
        rest.clear();
      }
      YamlValue value;
      if (rest.empty()) {
        if (i < m_lines.size() && m_lines[i].indent > indent) {
          value = parseNode(i, m_lines[i].indent);
        } else if (i < m_lines.size() && m_lines[i].indent == indent && isSequenceItem(m_lines[i].text)) {
          value = parseSequence(i, indent);
        }
      } else if (rest == "{}") {
        value = YamlValue::makeMap();
      } else if (rest == "[]") {
        value = YamlValue::makeSequence();
      } else if (rest[0] == '|' || rest[0] == '>') {
        fail(line.number, "block scalars are not supported");
        return node;
      } else {
        value = parseScalar(rest, line.number);
        if (!m_error.empty()) {
          return node;
        }
      }
      node.map.push_back(std::make_pair(key, value));
    }
    return node;
  }

  YamlValue parseSequence(size_t &i, int indent) {
    YamlValue node = YamlValue::makeSequence();
    while (i < m_lines.size() && m_lines[i].indent == indent && isSequenceItem(m_lines[i].text)) {
      const Line &line = m_lines[i];
      std::string rest = line.text.size() > 1 ? ltrim(line.text.substr(1)) : "";
      i++;
      YamlValue value;
      if (!rest.empty() && rest[0] == '#') { // a comment instead of the item: there is nothing in it
        rest.clear();
      }
      if (rest.empty()) {
        if (i < m_lines.size() && m_lines[i].indent > indent) {
          value = parseNode(i, m_lines[i].indent);
        }
      } else if (rest == "{}") {
        value = YamlValue::makeMap();
      } else if (rest == "[]") {
        value = YamlValue::makeSequence();
      } else if (rest[0] == '|' || rest[0] == '>') {
        fail(line.number, "block scalars are not supported");
        return node;
      } else if (rest[0] != '"' && rest[0] != '\'' && rest.find(": ") != std::string::npos) {
        fail(line.number, "a mapping inside a sequence item is not supported");
        return node;
      } else {
        value = parseScalar(rest, line.number);
        if (!m_error.empty()) {
          return node;
        }
      }
      node.seq.push_back(value);
    }
    return node;
  }

  YamlValue parseScalar(const std::string &text, int number) {
    YamlValue value;
    if (!text.empty() && (text[0] == '"' || text[0] == '\'')) {
      std::string content;
      size_t endPos = 0;
      if (!readQuoted(text, 0, content, endPos)) {
        fail(number, "wrong quoted scalar or unknown escape sequence");
        return value;
      }
      std::string tail = ltrim(text.substr(endPos));
      if (!tail.empty() && tail[0] != '#') {
        fail(number, "unexpected text after a quoted scalar");
        return value;
      }
      value.scalar = content;
      value.quoted = true;
      return value;
    }
    if (text[0] == '#') { // the whole text is a comment: the scalar says nothing
      return value;
    }
    for (size_t k = 1; k < text.size(); k++) {
      if (text[k] == '#' && text[k - 1] == ' ') {
        value.scalar = rtrim(text.substr(0, k - 1));
        return value;
      }
    }
    value.scalar = rtrim(text);
    return value;
  }
};

// ---------------------------------------------------------------------
// writer

void writeNode(const YamlValue &node, int indent, std::string &out);

void writeScalar(const YamlValue &value, std::string &out) {
  if (value.quoted) {
    out += yamlQuote(value.scalar);
  } else {
    out += value.scalar;
  }
}

void writeSequence(const YamlValue &node, int indent, std::string &out) {
  for (const auto &item : node.seq) {
    out += spaces(indent) + "- ";
    if (item.isScalar()) {
      writeScalar(item, out);
      out += '\n';
    } else if (item.isSequence() && item.seq.empty()) {
      out += "[]\n";
    } else if (item.isMap() && item.map.empty()) {
      out += "{}\n";
    } else {
      out += '\n';
      writeNode(item, indent + 2, out);
    }
  }
}

void writeNode(const YamlValue &node, int indent, std::string &out) {
  if (node.isScalar()) {
    out += spaces(indent);
    writeScalar(node, out);
    out += '\n';
    return;
  }
  if (node.isSequence()) {
    writeSequence(node, indent, out);
    return;
  }
  for (const auto &item : node.map) {
    out += spaces(indent) + yamlQuote(item.first) + ":";
    const YamlValue &value = item.second;
    if (value.isScalar()) {
      out += ' ';
      writeScalar(value, out);
      out += '\n';
    } else if (value.isSequence()) {
      if (value.seq.empty()) {
        out += " []\n";
      } else {
        out += '\n';
        writeSequence(value, indent, out);
      }
    } else if (value.isMap()) {
      if (value.map.empty()) {
        out += " {}\n";
      } else {
        out += '\n';
        writeNode(value, indent + 2, out);
      }
    }
  }
}

} // namespace

bool yamlParse(const std::string &text, YamlValue &root, std::string &error) {
  YamlParser parser(text);
  return parser.parse(root, error);
}

std::string yamlToString(const YamlValue &root) {
  std::string out;
  if (root.isMap() && root.map.empty()) {
    return "{}\n";
  }
  if (root.isSequence() && root.seq.empty()) {
    return "[]\n";
  }
  writeNode(root, 0, out);
  return out;
}

} // namespace bo
