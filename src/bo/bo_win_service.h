/**********************************************************************************
 *
 * bo v0.2.0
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

namespace bo {

// The server as a windows service: 'bo win-service ...' (see main.cpp). On other systems
// winServiceSupported() is false and the rest answers that it is for windows only.
//
// The service manager starts the server as
//     "<bo.exe>" win-service run --name <name> --config-dir <dir>
// where --config-dir is the directory with bo-server.yml (and the identity of the server).
// Everything the server prints goes to bo-server.log in the config directory (with the
// time of every line).

struct WinServiceOptions {
  std::string name = "bo-server"; // --name: the name of the service
  std::string configDir;          // --config-dir: the directory with bo-server.yml and the identity
  std::string startup = "auto";   // --startup: auto | manual
  // --user: the account the service runs under. "system": LocalSystem. Or an account
  // (".\\name", "DOMAIN\\name", "name@domain" — also with '/' and without the domain: an
  // account of this computer): then the service gets the environment of that user. An
  // account needs its password to be registered as a service: it is asked for in the
  // console when the service is installed (shown as '*'); the service manager keeps it,
  // bo does not. The account and the password are checked before the service is made:
  // a Microsoft account can not run a service, Windows needs a local or a domain one
  std::string user;
};

bool winServiceSupported();

// Registers the service (it is not started). It is started again by the service manager
// when it crashes. error says when the console has to be started as administrator
bool winServiceInstall(const WinServiceOptions &options, std::string &error);

// Stops the service (when it runs) and deletes it
bool winServiceUninstall(const std::string &name, std::string &error);

bool winServiceStart(const std::string &name, std::string &error);
bool winServiceStop(const std::string &name, std::string &error);

struct WinServiceStatus {
  std::string state;       // stopped, starting, running, stopping, ...
  unsigned long pid = 0;   // the process of the service (when it runs)
  std::string startup;     // auto, manual
  std::string account;     // the account the service runs under (LocalSystem, DOMAIN\user, ...)
  std::string commandLine; // how the service manager starts it
};

bool winServiceQuery(const std::string &name, WinServiceStatus &status, std::string &error);

// the value of --config-dir in the command line of the service ("" when there is none)
std::string configDirOfCommandLine(const std::string &commandLine);

// The entry point of the service ('bo win-service run'): started by the service manager,
// it reports to it and runs the server until the service is stopped. Returns the exit
// code of the process
int winServiceRun(const WinServiceOptions &options);

} // namespace bo
