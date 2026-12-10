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

#include "bo_ignore.h"

#include <algorithm>
#include <filesystem>

#include "bo/utils/bo_utils.h"

namespace fs = std::filesystem;

namespace bo {

namespace {

// Is the character in the class of '[...]' ('!' or '^' at the start negates it, 'a-z' is a range)
bool charClassMatch(const std::string &cls, char c) {
  bool negate = !cls.empty() && (cls[0] == '!' || cls[0] == '^');
  size_t i = negate ? 1 : 0;
  bool found = false;
  while (i < cls.size()) {
    if (i + 2 < cls.size() && cls[i + 1] == '-') {
      found = found || (c >= cls[i] && c <= cls[i + 2]);
      i += 3;
    } else {
      found = found || cls[i] == c;
      i++;
    }
  }
  return found != negate;
}

// The matcher from the positions in the pattern and in the text: '*' tries the lengths it
// may have, '**/' stands for any number of directories
bool globFrom(const std::string &pattern, size_t p, const std::string &text, size_t t) {
  while (p < pattern.size()) {
    char c = pattern[p];
    if (c == '*') {
      bool whole = pattern.compare(p, 2, "**") == 0 && (p == 0 || pattern[p - 1] == '/') &&
                   (p + 2 == pattern.size() || pattern[p + 2] == '/');
      if (whole && p + 2 == pattern.size()) {
        return true; // "**" at the end: everything inside
      }
      if (whole) {
        for (;;) { // "a/**/b": zero or more directories in between
          if (globFrom(pattern, p + 3, text, t)) {
            return true;
          }
          size_t slash = text.find('/', t);
          if (slash == std::string::npos) {
            return false;
          }
          t = slash + 1;
        }
      }
      size_t end = t;
      while (end < text.size() && text[end] != '/') {
        end++;
      }
      for (size_t next = end + 1; next-- > t;) { // the longest match first
        if (globFrom(pattern, p + 1, text, next)) {
          return true;
        }
      }
      return false;
    }
    if (t >= text.size()) {
      return false;
    }
    if (c == '?') {
      if (text[t] == '/') {
        return false;
      }
    } else if (c == '[') {
      size_t from = p + 1;
      size_t close = from < pattern.size() && pattern[from] == ']' ? from + 1 : from; // "[]]" has ']' inside
      close = pattern.find(']', close);
      if (close == std::string::npos) {
        if (text[t] != '[') { // not a class: '[' is a plain character
          return false;
        }
      } else {
        if (text[t] == '/' || !charClassMatch(pattern.substr(from, close - from), text[t])) {
          return false;
        }
        p = close; // the ']' is consumed by the '++' below
      }
    } else if (c == '\\' && p + 1 < pattern.size()) { // an escaped character is a plain one
      p++;
      if (text[t] != pattern[p]) {
        return false;
      }
    } else if (text[t] != c) {
      return false;
    }
    p++;
    t++;
  }
  return t == text.size();
}

// One pattern of the config as a rule. Returns false for a pattern that is nothing
bool parseRule(const std::string &line, IgnoreRule &rule) {
  std::string text = rtrim(line); // the spaces at the end are not a part of the pattern
  if (text.empty()) {
    return false;
  }
  if (text[0] == '!') {
    rule.negated = true;
    text = text.substr(1);
  }
  if (!text.empty() && text.back() == '/') {
    rule.dirOnly = true;
    text.pop_back();
  }
  if (!text.empty() && text[0] == '/') {
    rule.anchored = true;
    text = text.substr(1);
  } else {
    rule.anchored = text.find('/') != std::string::npos;
  }
  if (text.empty()) {
    return false;
  }
  rule.pattern = text;
  return true;
}

} // namespace

// ---------------------------------------------------------------------
// the matcher

bool globMatch(const std::string &pattern, const std::string &text) {
  return globFrom(pattern, 0, text, 0);
}

// ---------------------------------------------------------------------
// the patterns

void BoIgnore::setPatterns(const std::vector<std::string> &patterns) {
  m_patterns = patterns;
  m_rules.clear();
  for (const std::string &pattern : patterns) {
    IgnoreRule rule;
    if (parseRule(pattern, rule)) {
      m_rules.push_back(rule);
    }
  }
}

bool BoIgnore::matches(const std::string &relPath, bool isDir) const {
  size_t nameStart = relPath.find_last_of('/');
  std::string name = nameStart == std::string::npos ? relPath : relPath.substr(nameStart + 1);
  bool ignored = false; // the last pattern that matches wins
  for (const IgnoreRule &rule : m_rules) {
    if (rule.dirOnly && !isDir) {
      continue;
    }
    bool hit = false;
    if (rule.anchored) {
      hit = globMatch(rule.pattern, relPath);
    } else if (rule.pattern.find('/') == std::string::npos) {
      hit = globMatch(rule.pattern, name); // the name at any level
    } else {
      // the pattern is relative to any directory of the project
      size_t from = 0;
      while (from <= relPath.size() && !hit) {
        hit = globMatch(rule.pattern, relPath.substr(from));
        from = relPath.find('/', from);
        if (from == std::string::npos) {
          break;
        }
        from++;
      }
    }
    if (hit) {
      ignored = !rule.negated;
    }
  }
  return ignored;
}

bool BoIgnore::isIgnored(const std::string &relPath, bool isDir) const {
  if (m_rules.empty()) {
    return false;
  }
  size_t slash = relPath.find('/');
  while (slash != std::string::npos) { // a file of an ignored directory is ignored too
    if (matches(relPath.substr(0, slash), true)) {
      return true;
    }
    slash = relPath.find('/', slash + 1);
  }
  return matches(relPath, isDir);
}

// ---------------------------------------------------------------------
// what is ignored now

std::vector<std::string> listIgnored(const std::string &workdir, const BoIgnore &ignore) {
  std::vector<std::string> result;
  if (ignore.empty()) {
    return result;
  }
  std::error_code ec;
  fs::path root = fs::u8path(workdir);
  fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
  fs::recursive_directory_iterator end;
  while (!ec && it != end) {
    std::error_code ec2;
    bool isDirEntry = it->is_directory(ec2);
    std::error_code ec3;
    fs::path rel = fs::relative(it->path(), root, ec3);
    if (!ec2 && !ec3 && !rel.empty()) {
      std::string relPath = rel.generic_u8string();
      if (relPath == ".git" && isDirEntry) {
        it.disable_recursion_pending(); // the project of git itself is not synchronized
      } else if (ignore.matches(relPath, isDirEntry)) {
        result.push_back(relPath + (isDirEntry ? "/" : ""));
        if (isDirEntry) {
          it.disable_recursion_pending();
        }
      }
    }
    it.increment(ec);
  }
  std::sort(result.begin(), result.end());
  return result;
}

} // namespace bo
