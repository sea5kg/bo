#include "bo_test_protocol.h"

#include <cstdio>

namespace bo {
namespace test {

// ---------------------------------------------------------------------
// the cache snapshots

std::string entry(const Entry &fields) {
  std::string out;
  for (const auto &field : fields) {
    out += "  \"" + field.first + "\": " + field.second + "\n";
  }
  return out;
}

std::string deleteEntry() {
  return entry({{"required_sync", "\"DELETE\""}});
}

std::string updateEntry(const std::string &content) {
  return entry({
      {"required_sync", "\"UPDATE\""},
      {"md5", "\"" + md5_by_string(content) + "\""},
      {"size", std::to_string(content.size())},
      {"last_modify", "1.0"},
      {"last_modify_formatted", "\"x\""},
      {"version", "0"},
  });
}

namespace {

// one utf-8 sequence starting at pos; the code point, or 0xFFFD when the bytes are not utf-8
unsigned int decodeUtf8(const std::string &text, size_t &pos) {
  unsigned char first = static_cast<unsigned char>(text[pos++]);
  if (first < 0x80) {
    return first;
  }
  int extra = (first & 0xE0) == 0xC0 ? 1 : (first & 0xF0) == 0xE0 ? 2 : (first & 0xF8) == 0xF0 ? 3 : 0;
  if (extra == 0) {
    return 0xFFFD;
  }
  unsigned int code = first & (0x3F >> extra);
  for (int i = 0; i < extra && pos < text.size(); i++, pos++) {
    unsigned char next = static_cast<unsigned char>(text[pos]);
    if ((next & 0xC0) != 0x80) {
      return 0xFFFD;
    }
    code = (code << 6) | (next & 0x3F);
  }
  return code;
}

} // namespace

std::string snapshot(const std::map<std::string, std::string> &entries, bool escaped) {
  std::string out;
  for (const auto &item : entries) {
    std::string path = item.first;
    if (escaped) {
      path.clear();
      size_t pos = 0;
      char buf[16];
      while (pos < item.first.size()) {
        unsigned int code = decodeUtf8(item.first, pos);
        if (code < 0x80) {
          path += static_cast<char>(code);
        } else if (code <= 0xFFFF) {
          std::snprintf(buf, sizeof(buf), "\\u%04x", code);
          path += buf;
        } else {
          code -= 0x10000;
          std::snprintf(buf, sizeof(buf), "\\u%04x\\u%04x", 0xD800 + (code >> 10), 0xDC00 + (code & 0x3FF));
          path += buf;
        }
      }
    }
    out += "\"" + path + "\":\n" + item.second;
  }
  return out;
}

std::vector<std::string>
sendSnapshot(RawClient &client, const std::string &targetDir, const std::string &snapshotText,
             const std::string &md5) {
  std::vector<std::string> replies = {
      client.cmd("TARGET_DIR", targetDir),
      client.cmd("CACHE_MD5", md5.empty() ? md5_by_string(snapshotText) : md5),
      client.cmd("CACHE_SIZE", std::to_string(snapshotText.size())),
      client.cmd("SEND_BUFFER_SIZE", "512"),
      client.cmd("CACHE_SEND", "1"),
  };
  client.send(snapshotText);
  return replies;
}

// ---------------------------------------------------------------------
// the remote commands

std::string launchRepr(const std::vector<std::string> &commands, bool serverIsWindows) {
  std::vector<std::string> list;
  if (serverIsWindows) {
    list.push_back("cmd");
    list.push_back("/c");
    for (const std::string &command : commands) {
      list.push_back(command);
    }
  } else {
    list.push_back("sh");
    list.push_back("-c");
    list.push_back(commands[0]); // one element: the command line as is
  }
  return pythonListRepr(list);
}

// ---------------------------------------------------------------------
// files

bool fileMode(const std::string &path, unsigned int &mode) {
  return bo::fileMode(path, mode);
}

void checkOutput(const std::string &reply, const std::string &expected, const std::string &message) {
  std::string normalized;
  for (size_t i = 0; i < reply.size(); i++) {
    if (reply[i] == '\r' && i + 1 < reply.size() && reply[i + 1] == '\n') {
      continue; // the line ends of a windows server
    }
    normalized += reply[i];
  }
  check(normalized == expected, withGot(message, reply));
}

} // namespace test
} // namespace bo
