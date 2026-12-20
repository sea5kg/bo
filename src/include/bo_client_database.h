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

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bo {

// What the next synchronization has to do with the file ('required_sync' of the snapshot
// of the protocol). In the base it is a number
enum class required_sync_state {
    none = 0,   // nothing: the file is in step with the server
    update = 1, // send it
    remove = 2  // delete it on the server
};

// What the cache of the client knows about one file of the project
struct file_info {
    std::string path; // relative to the root of the project, '/' as the separator
    required_sync_state required_sync = required_sync_state::none;
    std::string md5; // of the content
    uint64_t size = 0; // in bytes
    uint64_t last_modify_sec = 0; // the time of the last modification on the disk
    uint64_t last_modify_ns = 0;
    int version = 0; // how many times the entry changed (a new file, a change, sent, taken):
                     // goes into the snapshot of the protocol, the server does not use it
    int mode = -1;   // the rights of the file (the permission bits, 0..0777); -1 — not known
};

bool operator==(const file_info &a, const file_info &b);
bool operator!=(const file_info &a, const file_info &b);

// The base of the client: the cache of its files, one table 'files'.
// The base is made and brought up to date by the updates of sea5kg-sqlite3-wrapper
// (bo_client_database.cpp): a change of the tables is a new update, an update that is
// committed already is not changed
class client_database {
public:
    // Opens the base db_dir/filename (it is made when there is none) and installs the
    // updates it lacks. Returns nullptr with the reason when it can not be done: the file
    // is not a base, or is a base of another format
    static std::shared_ptr<client_database> create(
        const std::string &db_dir, const std::string &filename, std::string &error
    );

    // The same by the full path of the base: the directory and the file name are taken from it
    static std::shared_ptr<client_database> create_by_path(const std::string &filepath, std::string &error);

    // Every commit of a base makes the disk flush what was written (the default): the base
    // survives a crash of the machine. The tests switch it off for the bases they open — they
    // try what the base keeps, not whether it survives a power loss, and thousands of small
    // commits, a fsync each, take half a minute on a slow disk
    static void setFsyncOfCommits(bool enabled);

    virtual ~client_database() = default;

    // All the files of the base, sorted by the path
    virtual bool get_file_infos(std::vector<file_info> &files, std::string &error) = 0;
    // Writes the file: a new row, or in place of the one that is there already
    virtual bool add_file_info(const file_info &fi, std::string &error) = 0;
    // Forgets the file (it is not an error when there is no such one)
    virtual bool remove_file_info(const std::string &path, std::string &error) = 0;
    // Replaces everything with these files — in one transaction: either all of them are
    // written, or the base stays as it was
    virtual bool set_file_infos(const std::vector<file_info> &files, std::string &error) = 0;
};

} // namespace bo
