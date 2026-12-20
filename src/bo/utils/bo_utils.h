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

#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen_t = int;
using ssize_t = SSIZE_T; // в MSVC нет ssize_t
#define CLOSE_SOCKET(s) closesocket(s)
#define SHUTDOWN_WRITE SD_SEND
#define SOCKET_ERRNO WSAGetLastError()
#define ECONNREFUSED_WIN WSAECONNREFUSED
#define EAGAIN_WIN WSAEWOULDBLOCK
#define ETIMEDOUT_WIN WSAETIMEDOUT
#define ECONNRESET_WIN WSAECONNRESET
#define ECONNABORTED_WIN WSAECONNABORTED
#define EPIPE_WIN WSAESHUTDOWN
typedef SOCKET BoSocketHandle;
constexpr BoSocketHandle BO_INVALID_SOCKET = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#define CLOSE_SOCKET(s) ::close(s)
#define SHUTDOWN_WRITE SHUT_WR
#define SOCKET_ERRNO errno
#define ECONNREFUSED_WIN ECONNREFUSED
#define EAGAIN_WIN EAGAIN
#define ETIMEDOUT_WIN ETIMEDOUT
#define ECONNRESET_WIN ECONNRESET
#define ECONNABORTED_WIN ECONNABORTED
#define EPIPE_WIN EPIPE
typedef int BoSocketHandle;
constexpr BoSocketHandle BO_INVALID_SOCKET = -1;
#endif

namespace bo {

[[noreturn]] void fatal(int code, const std::string &msg);

std::string trim(const std::string &s);
std::string rtrim(const std::string &s);
std::string ltrim(const std::string &s);
bool startsWith(const std::string &s, const std::string &prefix);
std::vector<std::string> split(const std::string &s, char sep);
std::string toLower(std::string s);
// Paths everywhere in bo are utf-8 strings, on windows as well
std::string envVar(const std::string &name);
#ifdef _WIN32
std::wstring utf8ToWide(const std::string &text);
std::string wideToUtf8(const std::wstring &wide);
#endif
// stdio fopen with a utf-8 path and a stdio mode ("rb", "wb")
FILE *openFile(const std::string &path, const char *mode);

// The full path of the running program (bo / bo.exe), or an empty string when it is unknown
std::string executablePath();

std::string md5_by_string(const std::string &str);
std::string md5_by_file(const std::string &filepath); // empty string if the file can not be read
bool md5_of_file(const std::string &filepath, std::string &md5);

// join baseDir with a relative path ('/' or '\' as separators).
// Returns false with an error if the path is absolute or leads outside of baseDir
bool safeJoin(const std::string &baseDir, const std::string &relPath, std::string &result, std::string &error);

std::string shellQuote(const std::string &s); // quoting of a shell argument
// a command line for a shell: the first argument as is, the others are quoted and appended
std::string shellCommandLine(const std::vector<std::string> &args);
// the list format of the protocol (the repr of a python list), e.g. ['echo hi']
std::string pythonStringRepr(const std::string &s);
std::string pythonListRepr(const std::vector<std::string> &items);

std::string jsonEscape(const std::string &s);
std::string jsonArray(const std::vector<std::string> &items);
// Parses a JSON document. Returns false if the text is not valid JSON.
// isStringArray: the document is an array and all its elements are strings (they are put into items)
bool jsonParseStringArray(const std::string &text, std::vector<std::string> &items, bool &isStringArray);

std::string formatCtime(long long unixSeconds); // like time.ctime() without the newline
// A question to the user: only "y"/"yes" is yes. answered: an answer was given at all (false
// when the standard input is not a terminal: a script, cron) — without an answer it is no
bool askYesNo(const std::string &question, bool &answered);

bool isFile(const std::string &path);
bool isDir(const std::string &path);
bool fileSize(const std::string &path, long long &size);
bool makeDirs(const std::string &path);
bool removeFile(const std::string &path);
bool fileMtime(const std::string &path, long long &seconds, long long &nanoseconds);
bool fileMode(const std::string &path, unsigned int &mode);
bool setFileMode(const std::string &path, unsigned int mode);
// Replaces the file 'to' with the file 'from' (the target is replaced on posix and on windows).
// error: the reason of the failure, empty when the file is moved; nativeCode: the code of the
// system for it (errno, GetLastError), 0 when there is no failure
bool replaceFile(const std::string &from, const std::string &to, std::string &error, int &nativeCode);

// Can a failure of replaceFile go away by waiting? Only a file that another program holds for a
// moment can (on windows: an antivirus, an indexer, an editor that has the target open); a
// directory in the place of the file, a read-only file, a directory without the right to write,
// a disk without space can not — and waiting for them only holds the work
bool replaceFailureMayHeal(const std::string &to, int nativeCode);

// How many times a move into place is tried while the target is busy, and the pauses between
// the attempts (milliseconds)
constexpr int REPLACE_ATTEMPTS = 5;
constexpr int REPLACE_PAUSE_MS[REPLACE_ATTEMPTS - 1] = {500, 1000, 2000, 4000};

// Moves the file into the place of another one like replaceFile, and tries again while the
// target is busy: REPLACE_ATTEMPTS times with the growing pauses. What waiting can not mend is
// said at once. onAttempt is told of every failure that a pause follows. Returns false with the
// reason of the last failure
bool moveFileIntoPlace(
    const std::string &from, const std::string &to, const std::function<void(const std::string &)> &onAttempt,
    std::string &error
);

bool readFile(const std::string &path, std::string &content);
bool writeFile(const std::string &path, const std::string &content);
// a new empty file in the dir (or in the system temp dir if the dir is empty)
std::string
createTempFile(const std::string &dir, const std::string &prefix, const std::string &suffix, std::string &error);
// remove the directory startDir if it is empty, then its parent, up to stopDir (stopDir is kept)
void removeEmptyDirs(const std::string &startDir, const std::string &stopDir);
// all regular files of the dir recursively ('.git' directories are skipped), relative paths with '/'
std::vector<std::string> listFilesRecursive(const std::string &dir);

class BoIgnore;

// the same, without the files and the directories the patterns ignore ('bo ignore')
std::vector<std::string> listFilesRecursive(const std::string &dir, const BoIgnore &ignore);

class init_win_sockets {
public:
  init_win_sockets();
  ~init_win_sockets();
};

} // namespace bo
