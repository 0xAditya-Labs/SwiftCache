#pragma once
#include <string>
#include <optional>

enum class CommandType { GET, SET, DEL, UNKNOWN };

struct Command {
    CommandType type = CommandType::UNKNOWN;
    std::string key;
    std::string value;   // only used for SET
    int ttl_seconds = 0; // only used for SET; 0 = no expiry
};

// Stateful, PER-CONNECTION parser: feed it bytes as they arrive, it holds
// an internal buffer and yields complete commands when found. This is
// what makes the protocol layer correct even when a command arrives split
// across multiple TCP reads — see README > Architecture Decisions >
// Protocol, and the epoll/thread-pool discussion in docs/.
class CommandParser {
public:
    void feed(const std::string& bytes);            // append newly-read bytes to the buffer
    std::optional<Command> try_extract_command();     // pulls ONE complete command if present

private:
    std::string buffer_;
};

// TODO (Antigravity, Phase 2):
// - try_extract_command(): scan buffer_ for "\r\n". If found, parse the
//   line into a Command, erase the consumed portion (INCLUDING the
//   delimiter) from buffer_, and return it — there may already be a
//   second complete command sitting in the remainder, so the caller
//   should call this in a loop until it returns nullopt.
// - If no delimiter is found yet, return nullopt and wait for more feed().
// - Malformed lines should still be consumed up to the delimiter and
//   return a Command{type=UNKNOWN}, so the caller can respond -ERR
//   without the parser getting permanently stuck on bad input.
