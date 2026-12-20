/**********************************************************************************
 *
 * bo v0.2.2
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

#include "bo_utils.h"
#include "bo/bo_ignore.h"
#include "third_party/md5/md5.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <system_error>
#include <thread>
#ifdef __APPLE__
#include <climits>
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

namespace bo {

// ---------------------------------------------------------------------
// errors

[[noreturn]] void fatal(int code, const std::string &msg) {
  std::cout.flush();
  std::cerr << "\nERROR (" << code << ") " << msg << "\n";
  std::exit(code);
}

// ---------------------------------------------------------------------
// strings

std::string trim(const std::string &s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) {
    return "";
  }
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

std::string rtrim(const std::string &s) {
  size_t pos = s.find_last_not_of(" \t\r\n");
  return pos == std::string::npos ? "" : s.substr(0, pos + 1);
}

std::string ltrim(const std::string &s) {
  size_t pos = s.find_first_not_of(" \t\r\n");
  return pos == std::string::npos ? "" : s.substr(pos);
}

bool startsWith(const std::string &s, const std::string &prefix) {
  return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::vector<std::string> split(const std::string &s, char sep) {
  std::vector<std::string> parts;
  size_t pos = 0;
  for (;;) {
    size_t end = s.find(sep, pos);
    parts.push_back(s.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
    if (end == std::string::npos) {
      return parts;
    }
    pos = end + 1;
  }
}

std::string toLower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return s;
}

#ifdef _WIN32
#ifdef _WIN32
// the text of the system for the code of an error (without the line end it comes with)
static std::string windowsErrorText(int code) {
  wchar_t *text = nullptr;
  const DWORD size = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
      static_cast<DWORD>(code), 0, reinterpret_cast<wchar_t *>(&text), 0, nullptr
  );
  std::string described;
  if (size > 0 && text != nullptr) {
    described = wideToUtf8(std::wstring(text, size));
    while (!described.empty() && (described.back() == '\r' || described.back() == '\n' || described.back() == ' ')) {
      described.pop_back();
    }
  }
  if (text != nullptr) {
    LocalFree(text);
  }
  return described.empty() ? "the error " + std::to_string(code) + " of windows" : described;
}
#endif

std::wstring utf8ToWide(const std::string &text) {
  int bytes = static_cast<int>(text.size());
  int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), bytes, nullptr, 0);
  std::wstring wide(static_cast<size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), bytes, &wide[0], size);
  return wide;
}

std::string wideToUtf8(const std::wstring &wide) {
  int units = static_cast<int>(wide.size());
  int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), units, nullptr, 0, nullptr, nullptr);
  std::string text(static_cast<size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), units, &text[0], size, nullptr, nullptr);
  return text;
}
#endif

std::string envVar(const std::string &name) {
#ifdef _WIN32
  // the narrow getenv gives the value in the code page of the system, bo keeps every path as utf-8
  const wchar_t *value = _wgetenv(utf8ToWide(name).c_str());
  return value != nullptr ? wideToUtf8(value) : "";
#else
  const char *value = std::getenv(name.c_str());
  return value != nullptr ? std::string(value) : "";
#endif
}

FILE *openFile(const std::string &path, const char *mode) {
#ifdef _WIN32
  return _wfopen(fs::u8path(path).c_str(), utf8ToWide(mode).c_str());
#else
  return std::fopen(path.c_str(), mode);
#endif
}

// ---------------------------------------------------------------------
// the executable

std::string executablePath() {
#ifdef _WIN32
  wchar_t buf[MAX_PATH + 1] = {0};
  DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH + 1);
  if (n == 0 || n > MAX_PATH) {
    return "";
  }
  std::string utf8 = fs::path(std::wstring(buf, n)).u8string(); // utf-8: the path may have non-ascii letters
  return utf8;
#elif defined(__APPLE__)
  char buf[4096] = {0};
  uint32_t size = sizeof(buf);
  if (_NSGetExecutablePath(buf, &size) != 0) {
    return "";
  }
  char resolved[PATH_MAX] = {0};
  return realpath(buf, resolved) != nullptr ? std::string(resolved) : std::string(buf);
#else
  char buf[4096] = {0};
  ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0) {
    return "";
  }
  return std::string(buf, static_cast<size_t>(n));
#endif
}

// ---------------------------------------------------------------------
// md5

std::string md5_by_string(const std::string &str) {
  MD5 md5(str);
  return md5.hexdigest();
}

bool md5_of_file(const std::string &filepath, std::string &md5) {
  std::ifstream f(fs::u8path(filepath), std::ios::binary);
  if (!f) {
    return false;
  }
  MD5 hash;
  char buf[65536];
  while (f) {
    f.read(buf, sizeof(buf));
    std::streamsize n = f.gcount();
    if (n > 0) {
      hash.update(buf, static_cast<unsigned int>(n));
    }
  }
  hash.finalize();
  md5 = hash.hexdigest();
  return true;
}

std::string md5_by_file(const std::string &filepath) {
  std::string md5;
  return md5_of_file(filepath, md5) ? md5 : "";
}

// ---------------------------------------------------------------------
// paths

namespace {

std::vector<std::string> splitAny(const std::string &s, const std::string &seps) {
  std::vector<std::string> parts;
  size_t pos = 0;
  for (;;) {
    size_t end = s.find_first_of(seps, pos);
    parts.push_back(s.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
    if (end == std::string::npos) {
      return parts;
    }
    pos = end + 1;
  }
}

} // namespace

bool safeJoin(const std::string &baseDir, const std::string &relPath, std::string &result, std::string &error) {
  std::vector<std::string> parts;
  for (const std::string &part : splitAny(relPath, "/\\")) {
    if (!part.empty() && part != ".") {
      parts.push_back(part);
    }
  }
  bool driveLetter = relPath.size() >= 2 && std::isalpha(static_cast<unsigned char>(relPath[0])) && relPath[1] == ':';
  bool hasParent = false;
  for (const std::string &part : parts) {
    hasParent = hasParent || part == "..";
  }
  if (fs::u8path(relPath).is_absolute() || driveLetter || hasParent) {
    error = "Path must be relative and must not contain '..': '" + relPath + "'";
    return false;
  }
  result = baseDir;
  for (const std::string &part : parts) {
    if (!result.empty() && result.back() != '/' && result.back() != '\\') {
      result += '/';
    }
    result += part;
  }
  return true;
}

// ---------------------------------------------------------------------
// quoting

std::string shellQuote(const std::string &s) {
  if (s.empty()) {
    return "''";
  }
  bool unsafe = false;
  for (char c : s) {
    bool safe = std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || std::strchr("@%+=:,./-", c) != nullptr;
    if (!safe) {
      unsafe = true;
      break;
    }
  }
  if (!unsafe) {
    return s;
  }
  std::string out = "'";
  for (char c : s) {
    if (c == '\'') {
      out += "'\"'\"'";
    } else {
      out += c;
    }
  }
  out += "'";
  return out;
}

std::string shellCommandLine(const std::vector<std::string> &args) {
  std::string out = args.empty() ? "" : args[0];
  for (size_t i = 1; i < args.size(); i++) {
    out += " " + shellQuote(args[i]);
  }
  return out;
}

std::string pythonStringRepr(const std::string &s) {
  bool hasSingle = s.find('\'') != std::string::npos;
  bool hasDouble = s.find('"') != std::string::npos;
  char quote = (hasSingle && !hasDouble) ? '"' : '\'';
  std::string out(1, quote);
  for (char ch : s) {
    unsigned char c = static_cast<unsigned char>(ch);
    if (ch == '\\' || ch == quote) {
      out += '\\';
      out += ch;
    } else if (ch == '\n') {
      out += "\\n";
    } else if (ch == '\r') {
      out += "\\r";
    } else if (ch == '\t') {
      out += "\\t";
    } else if (c < 0x20 || c == 0x7F) {
      char buf[8];
      std::snprintf(buf, sizeof(buf), "\\x%02x", c);
      out += buf;
    } else {
      out += ch;
    }
  }
  out += quote;
  return out;
}

std::string pythonListRepr(const std::vector<std::string> &items) {
  std::string out = "[";
  for (size_t i = 0; i < items.size(); i++) {
    if (i > 0) {
      out += ", ";
    }
    out += pythonStringRepr(items[i]);
  }
  out += "]";
  return out;
}

// ---------------------------------------------------------------------
// json

namespace {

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

// a small JSON parser: enough to validate a document and collect the strings of an array
class JsonParser {
public:
  explicit JsonParser(const std::string &text) : m_text(text) {
  }

  // Returns false if the text is not valid JSON.
  // isStringArray: the document is an array and all its elements are strings (put into items)
  bool parse(std::vector<std::string> &items, bool &isStringArray) {
    items.clear();
    isStringArray = false;
    skipSpaces();
    bool ok;
    if (peek() == '[') {
      m_pos++;
      ok = parseArray(&items, isStringArray);
    } else {
      ok = parseValue();
    }
    return ok && atEnd();
  }

private:
  const std::string &m_text;
  size_t m_pos = 0;

  char peek() const {
    return m_pos < m_text.size() ? m_text[m_pos] : '\0';
  }

  bool consume(char c) {
    if (peek() == c) {
      m_pos++;
      return true;
    }
    return false;
  }

  void skipSpaces() {
    char c = peek();
    while (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      m_pos++;
      c = peek();
    }
  }

  bool atEnd() {
    skipSpaces();
    return m_pos == m_text.size();
  }

  bool readHex4(unsigned int &value) {
    if (m_pos + 4 > m_text.size()) {
      return false;
    }
    value = 0;
    for (int i = 0; i < 4; i++) {
      char c = m_text[m_pos + static_cast<size_t>(i)];
      int v;
      if (c >= '0' && c <= '9') {
        v = c - '0';
      } else if (c >= 'a' && c <= 'f') {
        v = c - 'a' + 10;
      } else if (c >= 'A' && c <= 'F') {
        v = c - 'A' + 10;
      } else {
        return false;
      }
      value = (value << 4) | static_cast<unsigned int>(v);
    }
    m_pos += 4;
    return true;
  }

  // the opening quote must be consumed by the caller
  bool parseStringBody(std::string *out) {
    for (;;) {
      if (m_pos >= m_text.size()) {
        return false;
      }
      char c = m_text[m_pos++];
      if (c == '"') {
        return true;
      }
      if (static_cast<unsigned char>(c) < 0x20) {
        return false;
      }
      if (c != '\\') {
        if (out != nullptr) {
          *out += c;
        }
        continue;
      }
      if (m_pos >= m_text.size()) {
        return false;
      }
      char e = m_text[m_pos++];
      std::string decoded;
      switch (e) {
      case '"':
        decoded = "\"";
        break;
      case '\\':
        decoded = "\\";
        break;
      case '/':
        decoded = "/";
        break;
      case 'b':
        decoded = "\b";
        break;
      case 'f':
        decoded = "\f";
        break;
      case 'n':
        decoded = "\n";
        break;
      case 'r':
        decoded = "\r";
        break;
      case 't':
        decoded = "\t";
        break;
      case 'u': {
        unsigned int codepoint = 0;
        if (!readHex4(codepoint)) {
          return false;
        }
        if (
          codepoint >= 0xD800 && codepoint <= 0xDBFF && m_pos + 1 < m_text.size() && m_text[m_pos] == '\\' &&
          m_text[m_pos + 1] == 'u'
        ) {
          size_t save = m_pos;
          m_pos += 2;
          unsigned int low = 0;
          if (readHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
            codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
          } else {
            m_pos = save;
          }
        }
        decoded = utf8FromCodePoint(codepoint);
        break;
      }
      default:
        return false;
      }
      if (out != nullptr) {
        *out += decoded;
      }
    }
  }

  bool parseLiteral(const char *literal) {
    size_t len = std::strlen(literal);
    if (m_text.compare(m_pos, len, literal) != 0) {
      return false;
    }
    m_pos += len;
    return true;
  }

  bool parseNumber() {
    if (peek() == '-') {
      m_pos++;
    }
    if (peek() == '0') {
      m_pos++;
    } else if (std::isdigit(static_cast<unsigned char>(peek()))) {
      while (std::isdigit(static_cast<unsigned char>(peek()))) {
        m_pos++;
      }
    } else {
      return false;
    }
    if (peek() == '.') {
      m_pos++;
      if (!std::isdigit(static_cast<unsigned char>(peek()))) {
        return false;
      }
      while (std::isdigit(static_cast<unsigned char>(peek()))) {
        m_pos++;
      }
    }
    if (peek() == 'e' || peek() == 'E') {
      m_pos++;
      if (peek() == '+' || peek() == '-') {
        m_pos++;
      }
      if (!std::isdigit(static_cast<unsigned char>(peek()))) {
        return false;
      }
      while (std::isdigit(static_cast<unsigned char>(peek()))) {
        m_pos++;
      }
    }
    return true;
  }

  bool parseValue() {
    switch (peek()) {
    case '"':
      m_pos++;
      return parseStringBody(nullptr);
    case '{': {
      m_pos++;
      skipSpaces();
      if (consume('}')) {
        return true;
      }
      for (;;) {
        skipSpaces();
        if (!consume('"') || !parseStringBody(nullptr)) {
          return false;
        }
        skipSpaces();
        if (!consume(':')) {
          return false;
        }
        skipSpaces();
        if (!parseValue()) {
          return false;
        }
        skipSpaces();
        if (consume(',')) {
          continue;
        }
        return consume('}');
      }
    }
    case '[': {
      m_pos++;
      bool dummy = false;
      return parseArray(nullptr, dummy);
    }
    case 't':
      return parseLiteral("true");
    case 'f':
      return parseLiteral("false");
    case 'n':
      return parseLiteral("null");
    default:
      return parseNumber();
    }
  }

  // the opening '[' must be consumed by the caller; items == nullptr: do not collect the strings
  bool parseArray(std::vector<std::string> *items, bool &isStringArray) {
    isStringArray = true;
    skipSpaces();
    if (consume(']')) {
      return true;
    }
    for (;;) {
      skipSpaces();
      if (peek() == '"') {
        m_pos++;
        if (items == nullptr) {
          if (!parseStringBody(nullptr)) {
            return false;
          }
        } else {
          std::string item;
          if (!parseStringBody(&item)) {
            return false;
          }
          items->push_back(item);
        }
      } else {
        if (!parseValue()) {
          return false;
        }
        isStringArray = false;
      }
      skipSpaces();
      if (consume(',')) {
        continue;
      }
      return consume(']');
    }
  }
};

} // namespace

std::string jsonEscape(const std::string &s) {
  std::string out = "\"";
  for (char ch : s) {
    unsigned char c = static_cast<unsigned char>(ch);
    switch (c) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    default:
      if (c < 0x20) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
        out += buf;
      } else {
        out += ch;
      }
    }
  }
  out += "\"";
  return out;
}

std::string jsonArray(const std::vector<std::string> &items) {
  std::string out = "[";
  for (size_t i = 0; i < items.size(); i++) {
    if (i > 0) {
      out += ",";
    }
    out += jsonEscape(items[i]);
  }
  out += "]";
  return out;
}

bool jsonParseStringArray(const std::string &text, std::vector<std::string> &items, bool &isStringArray) {
  items.clear();
  JsonParser parser(text);
  return parser.parse(items, isStringArray);
}

bool askYesNo(const std::string &question, bool &answered) {
  std::cout << question << std::flush;
  std::string answer;
  answered = static_cast<bool>(std::getline(std::cin, answer));
  if (!answered) {
    std::cout << "\n";
    return false;
  }
  answer = toLower(trim(answer));
  return answer == "y" || answer == "yes";
}

// ---------------------------------------------------------------------
// time

std::string formatCtime(long long unixSeconds) {
  time_t t = static_cast<time_t>(unixSeconds);
  char *text = std::ctime(&t); // used by the single-threaded client only
  if (text == nullptr) {
    return "";
  }
  std::string s(text);
  if (!s.empty() && s.back() == '\n') {
    s.pop_back();
  }
  return s;
}

// ---------------------------------------------------------------------
// files

bool isFile(const std::string &path) {
  std::error_code ec;
  return fs::is_regular_file(fs::u8path(path), ec);
}

bool isDir(const std::string &path) {
  std::error_code ec;
  return fs::is_directory(fs::u8path(path), ec);
}

bool fileSize(const std::string &path, long long &size) {
  std::error_code ec;
  uintmax_t value = fs::file_size(fs::u8path(path), ec);
  if (ec) {
    return false;
  }
  size = static_cast<long long>(value);
  return true;
}

bool makeDirs(const std::string &path) {
  if (path.empty()) {
    return true;
  }
  std::error_code ec;
  fs::create_directories(fs::u8path(path), ec);
  return !ec;
}

bool removeFile(const std::string &path) {
  std::error_code ec;
  return fs::remove(fs::u8path(path), ec);
}

bool fileMtime(const std::string &path, long long &seconds, long long &nanoseconds) {
#ifdef _WIN32
  WIN32_FILE_ATTRIBUTE_DATA info;
  if (!GetFileAttributesExW(fs::u8path(path).c_str(), GetFileExInfoStandard, &info)) {
    return false;
  }
  unsigned long long ft =
    (static_cast<unsigned long long>(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime;
  unsigned long long unix100ns = ft - 116444736000000000ULL;
  seconds = static_cast<long long>(unix100ns / 10000000ULL);
  nanoseconds = static_cast<long long>((unix100ns % 10000000ULL) * 100ULL);
  return true;
#else
  struct stat st;
  if (stat(path.c_str(), &st) != 0) {
    return false;
  }
  seconds = st.st_mtime;
#if defined(__APPLE__) || defined(__MACH__)
  nanoseconds = st.st_mtimespec.tv_nsec;
#else
  nanoseconds = st.st_mtim.tv_nsec;
#endif
  return true;
#endif
}

bool fileMode(const std::string &path, unsigned int &mode) {
#ifdef _WIN32
  (void)path;
  (void)mode;
  return false; // file modes are not supported on windows
#else
  struct stat st;
  if (stat(path.c_str(), &st) != 0) {
    return false;
  }
  mode = st.st_mode & 0777;
  return true;
#endif
}

bool setFileMode(const std::string &path, unsigned int mode) {
#ifdef _WIN32
  (void)path;
  (void)mode;
  return false;
#else
  return chmod(path.c_str(), static_cast<mode_t>(mode)) == 0;
#endif
}

bool replaceFile(const std::string &from, const std::string &to, std::string &error, int &nativeCode) {
  error.clear();
  nativeCode = 0;
  // the calls of the system, not std::filesystem: their codes are the ones that tell a busy
  // file from the rest (replaceFailureMayHeal)
#ifdef _WIN32
  if (MoveFileExW(utf8ToWide(from).c_str(), utf8ToWide(to).c_str(), MOVEFILE_REPLACE_EXISTING)) {
    return true;
  }
  nativeCode = static_cast<int>(GetLastError());
  error = windowsErrorText(nativeCode);
  return false;
#else
  if (::rename(from.c_str(), to.c_str()) == 0) {
    return true;
  }
  nativeCode = errno;
  error = std::error_code(nativeCode, std::generic_category()).message();
  return false;
#endif
}

bool replaceFailureMayHeal(const std::string &to, int nativeCode) {
  std::error_code ec;
  if (fs::is_directory(fs::u8path(to), ec)) {
    return false; // a directory in the place of the file
  }
#ifdef _WIN32
  const DWORD attributes = GetFileAttributesW(utf8ToWide(to).c_str());
  if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
    return false; // a read-only file: no program is going to let it go
  }
  return nativeCode == ERROR_SHARING_VIOLATION || nativeCode == ERROR_LOCK_VIOLATION ||
         nativeCode == ERROR_ACCESS_DENIED || nativeCode == ERROR_USER_MAPPED_FILE;
#else
  return nativeCode == EBUSY; // a file of the system that is in use (ETXTBSY is not a target of bo)
#endif
}

bool moveFileIntoPlace(
    const std::string &from, const std::string &to, const std::function<void(const std::string &)> &onAttempt,
    std::string &error
) {
  for (int attempt = 1; attempt <= REPLACE_ATTEMPTS; attempt++) {
    int nativeCode = 0;
    if (replaceFile(from, to, error, nativeCode)) {
      return true;
    }
    if (attempt == REPLACE_ATTEMPTS || !replaceFailureMayHeal(to, nativeCode)) {
      return false;
    }
    onAttempt(error);
    std::this_thread::sleep_for(std::chrono::milliseconds(REPLACE_PAUSE_MS[attempt - 1]));
  }
  return false; // not reached: the loop returns
}

bool readFile(const std::string &path, std::string &content) {
  std::ifstream f(fs::u8path(path), std::ios::binary);
  if (!f) {
    return false;
  }
  content.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return !f.bad();
}

bool writeFile(const std::string &path, const std::string &content) {
  std::ofstream f(fs::u8path(path), std::ios::binary | std::ios::trunc);
  if (!f) {
    return false;
  }
  f.write(content.data(), static_cast<std::streamsize>(content.size()));
  f.flush();
  return f.good();
}

std::string
createTempFile(const std::string &dir, const std::string &prefix, const std::string &suffix, std::string &error) {
#ifdef _WIN32
  std::string base = dir;
  if (base.empty()) {
    wchar_t tmp[MAX_PATH + 1];
    if (GetTempPathW(MAX_PATH + 1, tmp) == 0) {
      error = "Could not find the temporary directory";
      return "";
    }
    base = wideToUtf8(tmp);
  }
  for (int attempt = 0; attempt < 1000; attempt++) {
    unsigned long long tick = GetTickCount64() + static_cast<unsigned long long>(attempt);
    std::string name = prefix + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(tick) + suffix;
    fs::path path = fs::u8path(base) / name;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      CloseHandle(h);
      return path.u8string();
    }
  }
  error = "Could not create a temporary file in " + base;
  return "";
#else
  std::string base = dir.empty() ? envVar("TMPDIR") : dir;
  if (base.empty()) {
    base = "/tmp";
  }
  std::string pattern = base + "/" + prefix + "XXXXXX" + suffix;
  std::vector<char> buf(pattern.begin(), pattern.end());
  buf.push_back('\0');
  int fd = mkstemps(buf.data(), static_cast<int>(suffix.size()));
  if (fd < 0) {
    error = "Could not create a temporary file in " + base + ": " + std::strerror(errno);
    return "";
  }
  close(fd);
  return std::string(buf.data());
#endif
}

void removeEmptyDirs(const std::string &startDir, const std::string &stopDir) {
  std::error_code ec;
  fs::path stop = fs::weakly_canonical(fs::u8path(stopDir), ec);
  if (ec) {
    return;
  }
  std::string current = startDir;
  while (!current.empty()) {
    fs::path cur = fs::weakly_canonical(fs::u8path(current), ec);
    if (ec || cur == stop) {
      return;
    }
    if (!isDir(current)) {
      return;
    }
    std::error_code ec2;
    bool empty = fs::is_empty(fs::u8path(current), ec2);
    if (ec2 || !empty) {
      return;
    }
    if (!fs::remove(fs::u8path(current), ec2) || ec2) {
      return;
    }
    current = fs::u8path(current).parent_path().u8string();
  }
}

namespace {

// all regular files of the dir recursively, relative paths with '/'; '.git' directories are
// skipped, and so are the entries the patterns ignore (ignore may be null)
std::vector<std::string> listFiles(const std::string &dir, const BoIgnore *ignore) {
  std::vector<std::string> files;
  std::error_code ec;
  fs::path root = fs::u8path(dir);
  fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
  fs::recursive_directory_iterator end;
  while (!ec && it != end) {
    std::error_code ec2;
    bool isDirEntry = it->is_directory(ec2);
    std::error_code ec3;
    fs::path rel = fs::relative(it->path(), root, ec3);
    std::string relPath = ec3 ? "" : rel.generic_u8string();
    bool skip = ec2 || ec3 || relPath.empty();
    if (!skip && isDirEntry) {
      // the directory itself is not a file; what is ignored is not even looked into
      if (it->path().filename() == ".git" || (ignore != nullptr && ignore->matches(relPath, true))) {
        it.disable_recursion_pending(); // the whole directory is not synchronized
      }
    } else if (!skip) {
      if (it->is_regular_file(ec2) && !ec2 && (ignore == nullptr || !ignore->isIgnored(relPath, false))) {
        files.push_back(relPath);
      }
    }
    it.increment(ec);
  }
  return files;
}

} // namespace

std::vector<std::string> listFilesRecursive(const std::string &dir) {
  return listFiles(dir, nullptr);
}

std::vector<std::string> listFilesRecursive(const std::string &dir, const BoIgnore &ignore) {
  return listFiles(dir, &ignore);
}

// ---------------------------------------------------------------------
// Winsock RAII

#ifdef _WIN32
namespace {
WSADATA g_wsa_data;
bool g_wsa_initialized = false;
} // namespace
#endif

init_win_sockets::init_win_sockets() {
#ifdef _WIN32
  if (!g_wsa_initialized) {
    if (WSAStartup(MAKEWORD(2, 2), &g_wsa_data) != 0) {
      fatal(1, "WSAStartup failed");
    }
    g_wsa_initialized = true;
  }
#endif
}

init_win_sockets::~init_win_sockets() {
#ifdef _WIN32
  if (g_wsa_initialized) {
    WSACleanup();
    g_wsa_initialized = false;
  }
#endif
}

} // namespace bo
