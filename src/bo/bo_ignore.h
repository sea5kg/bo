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

#pragma once

#include <string>
#include <vector>

namespace bo {

// One pattern of 'bo ignore' (the syntax is the one of .gitignore)
struct IgnoreRule {
  std::string pattern; // without '!' and without the trailing '/'
  bool negated = false;   // the pattern starts with '!': it makes the file not ignored
  bool dirOnly = false;   // the pattern ended with '/': directories only
  bool anchored = false;  // the pattern has a '/': it is relative to the root of the project
};

// Does the glob of a pattern match the text ('/' as the separator): '*' and '?' do not
// match '/', a '[...]' class does not match '/', '**' matches everything
bool globMatch(const std::string &pattern, const std::string &text);

// The patterns of 'bo ignore' of a workdir ('ignore' of config.yml). The client does not
// look for the files and the directories matching them; it sends them to the server (IGNORE
// of the protocol), and the server keeps them with the target directory and does not read
// nor list what matches them there
class BoIgnore {
public:
  // The patterns as they are in the config, in their order. A pattern that is nothing (an
  // empty line, '!' alone) makes no rule
  void setPatterns(const std::vector<std::string> &patterns);

  bool empty() const {
    return m_rules.empty();
  }

  // The patterns as they were given, in their order (what goes to the server)
  const std::vector<std::string> &patterns() const {
    return m_patterns;
  }

  const std::vector<IgnoreRule> &rules() const {
    return m_rules;
  }

  // Does one of the patterns match the file or the directory itself (relative path with '/')?
  // The directories of the path are not looked at here
  bool matches(const std::string &relPath, bool isDir) const;

  // Is the file or the directory ignored: by a pattern of its own, or because one of its
  // directories is ignored (such a file can not be included back)
  bool isIgnored(const std::string &relPath, bool isDir) const;

private:
  std::vector<std::string> m_patterns;
  std::vector<IgnoreRule> m_rules;
};

// The files and the directories of the project that are ignored now (a directory that is
// ignored as a whole is listed instead of its files, with '/' at the end)
std::vector<std::string> listIgnored(const std::string &workdir, const BoIgnore &ignore);

} // namespace bo
