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

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "bo_client_config.h"
#include "bo/bo_socket.h"

namespace bo {

// the answer of the server to a sent file
enum class FileReply { Accepted, Skipped };

// one entry of the list of the files of the server (the command LIST_FILES)
struct RemoteFile {
  std::string path; // relative to the directory that was listed, '/' as the separator
  bool isDir = false;
  long long size = 0;
  std::string md5; // 32 hex characters, or "-" when it was not asked for or could not be read
};

// What 'bo remote kill-process' did: confirmed — the user agreed to stop what was listed
// (false: nothing was stopped); how many were stopped and how many go on
struct KillResult {
  bool confirmed = false;
  int killed = 0;
  int survived = 0;
  std::string way; // how the server stopped them: SIGTERM, SIGKILL or TerminateProcess
};

// shows the lines of a list of processes (ready to print) and answers whether to go on
using ShowProcessLines = std::function<void(const std::vector<std::string> &lines)>;
using ConfirmKill = std::function<bool(size_t count)>;

// The client side of the protocol of bo (see docs/PROTOCOL.md).
// Connection problems are fatal: fatal() is called.
// The constructor connects and makes the connection TLS at once (checking the pinned
// fingerprint and the key of the server, asking about a server that is not known yet),
// then reads the welcome message
class BoClientSocketProtocol {
public:
  // homeDir: BO_HOME, for the identity of this machine (id.crt / id.key: the server only
  // accepts a machine whose key is in its clients directories) and for known_hosts.
  // timeoutSec: the send/receive inactivity timeout (<= 0: no timeout)
  BoClientSocketProtocol(const ServerConfig &server, const std::string &homeDir, int timeoutSec);
  ~BoClientSocketProtocol();
  BoClientSocketProtocol(const BoClientSocketProtocol &) = delete;
  BoClientSocketProtocol &operator=(const BoClientSocketProtocol &) = delete;
  BoClientSocketProtocol(BoClientSocketProtocol &&other) noexcept;
  BoClientSocketProtocol &operator=(BoClientSocketProtocol &&other) noexcept;

  const std::string &welcome() const {
    return m_welcome;
  }

  void sendParam(const std::string &name, const std::string &value);
  void sendParam(const std::string &name, long long value);

  // The next action of the server ("ACTIONS_COMPLETED", "ACTION_..." or "" if the connection is lost)
  std::string actionRequest();

  // Reads the next part of the output of a remote command. Returns true while the output continues
  bool outputRequest();

  // LIST_PROCESSES: the processes of the server — bo (the ones bo started), bo-long (with
  // their logs) or all (of the whole system). lines: ready to print. Returns false with the
  // error when the server did not list them
  bool listProcesses(const std::string &scope, std::vector<std::string> &lines, std::string &error);

  // KILL_PROCESS: the processes of the server whose command matches the expression are
  // listed and shown — nothing is stopped yet; several: every match (KILL_PROCESSES),
  // otherwise the server wants exactly one. confirm: does the user go on? Then they are
  // stopped (hard: at once). Returns false with the reason when the server refused or the
  // connection was lost
  bool killProcesses(
      const std::string &expression, bool several, bool hard, const ShowProcessLines &show,
      const ConfirmKill &confirm, KillResult &result, std::string &error
  );

  // RUN_COMMAND_NOWAIT: the server starts the command in the background. pid: the number of
  // the process there, logPath: the file its output goes to. Returns false with the reason
  // when the server did not start it (it does not know the command either)
  bool startCommand(
      const std::vector<std::string> &cmd, long long &pid, std::string &logPath, std::string &error
  );

  // The exit status of the last remote command or -1 if it is unknown
  int lastExitStatus() const {
    return m_lastExitStatus;
  }

  // The files and the directories of a directory of the server (path: relative to
  // target_dir, "" is target_dir itself), sorted by path. withMd5: the md5 of every file is
  // asked for too (the server reads all the files then). Returns false with the error when
  // the server refused: a missing directory, or a server that does not know LIST_FILES
  bool listFiles(const std::string &path, bool withMd5, std::vector<RemoteFile> &files, std::string &error);

  // The files the server knows in the cache of its files — it brings the cache in line with
  // its disk first, so the files made on the server itself are there too. path: relative to
  // target_dir ("" — everything); exactFile — that file only, otherwise that file and
  // everything inside the directory of that path. Returns false with the error when the
  // server refused: a missing path, or a server that does not know LIST_CACHED_FILES
  bool listCachedFiles(const std::string &path, bool exactFile, std::vector<RemoteFile> &files, std::string &error);

  // Takes the file of the server (path: relative to target_dir) into localPath — the
  // directories that are missing are made. The file is written to a temporary file first and
  // moved to localPath only when its md5 is the one the server named. md5 and size: what was
  // received. Skipped: the server could not send the file, it could not be written here, or
  // what came is not what the server named — the reason is in lastSkipReason()
  FileReply getFile(const std::string &path, const std::string &localPath, std::string &md5, long long &size);

  // Sends the file. Skipped: the server could not move the file into place (it is locked or
  // not writable) and goes on with the other files; the reason is in lastSkipReason()
  FileReply sendFile(const std::string &filepath);

  // The same for the data that is in the memory already (name: what it is, for the errors)
  FileReply sendData(const std::string &data, const char *name);

  const std::string &lastSkipReason() const {
    return m_skipReason;
  }

private:
  std::string readReply(size_t maxSize);
  // the answer of the server to a file: ACCEPTED, SKIPPED with the reason, or the end
  FileReply readFileReply();
  // the answers to a command that lists the files: one entry per FILE_REQUEST, until
  // FILES_COMPLETED (the command is sent by the caller)
  bool readFileList(std::vector<RemoteFile> &files, std::string &error);
  // reads size bytes and throws them away (a file the server sends although it is not wanted)
  void discardBytes(long long size);
  // the TLS handshake with the certificate of this machine, then the checks of the server
  void establishTls(const ServerConfig &server);
  // the server does not accept the key of this machine: show the key and where to add it
  void explainRefusedKey();
  // is the key of the server trusted, or does the user trust it now?
  void checkServerKey(const ServerConfig &server, const std::string &hash);

  Socket m_socket;
  std::string m_welcome;
  std::string m_homeDir;
  std::string m_skipReason;
  int m_lastExitStatus;
};

} // namespace bo
