// The settings of the server: bo-server.yml ('bo server init' creates the default one,
// 'bo server --config-dir <dir>' tells where it is). Covered:
//   - without bo-server.yml the server does not start and says where to get it
//   - 'bo server init': the default file, an empty directory for the keys of the machines and
//     the keys of the server (server.key, server.crt, server.pub); an existing file is kept
//   - port and 'clients' (the list of the directories with the keys of the machines) of the
//     settings: relative paths, several directories, one file per machine; a key of the old
//     settings (require_tls) is refused like any unknown one
//   - the keys decide who may connect (the connection is TLS, the client has to be one of
//   - 'allowed-dirs': the directories the clients may work in (inside them, relative, '..',
//     a symbolic link, an empty list, mistakes), and what 'bo sync' gets outside them
//   - the keys of the server itself: server.key, server.crt, server.pub in its directory (made
//     when missing), 'server-key-private' (the certificate and the public key are made from
//     the key), 'server-key-public'
//   - the cache of the files of the server (BoServerCacheFiles): the files received, deleted,
//     read from the disk by the scan and by the refresh, kept in the file, a base of an
//     earlier version, written from several threads
//   - an invalid file: the server does not start and says what is wrong
//   - the server stops on SIGTERM properly (what the windows service asks for too)
//   - 'bo win-service': the log, and on other systems the answers that need no service manager
//
// The exit code is 0 when every check passed.

#include <algorithm>
#include <chrono>
#include <iostream>
#include <thread>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "bo/bo_server.h"
#include "bo/server/bo_server_config.h"
#include "bo/crypto/bo_keys.h"
#include "bo_server_database.h"
#include "bo/utils/bo_yaml.h"
#include "bo_test_protocol.h"
#include "bo_test_utils.h"
#include "sqlite3.h"

namespace bo {
namespace test {

namespace {

// the temporary directory of a scenario: recreated empty
std::string scenarioDir(const std::string &name) {
  return prepareTestDir(pathJoin("test_bo_server", name));
}

// starts the server in the directory; when it did not start, the reason is in the message
bool checkStarted(TestServer &server, const std::string &dir, const std::string &message) {
  std::string error;
  bool started = server.start(dir, error); // first: the message is made of the error then
  return check(started, error.empty() ? message : message + ": " + error);
}

// 'bo server' in the directory: the server has to exit at once (a broken configuration)
RunResult serverExitsAtOnce(const std::string &dir, const std::vector<std::string> &extraArgs = {}) {
  std::vector<std::string> args = {"server"};
  for (const std::string &arg : extraArgs) {
    args.push_back(arg);
  }
  return runBo(args, dir, "", 20);
}

// the keys of the server in the directory: server.key, server.crt, server.pub
bool hasServerKeys(const std::string &dir) {
  return isFile(pathJoin(dir, "server.key")) && isFile(pathJoin(dir, "server.crt")) &&
         isFile(pathJoin(dir, "server.pub"));
}

// the last lines of the output of the server, one string; a windows server prints the
// path with backslashes — they are made '/'
std::string joinedTail(TestServer &server) {
  std::string output;
  for (const std::string &line : server.outputTail(50)) {
    output += line;
  }
  for (char &c : output) {
    if (c == '\\') {
      c = '/';
    }
  }
  return output;
}


// ---------------------------------------------------------------------
// without the settings the server does not start

void testWithoutConfig() {
  std::string dir = scenarioDir("without_config");
  RunResult result = serverExitsAtOnce(dir);
  check(result.exitCode == 22 && contains(result.output, "bo-server.yml is not found") &&
            contains(result.output, "bo server init"),
        "'bo server' without bo-server.yml: does not start, exit code 22 (got " + std::to_string(result.exitCode) +
            ": " + repr(result.output) + ")");
  std::string other = pathJoin(dir, "elsewhere");
  makeDirs(other);
  result = serverExitsAtOnce(dir, {"--config-dir", other});
  check(result.exitCode == 22 && contains(result.output, other),
        "'bo server --config-dir <dir>' without bo-server.yml: the directory is named in the error");
}

// ---------------------------------------------------------------------
// 'bo server init'

void testInit() {
  std::string dir = scenarioDir("init");
  RunResult result = runBo({"server", "init"}, dir);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string clientsDir = pathJoin(dir, "clients");
  bool created = result.exitCode == 0 && isFile(configPath) && isDir(clientsDir);
  check(created, "'bo server init': creates bo-server.yml and the directory clients (exit " +
                    std::to_string(result.exitCode) + ")");
  check(hasServerKeys(dir), "'bo server init': creates the keys of the server (server.key, server.crt, server.pub)");
  BoServerConfig serverConfig(dir);
  std::string error;
  bool loaded = serverConfig.load(error) && serverConfig.port() == 4319 &&
                serverConfig.clients() == std::vector<std::string>{clientsDir};
  check(loaded, "the default settings: port 4319, clients: ./clients" + (loaded ? "" : ": " + error));
  check(listDir(clientsDir).empty(), "the default clients directory is empty: nobody may connect yet");
  unsigned int mode = 0;
  check(fileMode(pathJoin(dir, "server.key"), mode) && mode == 0600,
        "the private key of the server is readable by the owner only (mode " + std::to_string(mode) + ")");
  std::string config;
  bool shown = readFile(configPath, config) && contains(result.output, configPath) &&
               contains(result.output, clientsDir) && contains(result.output, pathJoin(dir, "server.key")) &&
               contains(result.output, pathJoin(dir, "server.pub"));
  check(shown, "'bo server init' prints what it created");
  // the server uses these keys
  std::string fingerprint;
  Tls::certificateFingerprint(pathJoin(dir, "server.crt"), fingerprint, error);
  TestServer server;
  if (checkStarted(server, dir, "the server starts in the directory made by 'bo server init'")) {
    check(contains(joinedTail(server), "certificate sha256 " + fingerprint),
          "the server uses the keys made by 'bo server init'");
  }
}

void testInitExisting() {
  std::string dir = scenarioDir("init_existing");
  runBo({"server", "init"}, dir);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string before = "port: 4321\n";
  writeFile(configPath, before);
  for (const char *ext : {"key", "crt", "pub"}) { // the keys are lost
    removeFile(pathJoin(dir, std::string("server.") + ext));
  }
  RunResult result = runBo({"server", "init"}, dir);
  std::string after;
  bool kept = result.exitCode == 24 && readFile(configPath, after) && after == before &&
              contains(result.output, "already exists");
  check(kept, "'bo server init' with an existing bo-server.yml: it is not changed, exit code 24");
  check(hasServerKeys(dir) && contains(result.output, pathJoin(dir, "server.key")) &&
            !contains(result.output, "Created " + configPath),
        "'bo server init' with an existing bo-server.yml: the missing keys of the server are made");
}

void testInitOtherDir() {
  std::string dir = scenarioDir("init_other_dir");
  std::string other = pathJoin(dir, "new/nested");
  RunResult result = runBo({"server", "init", "--config-dir", other}, dir);
  bool created = result.exitCode == 0 && isFile(pathJoin(other, "bo-server.yml")) &&
                 isDir(pathJoin(other, "clients")) && hasServerKeys(other);
  check(created, "'bo server init --config-dir <dir>': the settings, the clients directory and the keys of the server"
                 " are created there");
}

// ---------------------------------------------------------------------
// the server with the default settings

void testDefaultSettings() {
  std::string dir = scenarioDir("default_settings");
  makeDirs(dir);
  runBo({"server", "init"}, dir); // the clients directory is empty until the keys are put there
  TestServer server;
  if (!checkStarted(server, dir, "the server starts with the default settings")) {
    return;
  }
  {
    RawClient client;
    check(startsWith(client.welcome, "FAILED the public key of this client is not in the keys file"),
          withGot("with the default settings nobody may connect: there are no keys, the client is refused",
                  client.welcome));
  }
  std::string output;
  for (const std::string &line : server.outputTail(50)) {
    output += line;
  }
  for (char &c : output) { // a windows server prints the path with backslashes
    if (c == '\\') {
      c = '/';
    }
  }
  check(contains(output, "nobody is accepted") && contains(output, pathJoin(dir, "clients")),
        "the log of the server tells that there are no keys and where they have to be put");
  std::string publicKey;
  std::string ownCryptoKey;
  readFile(testIdentity().pubPath, publicKey);
  readFile(testIdentityX25519().pubPath, ownCryptoKey); // the key of X25519 next to it, for the own crypto
  writeFile(pathJoin(pathJoin(dir, "clients"), "test-machine.pub"), publicKey + ownCryptoKey);
  RawClient accepted;
  check(accepted.tlsEstablished && startsWith(accepted.welcome, "Welcome to bo server"),
        withGot("a key file put into the clients directory while the server runs lets the machine in at once",
                accepted.welcome));
}

// ---------------------------------------------------------------------
// 'bo server init' and the keys of the settings

void testInitServerKey() {
  std::string dir = scenarioDir("init_server_key");
  makeDirs(dir);
  std::string keysDir = pathJoin(dir, "mykeys");
  makeDirs(keysDir);
  std::string error;
  Tls::ensureIdentity(keysDir, error); // its id.key is taken as the key of the server
  removeFile(pathJoin(keysDir, "id.crt"));
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string header = "port: " + std::to_string(SERVER_PORT) + "\n";
  writeFile(configPath, header + "server-key-private: mykeys/id.key\nserver-key-public: mykeys/server.pub\n");
  RunResult result = runBo({"server", "init"}, dir);
  bool made = result.exitCode == 24 && isFile(pathJoin(keysDir, "id.crt")) && isFile(pathJoin(keysDir, "server.pub")) &&
              contains(result.output, pathJoin(keysDir, "server.pub")) &&
              contains(result.output, pathJoin(keysDir, "id.crt"));
  check(made,
        "'bo server init' with 'server-key-private': the certificate and the public key of the key are made");
  // the private key of the settings is not there: nothing is made
  writeFile(configPath, header + "server-key-private: mykeys/missing.key\n");
  removeFile(pathJoin(keysDir, "id.crt"));
  result = runBo({"server", "init"}, dir);
  check(result.exitCode == 24 && contains(result.output, "The private key of the server is not found") &&
            !isFile(pathJoin(keysDir, "id.crt")),
        "'bo server init' with a 'server-key-private' that is not there: exit code 24, no key is made");
}

// ---------------------------------------------------------------------
// the cache of the files of the server (BoServerCacheFiles)

void testCacheFiles() {
  std::string dir = scenarioDir("cache_files");
  std::string target = pathJoin(dir, "target");
  std::string dbPath = pathJoin(dir, "cache.db");
  std::string error;
  BoServerCacheFiles cache;
  CachedFile file;
  std::vector<CachedFile> files;
  int count = 0;
  int targets = 0;
  bool read = false;
  std::vector<std::string> dirs;
  check(!cache.find(target, "a.txt", file) && !cache.list(target, files) &&
            !cache.updated(target, "a.txt", "x", 1, 0, 0, "", error) && contains(error, "not opened"),
        "the cache answers false while it is not opened");
  check(cache.open(dbPath, error) && isFile(dbPath), "the cache is made by open()");
  check(cache.updated(target, "src/a.txt", "md5-a", 10, 0, 0, "client-1", error) &&
            cache.find(target, "src/a.txt", file) && file.md5 == "md5-a" && file.size == 10 &&
            file.client == "client-1" && file.updatedAt.size() == 19,
        "a received file is remembered with its md5, size, the time and the client");
  check(cache.updated(target, "src/a.txt", "md5-a2", 12, 0, 0, "client-2", error) &&
            cache.find(target, "src/a.txt", file) && file.md5 == "md5-a2" && file.size == 12 &&
            file.client == "client-2",
        "the next update of the file replaces its row");
  check(cache.updated(target, "b.txt", "md5-b", 2, 0, 0, "client-1", error) && cache.list(target, files) &&
            files.size() == 2 && files[0].path == "b.txt" && files[1].path == "src/a.txt",
        "the files of the target directory, sorted by the path");
  check(cache.listUnder(target, "src", false, files) && files.size() == 1 && files[0].path == "src/a.txt" &&
            cache.listUnder(target, "src/a.txt", true, files) && files.size() == 1 && files[0].md5 == "md5-a2" &&
            cache.listUnder(target, "", true, files) && files.size() == 2,
        "listUnder: the files inside a directory, one file exactly, everything without a path");
  check(!cache.find(target + "/", "b.txt", file),
        "a target directory is kept as it is given: with a '/' at the end it is another one");
  check(cache.deleted(target, "b.txt", error) && !cache.find(target, "b.txt", file) && cache.list(target, files) &&
            files.size() == 1,
        "a deleted file is forgotten");
  check(cache.deleted(target, "b.txt", error), "deleting a file that is not in the cache is not an error");
  std::string target2 = pathJoin(dir, "target2");
  bool separate = cache.updated(target2, "b.txt", "other", 1, 0, 0, "c", error) && cache.count(count, targets) &&
                  count == 2 && targets == 0 && cache.targets(dirs) &&
                  dirs == std::vector<std::string>{target, target2}; // sorted
  check(separate, "the files of different target directories do not mix; nothing was read from the disk yet");

  // the scan: the files that are on the disk in the directory already
  writeFile(pathJoin(target, "old/one.txt"), "one\n");
  writeFile(pathJoin(target, "old/two.txt"), "two\n");
  makeDirs(pathJoin(target, ".git/objects"));
  writeFile(pathJoin(target, ".git/config"), "[core]\n");
  check(cache.scan(target, read, error) && read, "the scan of a target directory");
  check(cache.find(target, "old/one.txt", file) && file.md5 == md5_by_string("one\n") && file.size == 4 &&
            file.client.empty() && file.updatedAt.size() == 19,
        "a file from the disk: its md5, its size, the time of its modification, no client");
  check(!cache.find(target, ".git/config", file) && cache.find(target, "src/a.txt", file) && file.md5 == "md5-a2",
        "'.git' is not read; the row written by a client is kept");
  check(cache.count(count, targets) && count == 4 && targets == 1, // with the file of target2
        "the count of the files and of the target directories that were read");
  writeFile(pathJoin(target, "later.txt"), "later\n");
  check(cache.scan(target, read, error) && !read && !cache.find(target, "later.txt", file),
        "a target directory is read from the disk once: the scan alone does not see later changes");
  std::string notYet = pathJoin(dir, "not-created-yet");
  check(cache.scan(notYet, read, error) && read, "the scan of a directory that does not exist yet: no error");

  // refresh(): what changed on the disk since — a build, a hand
  writeFile(pathJoin(target, "made/by-the-build.txt"), "built\n");
  writeFile(pathJoin(target, "old/one.txt"), "one more line\n");
  removeFile(pathJoin(target, "old/two.txt"));
  writeFile(pathJoin(target, ".bo-1234.tmp"), "a file being received now\n");
  check(cache.refresh(target, error), "refresh() brings the cache in line with the disk");
  bool made = cache.find(target, "made/by-the-build.txt", file) && file.md5 == md5_by_string("built\n") &&
              file.client.empty() && cache.find(target, "later.txt", file);
  bool changed = cache.find(target, "old/one.txt", file) && file.md5 == md5_by_string("one more line\n");
  check(made && changed, "a file made on the server since and a file changed on the disk: read into the cache");
  check(!cache.find(target, ".bo-1234.tmp", file),
        "a temporary file of the server (a file being received) is not read");
  removeFile(pathJoin(target, ".bo-1234.tmp"));
  bool kept = cache.find(target, "old/two.txt", file) && cache.find(target, "src/a.txt", file) && file.md5 == "md5-a2";
  check(kept, "refresh() forgets nothing: the rows of the files that are not on the disk stay");
  check(cache.listOnDisk(target, "old", false, files) && files.size() == 1 && files[0].path == "old/one.txt" &&
            !cache.find(target, "old/two.txt", file),
        "listOnDisk: the row of a file that is gone from the disk is forgotten and not answered");
  bool counted = cache.count(count, targets) && count == 5 && targets == 2; // target and "not-created-yet"
  check(counted, "after the refresh: a.txt, old/one.txt, later.txt, the built one — and the file of target2");
  check(cache.refresh(notYet, error), "the refresh of a directory that does not exist is no error");

  // the cache is kept in the file
  cache.close();
  check(!cache.find(target, "old/one.txt", file) && cache.path().empty(), "the cache is closed: no answers");
  BoServerCacheFiles again;
  check(again.open(dbPath, error) && again.find(target, "src/a.txt", file) && file.md5 == "md5-a2" &&
            again.find(target, "made/by-the-build.txt", file) && !again.find(target, "old/two.txt", file),
        "the cache is kept in the file: the same when it is opened again");
  check(again.scan(target, read, error) && !read, "... and the target directory is not scanned again");

  // mistakes
  BoServerCacheFiles bad;
  check(!bad.open(pathJoin(dir, "no-such-dir/cache.db"), error) && contains(error, "Could not open"),
        "a database in a directory that does not exist: the error");
  check(!again.open(dbPath, error) && contains(error, "opened already"), "opening twice: the error");

  // a base of an earlier version: 'files' without the time of modification
  std::string oldPath = pathJoin(dir, "old-cache.db");
  sqlite3 *old = nullptr;
  bool oldMade = sqlite3_open(oldPath.c_str(), &old) == SQLITE_OK;
  if (oldMade) {
    oldMade = sqlite3_exec(
               old,
               "CREATE TABLE files (target_dir TEXT NOT NULL, path TEXT NOT NULL, md5 TEXT NOT NULL, "
               "size INTEGER NOT NULL, updated_at TEXT NOT NULL, client TEXT NOT NULL, "
               "PRIMARY KEY (target_dir, path)); "
               "CREATE TABLE targets (target_dir TEXT PRIMARY KEY, scanned_at TEXT NOT NULL); "
               "INSERT INTO files VALUES ('/old/target', 'x.txt', 'md5-x', 3, '2026-12-05 10:00:00', 'client-x');",
               nullptr, nullptr, nullptr
           ) == SQLITE_OK;
    sqlite3_close(old);
  }
  BoServerCacheFiles migrated;
  check(oldMade && migrated.open(oldPath, error) && migrated.find("/old/target", "x.txt", file) &&
            file.md5 == "md5-x" && file.client == "client-x" &&
            migrated.updated("/old/target", "y.txt", "md5-y", 1, 5, 6, "c", error) &&
            migrated.refresh("/old/target", error) && migrated.list("/old/target", files) && files.size() == 2,
        "a base of an earlier version is opened: the columns it lacks are added, the rows stay");
  check(migrated.setIgnorePatterns("/old/target", {"*.tmp"}, error) &&
            migrated.ignorePatterns("/old/target") == std::vector<std::string>{"*.tmp"},
        "... the table 'targets' gets the column of the patterns too");
  migrated.close();

  // the connections write from their own threads
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; t++) {
    threads.emplace_back([&again, target, t]() {
      std::string threadError;
      for (int i = 0; i < 200; i++) {
        std::string path = "thread-" + std::to_string(t) + "/file-" + std::to_string(i) + ".txt";
        again.updated(target, path, "md5", i, 0, 0, "thread", threadError);
        if (i % 2 == 0) {
          again.deleted(target, path, threadError);
        }
      }
    });
  }
  for (std::thread &thread : threads) {
    thread.join();
  }
  check(again.list(target, files) && files.size() == 4 + 4 * 100, // what was there + what every thread left
        "four threads write and delete at the same time: every file is in the cache exactly once");
  again.deleted(target2, "b.txt", error); // not needed by the other tests

  // the patterns of the client ('bo ignore'): what matches them is neither read nor given out
  std::vector<std::string> patterns = {"*.log", "build/"};
  bool patternsKept = again.setIgnorePatterns(target, patterns, error) && again.ignorePatterns(target) == patterns;
  check(patternsKept, "setIgnorePatterns(): the patterns are kept with the target directory");
  writeFile(pathJoin(target, "build/x.o"), "o\n");
  writeFile(pathJoin(target, "app.log"), "log\n");
  writeFile(pathJoin(target, "fresh.txt"), "fresh\n");
  bool notRead = again.refresh(target, error) && !again.find(target, "build/x.o", file) &&
                 !again.find(target, "app.log", file) && again.find(target, "fresh.txt", file);
  check(notRead, "refresh(): what matches the patterns is not read from the disk, the rest is");
  check(again.ignorePatterns(target) == patterns, "... and the patterns stay (the refresh does not touch them)");
  bool forgotten = again.setIgnorePatterns(target, {"fresh.txt"}, error) &&
                   !again.find(target, "fresh.txt", file) &&
                   again.ignorePatterns(target) == std::vector<std::string>{"fresh.txt"};
  check(forgotten, "other patterns: the rows of the files that match them are forgotten");
  bool hidden = again.setIgnorePatterns(target, {"made/"}, error) &&
                !again.find(target, "made/by-the-build.txt", file) &&
                again.updated(target, "made/by-hand.txt", "md5-h", 1, 0, 0, "c", error) &&
                again.listOnDisk(target, "", true, files) && !again.find(target, "made/by-hand.txt", file) &&
                std::none_of(files.begin(), files.end(), [](const CachedFile &item) {
                  return startsWith(item.path, "made/");
                });
  check(hidden, "listOnDisk: what matches the patterns is not given out — and is forgotten");
  check(again.setIgnorePatterns(target, {}, error) && again.ignorePatterns(target).empty(),
        "no patterns: an empty list clears them");
  std::string withPatterns = pathJoin(dir, "target-with-patterns-only");
  makeDirs(withPatterns);
  writeFile(pathJoin(withPatterns, "x.txt"), "x\n");
  bool stillRead = again.setIgnorePatterns(withPatterns, {"*.log"}, error) && again.scan(withPatterns, read, error) &&
                   read && again.find(withPatterns, "x.txt", file);
  check(stillRead, "the patterns of a directory that was not read yet: the scan still reads it");
  // refreshUnder(): only what was asked for is brought in line with the disk
  writeFile(pathJoin(target, "under/inside.txt"), "inside\n");
  writeFile(pathJoin(target, "outside.txt"), "outside\n");
  bool under = again.refreshUnder(target, "under", error) && again.find(target, "under/inside.txt", file) &&
               !again.find(target, "outside.txt", file);
  check(under, "refreshUnder(<directory>): only that directory is read");
  bool oneFile = again.refreshUnder(target, "outside.txt", error) && again.find(target, "outside.txt", file) &&
                 file.md5 == md5_by_string("outside\n");
  check(oneFile, "refreshUnder(<file>): that file");
  bool ignoredUnder = again.setIgnorePatterns(target, {"under/"}, error) &&
                      again.refreshUnder(target, "under", error) && !again.find(target, "under/inside.txt", file);
  check(ignoredUnder, "refreshUnder(): the patterns of the client count here too");
  check(again.setIgnorePatterns(target, {}, error) && again.refreshUnder(target, "no-such-thing", error),
        "refreshUnder() of a path that is not there: no error");
  again.close();
}

// ---------------------------------------------------------------------
// the base of the server on the wrapper of sea5kg (bo_server_database): what the cache of
// the files works through

// makes a base by hand, without the wrapper (a base of another version or another program)
void makeRawBase(const std::string &path, const std::string &sql) {
  sqlite3 *raw = nullptr;
  if (sqlite3_open(path.c_str(), &raw) == SQLITE_OK) {
    char *sqliteError = nullptr;
    sqlite3_exec(raw, sql.c_str(), nullptr, nullptr, &sqliteError);
    sqlite3_free(sqliteError);
    sqlite3_close(raw);
  }
}

// the updates the base remembers (the table db_version of the wrapper)
std::string installedUpdates(const std::string &path) {
  std::string versions;
  sqlite3 *raw = nullptr;
  if (sqlite3_open(path.c_str(), &raw) == SQLITE_OK) {
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(raw, "SELECT version_from || '->' || version_to FROM db_version ORDER BY rowid", -1,
                           &statement, nullptr) == SQLITE_OK) {
      while (sqlite3_step(statement) == SQLITE_ROW) {
        versions += " " + std::string(reinterpret_cast<const char *>(sqlite3_column_text(statement, 0)));
      }
      sqlite3_finalize(statement);
    }
    sqlite3_close(raw);
  }
  return versions;
}

bool sameFile(const server_file_info &a, const server_file_info &b) {
  return a.target_dir == b.target_dir && a.path == b.path && a.md5 == b.md5 && a.size == b.size &&
         a.updated_at == b.updated_at && a.client == b.client && a.mtime_sec == b.mtime_sec &&
         a.mtime_ns == b.mtime_ns;
}

void testServerDatabase() {
  std::string dir = scenarioDir("server_database");
  std::string dbPath = pathJoin(dir, "cache.db");
  std::string error;
  std::shared_ptr<server_database> db = server_database::create_by_path(dbPath, error);
  check(db != nullptr && isFile(dbPath), "create_by_path(): the base is made and opened");
  std::vector<server_file_info> files;
  bool fresh = db && db->get_file_infos("/t", files, error) && files.empty();
  check(fresh, "a new base has no files");
  server_file_info first;
  first.target_dir = "/t";
  first.path = "src/a.txt";
  first.md5 = "md5-a";
  first.size = 10;
  first.updated_at = "2026-12-16 10:00:00";
  first.client = "client-1";
  first.mtime_sec = 1700000000;
  first.mtime_ns = 5;
  server_file_info second = first;
  second.path = "it's a 'quoted' \\ name.txt";
  second.size = 5000000000LL; // more than a 32-bit number
  second.client = "";
  second.mtime_sec = 1700000001;
  second.mtime_ns = 0;
  server_file_info other = first;
  other.target_dir = "/t2/"; // as the clients give it: with a '/' at the end it is another one
  bool added = db->add_file_info(first, error) && db->add_file_info(second, error) &&
               db->add_file_info(other, error) && db->get_file_infos("/t", files, error) && files.size() == 2 &&
               sameFile(files[0], second) && sameFile(files[1], first);
  check(added, withGot("add_file_info(): the files are written and read back as they were, sorted by the path; "
                       "the target directories do not mix", error));
  first.md5 = "md5-a2";
  check(db->add_file_info(first, error) && db->get_file_infos("/t", files, error) && files.size() == 2 &&
            sameFile(files[1], first),
        "add_file_info() of the file that is there already: its row is replaced");
  check(db->remove_file_info("/t", "src/a.txt", error) && db->get_file_infos("/t", files, error) &&
            files.size() == 1 && sameFile(files[0], second) && db->remove_file_info("/t", "no-such-file", error),
        "remove_file_info(); removing a file that is not there is not an error");
  int count = 0;
  int targets = 0;
  std::vector<std::string> dirs;
  bool counted = db->count(count, targets, error) && count == 2 && targets == 0 &&
                 db->get_target_dirs(dirs, error) && dirs == (std::vector<std::string>{"/t", "/t2/"});
  check(counted, "count() and get_target_dirs(): the files of both directories, nothing read from the disk yet");

  // the files of the disk: the row of 'second' remembers the same time of modification, so
  // it is not read; a changed one is read and keeps its client; a new one is read; one that
  // can not be read is left out
  server_file_info changed = first;
  changed.path = "changed.txt";
  changed.client = "client-x";
  changed.mtime_sec = 100;
  changed.mtime_ns = 0;
  db->add_file_info(changed, error);
  std::vector<server_disk_file> disk;
  auto onDisk = [&disk](const std::string &path, long long sec, long long ns) {
    server_disk_file file;
    file.path = path;
    file.full = "/disk/" + path;
    file.mtime_sec = sec;
    file.mtime_ns = ns;
    file.updated_at = "2026-12-16 12:00:00";
    disk.push_back(file);
  };
  onDisk("changed.txt", 200, 0);
  onDisk("gone.txt", 300, 0);
  onDisk("new.txt", 400, 1);
  onDisk(second.path, second.mtime_sec, second.mtime_ns);
  int read = 0;
  server_disk_reader reader = [&read](const std::string &full, std::string &md5, long long &size) {
    read++;
    md5 = "md5-of " + full;
    size = 7;
    return full != "/disk/gone.txt"; // it is being written now, or it is gone
  };
  bool scanned = true;
  bool applied = db->is_scanned("/t", scanned, error) && !scanned &&
                 db->apply_disk_files("/t", disk, true, "2026-12-16 11:00:00", reader, error) &&
                 db->get_file_infos("/t", files, error);
  server_file_info fromDisk = changed;
  fromDisk.md5 = "md5-of /disk/changed.txt";
  fromDisk.size = 7;
  fromDisk.updated_at = "2026-12-16 12:00:00";
  fromDisk.mtime_sec = 200;
  fromDisk.mtime_ns = 0;
  server_file_info made = fromDisk;
  made.path = "new.txt";
  made.client = "";
  made.md5 = "md5-of /disk/new.txt";
  made.mtime_sec = 400;
  made.mtime_ns = 1;
  check(applied && read == 3 && files.size() == 3 && sameFile(files[0], fromDisk) && sameFile(files[1], second) &&
            sameFile(files[2], made),
        withGot("apply_disk_files(): what did not change is not read, what changed keeps its client, "
                "what can not be read is left out", error));
  check(db->is_scanned("/t", scanned, error) && scanned,
        "apply_disk_files() with markScanned: the directory is read since then");

  // the patterns of 'bo ignore'
  std::vector<std::string> patterns = {"*.log", "build/"};
  std::vector<std::string> kept;
  bool withPatterns = db->set_ignore_patterns("/t", patterns, {"new.txt"}, error) &&
                      db->get_ignore_patterns("/t", kept, error) && kept == patterns &&
                      db->get_file_infos("/t", files, error) && files.size() == 2 &&
                      db->is_scanned("/t", scanned, error) && scanned;
  check(withPatterns, withGot("set_ignore_patterns(): the patterns are kept, the forgotten files are removed, "
                              "the time of the reading stays", error));
  bool onlyPatterns = db->set_ignore_patterns("/t2/", {"*.tmp"}, {}, error) &&
                      db->get_ignore_patterns("/t2/", kept, error) &&
                      kept == std::vector<std::string>{"*.tmp"} && db->is_scanned("/t2/", scanned, error) &&
                      !scanned && db->count(count, targets, error) && targets == 2;
  check(onlyPatterns, "... a directory known by the patterns of its client only is not read: the time stays empty");
  check(db->set_ignore_patterns("/t2/", {}, {}, error) && db->get_ignore_patterns("/t2/", kept, error) &&
            kept.empty(),
        "patterns that are none: the directory keeps its row and has no patterns");
  check(installedUpdates(dbPath) == " initial->v001 v001->v002",
        "the base remembers the updates that were installed (db_version)");
  db.reset(); // closed
  std::shared_ptr<server_database> again = server_database::create_by_path(dbPath, error);
  check(again && again->get_file_infos("/t", files, error) && files.size() == 2 && sameFile(files[0], fromDisk) &&
            again->get_ignore_patterns("/t", kept, error) && kept == patterns,
        "the base is kept in the file: the same when it is opened again");

  // a base of the server of an earlier version: no db_version, 'files' without the time of
  // modification, 'targets' without the patterns
  std::string oldPath = pathJoin(dir, "old.db");
  makeRawBase(oldPath,
              "CREATE TABLE files (target_dir TEXT NOT NULL, path TEXT NOT NULL, md5 TEXT NOT NULL, "
              "size INTEGER NOT NULL, updated_at TEXT NOT NULL, client TEXT NOT NULL, "
              "PRIMARY KEY (target_dir, path)); "
              "CREATE TABLE targets (target_dir TEXT PRIMARY KEY, scanned_at TEXT NOT NULL); "
              "INSERT INTO files VALUES ('/old/target', 'x.txt', 'md5-x', 3, '2026-12-05 10:00:00', 'client-x');");
  server_file_info oldRow = first;
  oldRow.target_dir = "/old/target";
  oldRow.path = "x.txt";
  oldRow.md5 = "md5-x";
  oldRow.size = 3;
  oldRow.updated_at = "2026-12-05 10:00:00";
  oldRow.client = "client-x";
  oldRow.mtime_sec = 0;
  oldRow.mtime_ns = 0;
  std::shared_ptr<server_database> old = server_database::create_by_path(oldPath, error);
  bool migrated = old && old->get_file_infos("/old/target", files, error) && files.size() == 1 &&
                  sameFile(files[0], oldRow) && old->add_file_info(second, error) &&
                  old->set_ignore_patterns("/old/target", {"*.tmp"}, {}, error) &&
                  installedUpdates(oldPath) == " initial->v001 v001->v002";
  check(migrated, withGot("a base of an earlier version is opened: the columns it lacks are added by the updates, "
                          "the rows stay", error));

  // a base of another program, and a file that is not a base at all
  std::string foreign = pathJoin(dir, "foreign.db");
  makeRawBase(foreign, "CREATE TABLE files (id INTEGER PRIMARY KEY, name TEXT); INSERT INTO files VALUES (1, 'a');");
  std::shared_ptr<server_database> no = server_database::create_by_path(foreign, error);
  check(!no && contains(error, "Could not open the base") && contains(error, "another program") &&
            installedUpdates(foreign).empty(),
        withGot("a base of another program: it is refused, the reason is named, nothing is written into it", error));
  std::string text = pathJoin(dir, "text.db");
  writeFile(text, "this is not a database\n");
  no = server_database::create_by_path(text, error);
  check(!no && contains(error, "not a database"), "a file that is not a base at all: the reason of sqlite");
}

// ---------------------------------------------------------------------
// the port and the directory of the settings

void testPort() {
  std::string dir = scenarioDir("port");
  makeDirs(dir);
  writeFile(pathJoin(dir, "bo-server.yml"), "port: 4339\n");
  TestServer server;
  server.setPort(4339);
  std::string error;
  if (!checkStarted(server, dir, "'port' of the settings: the server listens on it")) {
    return;
  }
  RawClient client(4339);
  check(startsWith(client.welcome, "Welcome to bo server"), "the server answers on the port of the settings");
  std::string connectError;
  Socket defaultPort = Socket::connect(SERVER_HOST, SERVER_PORT, 1, connectError);
  bool closed = !defaultPort.isValid();
  defaultPort.close();
  check(closed, "the default port is not used when the settings say another one");
}

void testConfigDir() {
  std::string dir = scenarioDir("config_dir");
  std::string configDir = pathJoin(dir, "settings");
  std::string serverDir = pathJoin(dir, "elsewhere");
  makeDirs(configDir);
  makeDirs(serverDir);
  writeFile(pathJoin(configDir, "bo-server.yml"), "port: " + std::to_string(SERVER_PORT) + "\n");
  TestServer server;
  server.setExtraArgs({"--config-dir", configDir});
  std::string error;
  checkStarted(server, serverDir, "'bo server --config-dir <dir>': the settings are taken from another directory");
}

// ---------------------------------------------------------------------
// the keys of the server: who may connect

void testClientsDirs() {
  std::string dir = scenarioDir("clients_dirs");
  makeDirs(dir);
  std::string first = pathJoin(dir, "keys/first");
  std::string second = pathJoin(dir, "keys/second");
  std::string publicKey;
  readFile(testIdentity().pubPath, publicKey);
  // two directories with relative paths: the first one is empty, the second one does not exist
  makeDirs(first);
  writeFile(pathJoin(dir, "bo-server.yml"),
            "port: " + std::to_string(SERVER_PORT) + "\nclients:\n  - keys/first\n  - keys/second\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "two clients directories with relative paths: the server starts")) {
      return;
    }
    RawClient client;
    check(startsWith(client.welcome, "FAILED the public key of this client"),
          "a clients directory that is empty and one that is missing: nobody may connect");
  }
  writeFile(pathJoin(first, "machine.pub"), publicKey);
  {
    TestServer server;
    if (!checkStarted(server, dir, "the server starts")) {
      return;
    }
    RawClient client;
    check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
          "a key file put into the first directory lets the machine in");
  }
  removeRecursively(first);
  makeDirs(second);
  writeFile(pathJoin(second, "machine.pub"), publicKey);
  {
    TestServer server;
    if (!checkStarted(server, dir, "the server starts")) {
      return;
    }
    RawClient client;
    check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
          "a key file in the second directory of the list lets the machine in");
    removeRecursively(second);
    RawClient refused;
    check(startsWith(refused.welcome, "FAILED the public key of this client"),
          "a clients directory that disappears: nobody may connect");
  }
}

void testClientsKey() {
  std::string dir = scenarioDir("clients_key");
  makeDirs(dir);
  std::string identities = pathJoin(dir, "identities");
  std::string knownDir = pathJoin(identities, "known");
  std::string unknownDir = pathJoin(identities, "unknown");
  makeDirs(knownDir);
  makeDirs(unknownDir);
  std::string error;
  if (!Tls::ensureIdentity(knownDir, error) || !Tls::ensureIdentity(unknownDir, error)) {
    check(false, "the identities of the clients: " + error);
    return;
  }
  std::string publicKey;
  readFile(pathJoin(knownDir, "id.pub"), publicKey);
  writeFile(pathJoin(pathJoin(dir, "clients"), "known-machine.pub"), "# the machine of the test\n" + publicKey);
  writeFile(pathJoin(dir, "bo-server.yml"), "port: " + std::to_string(SERVER_PORT) + "\n");
  TestServer server;
  if (!checkStarted(server, dir, "the server starts with a key file in the clients directory")) {
    return;
  }
  {
    RawClient client(SERVER_PORT, knownDir);
    checkReply(client.welcome, "Welcome to bo server (" WSJCPP_APP_VERSION ")\nTARGET_DIR? ",
               "a machine whose key is in the clients directory is let in");
    checkReply(client.cmd("TARGET_DIR", "/tmp"), "ACCEPTED /tmp", "... and the session goes on");
  }
  {
    RawClient client(SERVER_PORT, unknownDir);
    check(startsWith(client.welcome, "FAILED the public key of this client is not in the keys file"),
          "a machine with another key is refused with the reason");
    std::string data;
    check(client.readAll(data) && data.empty(), "... nothing else is answered, the connection is closed");
  }
}

// ---------------------------------------------------------------------
// a broken settings file

void testInvalidSettings() {
  std::string dir = scenarioDir("invalid_settings");
  makeDirs(dir);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::vector<std::pair<std::string, std::string>> cases = {
      {"must be a number from 1 to 65535", "port: abc\n"},
      {"Unknown key 'prot'", "prot: 1\n"},
      {"'tls-impl' in " + configPath + " must be openssl or self-crypto (got 'self')", "tls-impl: self\n"},
      {"Unknown key 'require_tls'", "require_tls: false\n"}, // the settings of an earlier version
      {"'clients' in " + configPath + " must be the list of the directories with the keys", "clients: ./auth_keys\n"},
      {"'clients' in " + configPath + " has an empty path", "clients:\n  - ./auth_keys\n  - \n"},
      {"'rights' in " + configPath + " must be the mapping with 'default' and 'clients'", "rights: everybody\n"},
      {"Unknown key 'machines' in 'rights' of " + configPath, "rights:\n  machines: {}\n"},
      {"'clients' of 'rights' in " + configPath + " must be the mapping of the machines", "rights:\n  clients: []\n"},
      {"Unknown key 'speed' in 'default' of 'rights' (" + configPath + ")", "rights:\n  default:\n    speed: fast\n"},
      {"'remote-run' in 'default' of 'rights' (" + configPath + ") must be true or false",
       "rights:\n  default:\n    remote-run: yes\n"},
      {"'remote-ps' in 'bot' of 'clients' in 'rights' (" + configPath + ") must be none, bo or all",
       "rights:\n  clients:\n    bot:\n      remote-ps: maybe\n"},
      {"is not a YAML mapping", "{[not yaml"},
  };
  for (const auto &testCase : cases) {
    writeFile(configPath, testCase.second);
    RunResult result = serverExitsAtOnce(dir);
    check(result.exitCode == 23 && contains(result.output, testCase.first),
          "a broken bo-server.yml (" + repr(testCase.second) + "): the server does not start, exit code 23");
  }
}

// ---------------------------------------------------------------------
// the keys of the server itself: 'server-key-private', 'server-key-public'

void testServerKeys() {
  std::string dir = scenarioDir("server_keys");
  makeDirs(dir);
  std::string keysDir = pathJoin(dir, "mykeys");
  std::string keyPath = pathJoin(keysDir, "id.key");
  std::string certPath = pathJoin(keysDir, "id.crt");
  std::string pubPath = pathJoin(keysDir, "server.pub");
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string error;
  makeDirs(keysDir);
  Tls::ensureIdentity(keysDir, error); // its id.key is taken as the key of the server
  std::string otherDir = pathJoin(dir, "other_machine");
  makeDirs(otherDir);
  Tls::ensureIdentity(otherDir, error);
  std::string publicKey;
  readFile(testIdentity().pubPath, publicKey);
  writeFile(pathJoin(pathJoin(dir, "clients"), "test-machine.pub"), publicKey);
  std::string header = "port: " + std::to_string(SERVER_PORT) + "\n";
  auto settings = [&](const std::string &keys) { writeFile(configPath, header + keys); };

  // the private key is not there: the server does not start
  settings("server-key-private: mykeys/missing.key\n");
  RunResult missing = serverExitsAtOnce(dir);
  check(missing.exitCode == 31 && contains(missing.output, "The private key of the server is not found"),
        "'server-key-private' with a file that does not exist: the server does not start, exit code 31");

  // the public key is made from the private key, the certificate next to it is used
  settings("server-key-private: mykeys/id.key\nserver-key-public: mykeys/server.pub\n");
  std::string fingerprint;
  Tls::certificateFingerprint(certPath, fingerprint, error);
  {
    TestServer server;
    if (checkStarted(server, dir, "'server-key-private': the server starts with the key")) {
      std::string output = joinedTail(server);
      check(isFile(pubPath), "'server-key-public' with a file that does not exist: it is made from the private key");
      // under wine the path has the drive letter in front: only the rest of it is looked for
      bool told = contains(output, "the private key ") && contains(output, keyPath) &&
                  contains(output, "the certificate ") && contains(output, certPath) &&
                  contains(output, "certificate sha256 " + fingerprint);
      check(told, "the log of the server tells the key and the certificate it uses" +
                      (told ? "" : ": expected " + keyPath + ", " + certPath + ", sha256 " + fingerprint));
      RawClient client;
      check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
            "the server works with these keys: the client connects");
    }
  }

  // the certificate is made from the key when it is missing
  removeFile(certPath);
  {
    TestServer server;
    if (checkStarted(server, dir, "the server starts without a certificate next to the key")) {
      std::string made;
      Tls::certificateFingerprint(certPath, made, error);
      check(isFile(certPath) && !made.empty() && contains(joinedTail(server), "certificate sha256 " + made),
            "the certificate is made from the private key (the same path with .crt)");
    }
  }

  // the public key of another machine does not pass
  settings("server-key-private: mykeys/id.key\nserver-key-public: other_machine/id.pub\n");
  RunResult wrongPub = serverExitsAtOnce(dir);
  check(wrongPub.exitCode == 31 && contains(wrongPub.output, "does not belong to the private key"),
        "'server-key-public' with the key of another machine: the server does not start, exit code 31");

  // the certificate of another machine does not pass either
  std::string otherCert;
  readFile(pathJoin(otherDir, "id.crt"), otherCert);
  writeFile(certPath, otherCert);
  settings("server-key-private: mykeys/id.key\n");
  RunResult wrongCert = serverExitsAtOnce(dir);
  check(wrongCert.exitCode == 31 && contains(wrongCert.output, "does not belong to the private key"),
        "a certificate next to the key that belongs to another key: the server does not start, exit code 31");

  // mistakes in the settings
  std::vector<std::pair<std::string, std::string>> cases = {
      {"'server-key-public' in " + configPath + " goes only together with 'server-key-private'",
       "server-key-public: mykeys/server.pub\n"},
      {"'server-key-private' in " + configPath + " must be the path of the key", "server-key-private: []\n"},
      {"Unknown key 'server-key'", "server-key: mykeys/id.key\n"},
  };
  for (const auto &testCase : cases) {
    settings(testCase.second);
    RunResult result = serverExitsAtOnce(dir);
    check(result.exitCode == 23 && contains(result.output, testCase.first),
          "a broken bo-server.yml (" + repr(testCase.second) + "): the server does not start, exit code 23");
  }

  // without 'server-key-public' the public key of the server is the one of its certificate
  removeFile(certPath);
  settings("server-key-private: mykeys/id.key\n");
  TestServer server;
  if (checkStarted(server, dir, "'server-key-private' alone: the server starts")) {
    RawClient client;
    check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
          "the certificate is made from the key and is enough for the server");
  }
}


// ---------------------------------------------------------------------
// allowed-dirs: the directories the clients may work in

bool serverIsWindowsBinary(); // is defined below, with the test of the stop

// the answer of the server to TARGET_DIR of a raw client: "ACCEPTED ..." or "FAILED ..."
std::string targetDirAnswer(const std::string &targetDir) {
  RawClient client;
  if (!client.tlsEstablished) {
    return "no TLS: " + client.welcome;
  }
  return client.cmd("TARGET_DIR", targetDir);
}

void testAllowedDirs() {
  std::string dir = scenarioDir("allowed_dirs");
  makeDirs(dir);
  std::string allowed = pathJoin(dir, "allowed");
  std::string deep = pathJoin(dir, "allowed/deep/inside");
  std::string other = pathJoin(dir, "other");
  std::string sibling = pathJoin(dir, "allowed2"); // begins like the allowed one, but is not inside it
  makeDirs(allowed);
  makeDirs(deep);
  makeDirs(other);
  makeDirs(sibling);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string portLine = "port: " + std::to_string(SERVER_PORT) + "\n";

  // without the key any directory is allowed
  writeFile(configPath, portLine);
  {
    TestServer server;
    if (!checkStarted(server, dir, "without allowed-dirs: the server starts")) {
      return;
    }
    check(startsWith(targetDirAnswer(other), "ACCEPTED"), "without allowed-dirs: a client may work in any directory");
    check(contains(joinedTail(server), "Allowed directories: any"), "the log says that any directory is allowed");
  }

  // the list
  writeFile(configPath, portLine + "allowed-dirs:\n  - " + allowed + "\n  - " + deep + "\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "allowed-dirs: the server starts")) {
      return;
    }
    // a windows server under wine prints the paths with its drive letter: the ends are compared
    std::string log = joinedTail(server);
    bool named = contains(log, "Allowed directories (allowed-dirs): ") &&
                 contains(log, "/allowed_dirs/allowed, ") && contains(log, "/allowed/deep/inside");
    check(named, "the log names the allowed directories" + (named ? "" : ": " + repr(log)));
    bool inside = startsWith(targetDirAnswer(allowed), "ACCEPTED") &&
                  startsWith(targetDirAnswer(pathJoin(deep, "not-created-yet")), "ACCEPTED") &&
                  startsWith(targetDirAnswer(allowed + "/"), "ACCEPTED") &&
                  startsWith(targetDirAnswer(allowed + "/../allowed/x"), "ACCEPTED");
    check(inside, "the allowed directory, a directory inside it (also with a '/' at the end, with '..'): allowed");
    std::string refused = targetDirAnswer(other);
    check(startsWith(refused, "FAILED the target directory is not in allowed-dirs"),
          "a directory outside the list: FAILED with the reason");
    bool outside = startsWith(targetDirAnswer(sibling), "FAILED") && startsWith(targetDirAnswer(dir), "FAILED") &&
                   startsWith(targetDirAnswer(allowed + "/../other"), "FAILED");
    check(outside, "a directory that only begins like an allowed one, the one above, '..' out of it: FAILED");
#ifndef _WIN32
    std::string link = pathJoin(allowed, "link");
    if (serverIsWindowsBinary()) {
      std::cout << "SKIP: a symbolic link to a directory outside the list is not resolved by a windows server under "
                   "wine"
                << std::endl;
    } else if (::symlink(other.c_str(), link.c_str()) != 0) {
      check(false, "the symbolic link of the test is made");
    } else {
      check(startsWith(targetDirAnswer(link), "FAILED"),
            "a symbolic link to a directory outside the list: FAILED");
      removeFile(link);
    }
#endif
  }

  // a relative path is relative to the config directory
  std::string targets = pathJoin(dir, "targets");
  makeDirs(targets);
  writeFile(configPath, portLine + "allowed-dirs:\n  - ./targets\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "a relative allowed-dirs: the server starts")) {
      return;
    }
    bool relative = startsWith(targetDirAnswer(pathJoin(targets, "proj")), "ACCEPTED") &&
                    startsWith(targetDirAnswer(other), "FAILED");
    check(relative, "a relative path in allowed-dirs is relative to the config directory");
  }

  // one directory without a list
  writeFile(configPath, portLine + "allowed-dirs: " + allowed + "\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "allowed-dirs with one directory: the server starts")) {
      return;
    }
    bool one = startsWith(targetDirAnswer(allowed), "ACCEPTED") && startsWith(targetDirAnswer(other), "FAILED") &&
               contains(joinedTail(server), "NOTE: 'allowed-dirs'");
    check(one, "allowed-dirs with one directory: the same as a list with one path, a note in the log");
  }

  // an empty list: nobody
  for (int variant = 0; variant < 2; variant++) {
    writeFile(configPath, portLine + (variant == 0 ? "allowed-dirs:\n" : "allowed-dirs: []\n"));
    TestServer server;
    if (!checkStarted(server, dir, "allowed-dirs with an empty list: the server starts")) {
      return;
    }
    bool nobody = startsWith(targetDirAnswer(allowed), "FAILED") &&
                  contains(joinedTail(server), "Allowed directories: none");
    check(nobody, std::string(variant == 0 ? "'allowed-dirs:' without a value" : "'allowed-dirs: []'") +
                      ": nobody may work anywhere");
  }

  // mistakes
  writeFile(configPath, portLine + "allowed-dirs:\n  - \n");
  RunResult result = serverExitsAtOnce(dir);
  check(result.exitCode == 23 && contains(result.output, "'allowed-dirs' in " + configPath + " has an empty path"),
        "allowed-dirs with an empty path: the server does not start, exit code 23");
  writeFile(configPath, portLine + "allowed-dirs:\n  - " + dir + ": not-a-directory\n");
  result = serverExitsAtOnce(dir);
  check(result.exitCode == 23, "allowed-dirs with something that is not a path: the server does not start");

  // the client: a target directory outside the list is refused with the reason
  std::string workdir = pathJoin(dir, "work");
  std::string boHome = pathJoin(dir, "bo_home_of_the_client");
  std::string boHomeBefore = envVar("BO_HOME");
  makeDirs(boHome);
  writeFile(pathJoin(workdir, "a.txt"), "a\n");
  writeFile(configPath, portLine + "allowed-dirs:\n  - " + allowed + "\n");
  std::string error;
  std::string clientKey;
  Tls::ensureIdentity(boHome, error); // its key has to be in the clients of the server
  readFile(pathJoin(boHome, "id.pub"), clientKey);
  writeFile(pathJoin(pathJoin(dir, "clients"), "client-of-the-sync.pub"), clientKey);
  setEnvVar("BO_HOME", boHome);
  TestServer server;
  if (checkStarted(server, dir, "the server with allowed-dirs starts for the client")) {
    writeTestConfig(workdir, pathJoin(allowed, "proj"), boHome);
    result = runBo({"sync"}, workdir, "y\n");
    check(result.exitCode == 0 && isFile(pathJoin(allowed, "proj/a.txt")),
          "bo sync into an allowed directory works (exit " + std::to_string(result.exitCode) + ")");
#ifndef _WIN32
    // A symbolic link inside the target directory that leads out of the allowed directories:
    // neither a file is written through it nor one is deleted through it
    std::string link = pathJoin(allowed, "proj/link");
    std::string link2 = pathJoin(allowed, "proj/victim-link");
    if (serverIsWindowsBinary()) {
      std::cout << "SKIP: a symbolic link inside the target directory is not resolved by a windows server under wine"
                << std::endl;
    } else if (::symlink(other.c_str(), link.c_str()) != 0 || ::symlink(other.c_str(), link2.c_str()) != 0) {
      check(false, "the symbolic links of the test are made");
    } else {
      sleepSeconds(1.1);
      writeFile(pathJoin(workdir, "link/escaped.txt"), "through the link\n");
      result = runBo({"sync"}, workdir);
      check(result.exitCode == 7 && contains(result.output, "leads outside allowed-dirs") &&
                !exists(pathJoin(other, "escaped.txt")),
            "a symbolic link inside the target directory: the file is not written through it, the client gets the "
            "reason (exit code 7)");
      removeRecursively(pathJoin(workdir, "link"));
      removeFile(link);
      result = runBo({"sync"}, workdir);
      std::string victim = pathJoin(other, "victim.txt");
      bool cleaned = result.exitCode == 0 && writeFile(victim, "keep me\n");
      RawClient client;
      sendSnapshot(client, pathJoin(allowed, "proj"), snapshot({{"victim-link/victim.txt", deleteEntry()}}));
      client.recv(); // the answer to the snapshot
      client.send(ACTION_REQUEST);
      std::string reply = client.recv();
      check(cleaned && startsWith(reply, "FAILED the path leads outside allowed-dirs") && isFile(victim),
            "a deletion through a symbolic link outside the allowed directories: FAILED, the file stays");
      checkClosed(client, "after that the connection is closed");
      removeFile(link2);
    }
#endif
    writeTestConfig(workdir, pathJoin(other, "proj"), boHome);
    result = runBo({"sync"}, workdir, "y\n");
    check(result.exitCode == 13 && contains(result.output, "not in 'allowed-dirs' of bo-server.yml") &&
              !exists(pathJoin(other, "proj")),
          "bo sync into a directory outside allowed-dirs: exit code 13 with the reason, nothing is written");
  }
  setEnvVar("BO_HOME", boHomeBefore);
}

// ---------------------------------------------------------------------
// the rights of the clients: 'rights' in bo-server.yml

void testRights() {
  std::string dir = scenarioDir("rights");
  makeDirs(dir);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string header = "port: " + std::to_string(SERVER_PORT) + "\n";
  std::string error;
  writeFile(configPath, header);
  BoServerConfig plain(dir);
  RemoteRights everything;
  bool noRights = plain.load(error) && !plain.rightsListed();
  everything = plain.rightsOf("anybody");
  check(noRights && everything.run && everything.ps == RemoteScope::All && everything.kill == RemoteScope::None,
        "without 'rights' everything is allowed to every client — but no process may be stopped");
  writeFile(configPath, header + "rights:\n"
                              "  default:\n"
                              "    remote-run: false\n"
                              "  clients:\n"
                              "    build-bot:\n"
                              "      remote-ps: ALL\n"
                              "    guest:\n"
                              "      remote-ps: none\n"
                              "      remote-kill: bo\n");
  BoServerConfig config(dir);
  bool loaded = config.load(error) && config.rightsListed();
  RemoteRights unnamed = config.rightsOf("");
  RemoteRights bot = config.rightsOf("build-bot");
  RemoteRights guest = config.rightsOf("guest");
  check(loaded && !unnamed.run && unnamed.ps == RemoteScope::Bo && unnamed.kill == RemoteScope::None,
        "'default' is for the clients that are not named; what is not said there keeps its value (ps: bo, kill: none)");
  check(!bot.run && bot.ps == RemoteScope::All && bot.kill == RemoteScope::None,
        "a named client takes from 'default' what is not said for it; the values are read in any letters");
  check(!guest.run && guest.ps == RemoteScope::None && guest.kill == RemoteScope::Bo,
        "'none' and 'bo' are read for every right, remote-kill included");
  check(config.clientRights().size() == 2 && config.defaultRights().run == false,
        "the rights of 'default' and of the named clients are kept apart");

  // the example of README.md: a comment right after 'key:' and after a value
  writeFile(configPath, header + "rights:\n"
                              "  default:              # every machine that is not named in clients\n"
                              "    remote-run: false   # 'bo remote run' (also with -b)\n"
                              "    remote-ps: all\n"
                              "    remote-kill: bo\n"
                              "  clients:\n"
                              "    build-bot:          # the machine whose key lies in clients/build-bot.pub\n"
                              "      remote-ps: none\n"
                              "    guest:\n"
                              "      remote-run: false\n"
                              "      remote-ps: none\n");
  BoServerConfig commented(dir);
  bool withComments = commented.load(error) && commented.rightsListed() &&
                      !commented.defaultRights().run && commented.defaultRights().ps == RemoteScope::All &&
                      commented.defaultRights().kill == RemoteScope::Bo &&
                      commented.rightsOf("build-bot").ps == RemoteScope::None &&
                      commented.rightsOf("build-bot").kill == RemoteScope::Bo &&
                      commented.rightsOf("guest").ps == RemoteScope::None && commented.clientRights().size() == 2;
  check(withComments, withGot("a comment after 'key:' and after a value is allowed (the example of README.md)", error));

  // nothing is said: 'default:' and 'clients:' without fields are the values that are not said
  std::vector<std::string> nothings = {"", " # a comment", " null", " ~"};
  bool nothing = true;
  for (const std::string &empty : nothings) {
    writeFile(configPath, header + "rights:\n  default:" + empty + "\n  clients:\n");
    BoServerConfig cfg(dir);
    nothing = cfg.load(error) && cfg.rightsListed();
    RemoteRights said = cfg.rightsOf("anybody");
    nothing = nothing && said.run && said.ps == RemoteScope::Bo && said.kill == RemoteScope::None &&
              cfg.clientRights().empty();
    if (!nothing) {
      break;
    }
  }
  check(nothing, withGot("'default:' with nothing in it, a comment, null or ~: the values that are not said", error));
}

// ---------------------------------------------------------------------
// the rights in work: what a client may do on the server

// the list of the processes the server answers: one PROCESS_REQUEST per line
std::vector<std::string> readProcessList(RawClient &client) {
  std::vector<std::string> lines;
  for (int i = 0; i < 10000; i++) {
    std::string reply = client.cmd("PROCESS_REQUEST");
    if (reply == "PROCESSES_COMPLETED") {
      return lines;
    }
    lines.push_back(reply);
  }
  return lines;
}

void testRemoteRights() {
  std::string dir = scenarioDir("remote_rights");
  makeDirs(dir);
  std::string clientsDir = pathJoin(dir, "clients");
  makeDirs(clientsDir);
  std::string keyFile = pathJoin(clientsDir, "test-machine.pub");
  std::string publicKey;
  readFile(testIdentity().pubPath, publicKey);
  writeFile(keyFile, publicKey);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string header = "port: " + std::to_string(SERVER_PORT) + "\n";
  writeFile(configPath, header + "rights:\n"
                              "  default:\n"
                              "    remote-run: false\n"
                              "    remote-ps: none\n"
                              "  clients:\n"
                              "    test-machine:\n"
                              "      remote-run: true\n"
                              "      remote-ps: bo\n");
  const std::string byRights = " by the rights of the server";
  const std::string noRun = "FAILED remote run is not allowed for this client" + byRights;
  const std::string noPs = "FAILED remote ps is not allowed for this client" + byRights;
  std::string otherFile = pathJoin(clientsDir, "stranger.pub");
  {
    TestServer server;
    if (!checkStarted(server, dir, "the server starts with 'rights'")) {
      return;
    }
    std::string output;
    for (const std::string &line : server.outputTail(60)) {
      output += line;
    }
    check(contains(output, "Rights (rights): a client that is not named") && contains(output, "'test-machine'"),
          "the log of the server tells the rights");
    {
      RawClient client; // the key of the test lies in test-machine.pub
      client.cmd("TARGET_DIR", "/tmp");
      checkReply(client.cmd("RUN_COMMAND", "[\"echo hi\"]"), "ACCEPTED ['echo hi']",
                 "rights: a client with remote-run may run a command");
      std::vector<std::string> outputLines = client.readOutput();
      check(!outputLines.empty() && startsWith(outputLines.back(), "OUTPUT_FINISHED 0"), "... and the command is over");
      checkReply(client.cmd("LIST_PROCESSES"), "ACCEPTED bo", "rights: remote-ps: bo shows the processes of bo");
      std::vector<std::string> ofBo = readProcessList(client);
      check(ofBo.size() == 2 && contains(ofBo.back(), "nothing was started by bo"),
            "... (there are none in this server)");
      checkReply(client.cmd("LIST_PROCESSES", "all"),
                 "FAILED the processes of the whole system are not for this client (remote-ps must be all)" + byRights,
                 "rights: remote-ps: bo does not show the processes of the whole system");
      std::string data;
      check(client.readAll(data) && data.empty(), "... and the connection is closed");
    }
    // the same key in a file of another name is another client for 'rights' (the keys are
    // read on every connection)
    std::filesystem::rename(keyFile, otherFile);
    {
      RawClient client;
      checkReply(client.cmd("RUN_COMMAND", "[\"echo hi\"]"), noRun,
                 "rights: a client that is not named gets 'default': no remote run");
      std::string data;
      check(client.readAll(data) && data.empty(), "... and the connection is closed");
    }
    {
      RawClient client;
      checkReply(client.cmd("RUN_COMMAND_NOWAIT", "[\"echo hi\"]"), noRun,
                 "rights: the same for the command in the background");
      std::string data;
      check(client.readAll(data) && data.empty(), "... and the connection is closed");
    }
    {
      RawClient client;
      checkReply(client.cmd("LIST_PROCESSES"), noPs, "rights: remote-ps: none shows nothing");
    }
  }
  std::filesystem::rename(otherFile, keyFile);
  writeFile(configPath, header + "rights:\n  default:\n    remote-ps: all\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "'rights' with remote-ps: all: the server starts")) {
      return;
    }
    RawClient client;
    checkReply(client.cmd("LIST_PROCESSES", "all"), "ACCEPTED all",
               "rights: remote-ps: all shows the processes of the whole system");
    std::vector<std::string> lines = readProcessList(client);
    bool listed = !lines.empty() && startsWith(lines[0], "PROCESS ") && contains(lines[0], "PID");
    check(listed, "... and the list is not empty (the first line names the columns)");
  }
}

// ---------------------------------------------------------------------
// the server stops on SIGTERM (what the windows service asks for too)

std::string serverOutput(TestServer &server) {
  std::string output;
  for (const std::string &line : server.outputTail(50)) {
    output += line;
  }
  return output;
}

// SIGTERM is delivered to a posix process only: a windows binary under wine is killed at once
// (a windows service is stopped through the service manager instead, by the same BoServer::stop)
bool serverIsWindowsBinary() {
  return contains(toLower(trim(envVar("BO_TEST_SERVER"))), "wine");
}

void testGracefulStop() {
#ifndef _WIN32
  if (serverIsWindowsBinary()) {
    std::cout << "SKIP: SIGTERM is not delivered to a windows server (under wine it is killed at once)" << std::endl;
    return;
  }
  std::string dir = scenarioDir("graceful_stop");
  makeDirs(dir);
  writeFile(pathJoin(dir, "bo-server.yml"), "port: " + std::to_string(SERVER_PORT) + "\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "the server starts (to be stopped with SIGTERM)")) {
      return;
    }
    int exitCode = server.stopGracefully(10);
    check(exitCode == 0, "'bo server' stopped with SIGTERM: exit code 0 (got " + std::to_string(exitCode) + ")");
    check(contains(serverOutput(server), "Server stopped"), "the server says that it stopped");
  }
  {
    TestServer server;
    if (!checkStarted(server, dir, "the server starts again")) {
      return;
    }
    RawClient client; // connected and silent: the server has to close this connection itself
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    int exitCode = server.stopGracefully(15);
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    check(exitCode == 0 && elapsed >= 4.5 && elapsed < 12,
          "with an idle connection the server waits some seconds, closes it and exits with 0 (took " +
              std::to_string(elapsed) + " sec)");
    check(contains(serverOutput(server), "Closing 1 connection"), "the log names the connection that had to be closed");
  }
#endif
}

// ---------------------------------------------------------------------
// 'bo remote kill-process': KILL_PROCESS / KILL_APPLY — what the right 'remote-kill' allows

// the list of KILL_PROCESS: every line comes on PROCESS_REQUEST, then KILL_READY or FAILED (end)
std::vector<std::string> readKillList(RawClient &client, std::string &end) {
  std::vector<std::string> lines;
  for (int i = 0; i < 1000; i++) {
    std::string reply = client.cmd("PROCESS_REQUEST");
    if (reply == "KILL_READY" || startsWith(reply, "FAILED")) {
      end = reply;
      return lines;
    }
    lines.push_back(reply);
  }
  return lines;
}

// the number of the process from the output of 'bo remote run -b' (0 when there is none)
long long startedPid(const RunResult &result) {
  const std::string marker = "Started on the server: pid ";
  size_t at = result.output.find(marker);
  return at == std::string::npos ? 0 : std::atoll(result.output.c_str() + at + marker.size());
}

// is the process gone during this time (tenths of a second)?
bool goneIn(long long pid, int tenths) {
  for (int i = 0; i < tenths && processIsRunning(pid); i++) {
    sleepSeconds(0.1);
  }
  return !processIsRunning(pid);
}

// does 'bo remote ps' show the process bo started with this number as 'running' or 'exited'?
// (the number is the one of the system of the server: under wine it is not a number here)
bool psShows(const std::string &work, long long pid, const std::string &state) {
  RunResult ps = runBo({"remote", "ps"}, work, "");
  for (const std::string &line : split(ps.output, '\n')) {
    size_t first = line.find_first_not_of(' ');
    std::string text = first == std::string::npos ? "" : line.substr(first);
    if (startsWith(text, std::to_string(pid) + "  ") && contains(text, "  " + state + "  ")) {
      return true;
    }
  }
  return false;
}

bool psShowsGone(const std::string &work, long long pid, int tenths) {
  for (int i = 0; i < tenths && !psShows(work, pid, "exited"); i++) {
    sleepSeconds(0.1);
  }
  return psShows(work, pid, "exited");
}

void testRemoteKill() {
  const bool windows = serverIsWindowsBinary();
  std::string dir = scenarioDir("remote_kill");
  makeDirs(dir);
  runBo({"server", "init"}, dir); // the keys of the server
  std::string clientsDir = pathJoin(dir, "clients");
  std::string publicKey;
  std::string error;
  readFile(testIdentity().pubPath, publicKey);
  writeFile(pathJoin(clientsDir, "test-machine.pub"), publicKey);
  std::string home = parentDir(testIdentity().keyPath); // the CLI uses the same identity as the raw clients
  std::string work = prepareTestDir("test_bo_server/remote_kill/project");
  std::string target = prepareTestDir("test_bo_server/remote_kill/target");
  std::string fingerprint;
  Tls::certificateFingerprint(pathJoin(dir, "server.crt"), fingerprint, error);
  setEnvVar("BO_HOME", home);
  writeTestConfig(work, target, home, SERVER_PORT, {{"tls_fingerprint", fingerprint}});
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string header = "port: " + std::to_string(SERVER_PORT) + "\n";
  const std::string noRight = "FAILED remote kill-process is not allowed for this client by the rights of the server";
  {
    TestServer server; // without 'rights': nothing may be stopped
    if (!checkStarted(server, dir, "the server without 'rights' starts (nothing may be stopped)")) {
      return;
    }
    RawClient client;
    client.cmd("TARGET_DIR", "/tmp");
    checkReply(client.cmd("KILL_PROCESS", "sleep"), noRight,
               "remote-kill: without 'rights' a client may not stop anything");
    std::string data;
    check(client.readAll(data) && data.empty(), "... and the connection is closed");
    RunResult result = runBo({"remote", "kill-process", "-y", "nothing-such"}, work, "");
    check(result.exitCode == 15 && contains(result.output, "remote kill-process is not allowed for this client"),
          "'bo remote kill-process' without the right: exit code 15");
  }

  // remote-kill: bo — the processes bo started
  writeFile(configPath, header + "rights:\n  default:\n    remote-kill: bo\n");
  const std::string listHeader = "  PID  STATE    STARTED              CLIENT      COMMAND";
  const std::string stopText = windows ? "TerminateProcess" : "SIGTERM"; // what the server answers
  long long other = 0; // a process the test itself starts (not by bo)
  {
    TestServer server;
    if (!checkStarted(server, dir, "'rights' with remote-kill: bo: the server starts")) {
      return;
    }
    {
      RawClient client;
      client.cmd("TARGET_DIR", "/tmp");
      checkReply(client.cmd("KILL_PROCESS"), "FAILED KILL_PROCESS needs a regular expression",
                 "KILL_PROCESS without an expression: FAILED");
      checkClosed(client, "... and the connection is closed");
    }
    {
      RawClient client;
      client.cmd("TARGET_DIR", "/tmp");
      std::string reply = client.cmd("KILL_PROCESS", "([");
      check(startsWith(reply, "FAILED KILL_PROCESS is not a regular expression: "),
            withGot("KILL_PROCESS with a broken expression: FAILED with the reason", reply));
      checkClosed(client, "... and the connection is closed");
    }
    std::string sleeper = windows ? "ping -n 60 127.0.0.1" : "sleep 60";
    std::string sleeperRe = windows ? "^ping -n 60 127" : "^sleep 60$";
    RunResult started = runBo({"remote", "run", "-b", sleeper}, work, "");
    long long pid = startedPid(started);
    check(started.exitCode == 0 && pid > 0 && psShows(work, pid, "running"),
          "a process is started by bo in the background (pid " + std::to_string(pid) + ")");
    RunResult listed = runBo({"remote", "kill-process", sleeperRe}, work, "n\n");
    bool shown = listed.exitCode == 1 &&
                 contains(listed.output, "The processes of the server that match '" + sleeperRe + "':\n") &&
                 contains(listed.output, listHeader + "\n") && contains(listed.output, "  running  ") &&
                 contains(listed.output, "  " + sleeper + "\n") && contains(listed.output, "Kill 1 process? [y/N] ") &&
                 contains(listed.output, "Nothing is killed");
    check(shown, withGot("'bo remote kill-process <regexp>': the list and the question; 'n' — nothing is killed, "
                         "exit code 1", listed.output));
    check(psShows(work, pid, "running"), "... the process goes on");
    {
      RawClient client; // the exchange itself
      client.cmd("TARGET_DIR", "/tmp");
      checkReply(client.cmd("KILL_PROCESS", sleeperRe), "ACCEPTED KILL 1",
                 "KILL_PROCESS: ACCEPTED KILL <how many processes match>");
      std::string end;
      std::vector<std::string> lines = readKillList(client, end);
      bool theList = lines.size() == 2 && startsWith(lines[0], "PROCESS " + listHeader) &&
                     contains(lines[1], "  running  ") && contains(lines[1], sleeper) && end == "KILL_READY";
      check(theList, "... the list with its header comes on PROCESS_REQUEST, then KILL_READY");
      checkReply(client.cmd("KILL_APPLY", "at once"), "FAILED KILL_APPLY must be empty or 'hard'",
                 "KILL_APPLY with another word: FAILED");
      checkClosed(client, "... and the connection is closed");
    }
    RunResult killed = runBo({"remote", "kill-process", "-y", sleeperRe}, work, "");
    check(killed.exitCode == 0 && contains(killed.output, "Killed 1 process (" + stopText + ")") &&
              psShowsGone(work, pid, 20),
          withGot("'bo remote kill-process -y': the process is stopped, exit code 0", killed.output));
    RunResult again = runBo({"remote", "kill-process", "-y", sleeperRe}, work, "");
    check(again.exitCode == 1 && contains(again.output, "nothing matches '" + sleeperRe + "'"),
          withGot("a process that is gone is not a candidate any more: nothing matches, exit code 1", again.output));

    // two matches: exactly one is wanted — the list is shown, nothing is killed
    std::string one = windows ? "ping -n 61 127.0.0.1" : "sleep 61";
    std::string two = windows ? "ping -n 62 127.0.0.1" : "sleep 62";
    std::string pairRe = windows ? "^ping -n 6[12] 127" : "^sleep 6[12]$";
    long long pid1 = startedPid(runBo({"remote", "run", "-b", one}, work, ""));
    long long pid2 = startedPid(runBo({"remote", "run", "-b", two}, work, ""));
    RunResult pair = runBo({"remote", "kill-process", pairRe}, work, "y\n");
    bool precise = pair.exitCode == 1 && contains(pair.output, "  " + one + "\n") &&
                   contains(pair.output, "  " + two + "\n") &&
                   contains(pair.output, "2 processes match '" + pairRe +
                                            "': make the expression more precise, or use --all") &&
                   !contains(pair.output, "Kill 2 processes?") && psShows(work, pid1, "running") &&
                   psShows(work, pid2, "running");
    check(precise, withGot("two processes match: both are listed, the question is not asked, nothing is killed "
                           "(even with 'y' typed), exit code 1", pair.output));
    RunResult every = runBo({"remote", "kill-process", "--all", "-y", pairRe}, work, "");
    check(every.exitCode == 0 && contains(every.output, "Killed 2 processes (" + stopText + ")") &&
              psShowsGone(work, pid1, 20) && psShowsGone(work, pid2, 20),
          "'--all': every match is stopped");
    long long myself = processStartTime(currentProcessId());
    check(myself != 0 && myself == processStartTime(currentProcessId()) && processStartTime(99999999) == 0,
          "processStartTime(): the same for the same process, 0 for a number without a process");
    if (!windows) {
      std::string otherLog = pathJoin(prepareTestDir("test_bo_server/remote_kill/other"), "process.log");
      check(startDetached({"sleep", "60317"}, "", otherLog, other, error) && other > 0,
            "a process the test started itself (not by bo)");
      RunResult notBo = runBo({"remote", "kill-process", "-y", "sleep 60317"}, work, "");
      check(notBo.exitCode == 1 && contains(notBo.output, "nothing matches 'sleep 60317'") &&
                processIsRunning(other),
            "remote-kill: bo — a process bo did not start is not a candidate: nothing matches, it goes on");
      RunResult stubborn = runBo({"remote", "run", "-b", "trap '' TERM; while true; do sleep 1; done"}, work, "");
      long long stubbornPid = startedPid(stubborn);
      RunResult asked = runBo({"remote", "kill-process", "-y", "while true"}, work, "");
      check(asked.exitCode == 1 &&
                contains(asked.output, "1 goes on (SIGTERM does not end it: try -9)") &&
                processIsRunning(stubbornPid),
            "a process that ignores SIGTERM goes on: exit code 1, -9 is named");
      RunResult hard = runBo({"remote", "kill-process", "-9", "-y", "while true"}, work, "");
      check(hard.exitCode == 0 && contains(hard.output, "Killed 1 process (SIGKILL)") &&
                goneIn(stubbornPid, 20),
            "'-9': the hard stop ends it, with everything it started");
    }
    std::string output;
    for (const std::string &line : server.outputTail(400)) {
      output += line;
    }
    check(contains(output, "Stopped '") && contains(output, "on the request of") &&
              contains(output, "KILL_APPLY from"),
          "the log of the server names every stopped process and who asked for it");
  }

  // remote-kill: all — the whole system, but never the server itself
  writeFile(configPath, header + "rights:\n  default:\n    remote-kill: all\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "'rights' with remote-kill: all: the server starts")) {
      return;
    }
    if (!windows) {
      RunResult others = runBo({"remote", "kill-process", "-y", "^sleep 60317$"}, work, "");
      check(others.exitCode == 0 && contains(others.output, "Killed 1 process (SIGTERM)") && goneIn(other, 20),
            withGot("remote-kill: all — a process bo did not start is stopped too (the expression is anchored: the "
                    "client itself is a process of this machine)", others.output));
    }
    std::string ownRe = windows ? "^bo\\.exe$" : "^[^ ]*bo server$";
    RunResult itself = runBo({"remote", "kill-process", ownRe}, work, "n\n");
    check(itself.exitCode == 1 && contains(itself.output, "(the server itself is left out)"),
          withGot("the server itself is never a candidate: it is said so", itself.output));
    RawClient alive;
    alive.cmd("TARGET_DIR", "/tmp");
    checkReply(alive.cmd("KILL_PROCESS", "^nothing-such-60317$"), "ACCEPTED KILL 0",
               "... and the server goes on answering");
    checkReply(alive.cmd("PROCESS_REQUEST"), "FAILED nothing matches '^nothing-such-60317$'",
               "KILL_PROCESS with nothing matching: the count is 0, then FAILED with the reason");
  }
  if (other > 0 && processIsRunning(other)) { // what the test started is not left in the system
    stopProcess(other, true, false, error);
  }
}

// ---------------------------------------------------------------------
// 'tls-impl': the implementation of the secure connection

void testTlsImplSetting() {
  std::string dir = scenarioDir("tls_impl");
  makeDirs(dir);
  ServerInitResult init;
  std::string error;
  BoServerConfig config(dir);
  std::string settings;
  bool byDefault = config.init(init, error) && config.tlsImpl() == TlsImpl::openssl &&
                   readFile(config.configPath(), settings) && contains(settings, "# tls-impl: openssl");
  check(byDefault, "without 'tls-impl' the server uses openssl; the template of the settings names the key");
  std::string settingsText = "port: " + std::to_string(SERVER_PORT) + "\nclients:\n  - ./clients\n";
  writeFile(config.configPath(), "tls-impl: self-crypto\n" + settingsText);
  check(config.load(error) && config.tlsImpl() == TlsImpl::selfCrypto, "'tls-impl: self-crypto' is read");
  // The server of the own crypto: a client of the own crypto gets in, a client of openssl
  // does not. The fingerprint of the server is the one of its key of X25519
  TestServer own;
  if (checkStarted(own, dir, "'tls-impl: self-crypto': the server starts with the own crypto of bo")) {
    std::string publicKeyFile;
    std::string fingerprint;
    if (readFile(config.keysX25519().pubPath, publicKeyFile)) {
      std::vector<std::array<uint8_t, 32>> keys = crypto::publicKeysInText(publicKeyFile);
      if (!keys.empty()) {
        fingerprint = crypto::fingerprintOf(keys[0]);
      }
    }
    std::string log = joinedTail(own);
    bool named =
        !fingerprint.empty() && contains(log, "The own crypto of bo (Noise_XX_25519_ChaChaPoly_SHA256)") &&
        contains(log, "public key sha256 " + fingerprint);
    check(named, withGot("... the log names the own crypto and the fingerprint of the key of the server", log));
    // a machine with both keys; it is let in by the one of X25519
    std::string home = prepareTestDir("test_bo_server/tls_impl/home");
    setEnvVar("BO_HOME", home);
    std::string work = prepareTestDir("test_bo_server/tls_impl/project");
    std::string target = prepareTestDir("test_bo_server/tls_impl/target");
    writeFile(pathJoin(work, "hello.txt"), "hello\n");
    runBo({"config", "pubkey"}, work);
    std::string pem;
    std::string x25519;
    std::string machine = pathJoin(pathJoin(dir, "clients"), "the-machine.pub"); // both keys of the machine
    bool keys = readFile(pathJoin(home, "id.pub"), pem) && readFile(pathJoin(home, "id-x25519.pub"), x25519) &&
                writeFile(machine, pem + x25519);
    std::string clientHash;
    for (const std::array<uint8_t, 32> &key : crypto::publicKeysInText(x25519)) {
      clientHash = crypto::fingerprintOf(key);
    }
    writeTestConfig(work, target, home, SERVER_PORT, {{"tls_fingerprint", fingerprint}, {"tls_impl", "self-crypto"}});
    RunResult synced = runBo({"sync"}, work, "");
    bool in = keys && synced.exitCode == 0 && isFile(pathJoin(target, "hello.txt")) &&
              contains(synced.output, "TLS (self-crypto)") &&
              contains(synced.output, "the server public key sha256 " + fingerprint) &&
              contains(joinedTail(own), "TLS established with") &&
              contains(joinedTail(own), "the client public key sha256 " + clientHash);
    check(in, withGot("... a client with 'tls_impl: self-crypto' gets in and syncs: the key of X25519 of the machine "
                      "lies in clients, the fingerprints are checked on both sides",
                      synced.output));
    // the key of X25519 of the machine is taken out of clients: refused, like a PEM key that is not there
    bool refusedKeys = writeFile(machine, pem);
    RunResult stranger = runBo({"sync"}, work, "");
    check(refusedKeys && stranger.exitCode == 12 &&
                      contains(stranger.output, "The server does not accept the key of this machine") &&
                      contains(stranger.output, "BO X25519 PUBLIC KEY"),
          withGot("... without the key of X25519 in clients the machine is refused, and the client shows the key "
                  "it needs",
                  stranger.output));
    writeFile(machine, pem + x25519);
    writeTestConfig(work, target, home, SERVER_PORT, {{"tls_fingerprint", fingerprint}, {"tls_impl", "openssl"}});
    RunResult wrong = runBo({"sync"}, work, "");
    check(wrong.exitCode == 12 && contains(wrong.output, "tls_impl") &&
                      contains(joinedTail(own), "does not speak the own crypto"),
          withGot("... a client with 'tls_impl: openssl' does not get in: it is said at once what to look at",
                  wrong.output));
  }
  own.stop(); // the port is set free for the next server: the same one, over TLS
  writeFile(config.configPath(), "tls-impl: openssl\n" + settingsText);
  TestServer server;
  if (checkStarted(server, dir, "'tls-impl: openssl': the server starts as usual")) {
    std::string log;
    for (int i = 0; i < 50 && !contains(log, "TLS ("); i++) { // the lines may still be on their way from the server
      sleepSeconds(0.1);
      log = joinedTail(server);
    }
    check(contains(log, "TLS (openssl): "), withGot("... and the log names the implementation", log));
  }
}

// ---------------------------------------------------------------------
// 'bo win-service': what can be checked without the service manager

void testWinServiceLog() {
  std::string dir = scenarioDir("win_service_log");
  makeDirs(dir);
  RunResult result = runBo({"win-service", "log"}, dir);
  check(result.exitCode == 80 && contains(result.output, "--config-dir"),
        "'bo win-service log' without --config-dir: exit code 80 with the hint");
  writeFile(pathJoin(dir, "bo-server.log"), "first\nsecond\nthird\n");
  result = runBo({"win-service", "log", "-n", "2", "--config-dir", dir}, dir);
  check(result.exitCode == 0 && contains(result.output, "second\nthird\n") && !contains(result.output, "first"),
        "'bo win-service log -n 2': the last two lines of the log");
  result = runBo({"win-service", "log", "--config-dir", dir}, dir);
  check(result.exitCode == 0 && contains(result.output, "first\nsecond\nthird\n"),
        "'bo win-service log': the whole log when it is short");
  result = runBo({"win-service"}, dir);
  check(result.exitCode == 1 && contains(result.output, "Usage"), "'bo win-service' without an action: the usage");
  result = runBo({"win-service", "fly"}, dir);
  check(result.exitCode == 3, "an unknown action of 'bo win-service': exit code 3");
}

#ifndef _WIN32
void testWinServiceOnOtherSystem() {
  std::string dir = scenarioDir("win_service");
  makeDirs(dir);
  RunResult result = runBo({"win-service", "install"}, dir);
  check(result.exitCode == 80 && contains(result.output, "--config-dir"),
        "'bo win-service install' without --config-dir: exit code 80 with the hint");
  result = runBo({"win-service", "install", "--config-dir", dir}, dir);
  check(result.exitCode == 80 && contains(result.output, "--user system|<name>"),
        "'bo win-service install' without --user: exit code 80 with the hint");
  result = runBo({"win-service", "install", "--user", "system", "--config-dir", dir, "--startup", "never"}, dir);
  check(result.exitCode == 80 && contains(result.output, "--startup must be auto or manual"),
        "'bo win-service install': --startup has to be auto or manual");
  result = runBo({"win-service", "install", "--user", "system", "--config-dir", dir}, dir);
  check(result.exitCode == 80 && contains(result.output, "bo-server.yml is not found"),
        "'bo win-service install': the settings are checked before anything is registered");
  runBo({"server", "init", "--config-dir", dir}, dir);
  result = runBo({"win-service", "install", "--user", "system", "--config-dir", dir}, dir);
  check(result.exitCode == 80 && contains(result.output, "for windows only"),
        "'bo win-service install' with good settings: on another system it says that it is for windows");
  result = runBo({"win-service", "install", "--user", "DOMAIN\\alice", "--config-dir", dir}, dir);
  check(result.exitCode == 80 && contains(result.output, "for windows only"),
        "'bo win-service install --user <name>': an account is taken as it is (for windows only here)");
  result = runBo({"win-service", "status"}, dir);
  check(result.exitCode == 80 && contains(result.output, "for windows only"),
        "'bo win-service status': for windows only");
  result = runBo({"win-service", "uninstall"}, dir);
  check(result.exitCode == 80 && contains(result.output, "for windows only"),
        "'bo win-service uninstall': for windows only");
  result = runBo({"win-service", "run", "--config-dir", dir}, dir);
  check(result.exitCode == 80 && contains(result.output, "for windows only"),
        "'bo win-service run': for windows only");
}
#endif

} // namespace

} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  std::cout << "=== bo server: the settings (bo-server.yml) ===" << std::endl;
  setEnvVar("BO_HOME", pathJoin(prepareTestDir("test_bo_server"), "bo_home"));

  testWithoutConfig();
  testInit();
  testInitExisting();
  testInitOtherDir();
  testInitServerKey();
  testCacheFiles();
  testServerDatabase();
  testDefaultSettings();
  testPort();
  testConfigDir();
  testClientsDirs();
  testClientsKey();
  testInvalidSettings();
  testServerKeys();
  testAllowedDirs();
  testRights();
  testRemoteRights();
  testRemoteKill();
  testTlsImplSetting();
  testGracefulStop();
  testWinServiceLog();
#ifndef _WIN32
  testWinServiceOnOtherSystem();
#endif

  TestServer noServer; // the output of the last server is not needed for the summary
  return finish(noServer);
}
