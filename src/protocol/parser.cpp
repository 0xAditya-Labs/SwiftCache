#include "parser.h"
#include <sstream>
#include <vector>

void CommandParser::feed(const std::string& bytes) {
    buffer_ += bytes;
}

std::optional<Command> CommandParser::try_extract_command() {
    size_t pos = buffer_.find("\r\n");
    if (pos == std::string::npos) return std::nullopt;

    std::string line = buffer_.substr(0, pos);
    buffer_.erase(0, pos + 2); // consume up to and including \r\n

    Command cmd;
    std::istringstream iss(line);
    std::string token;
    std::vector<std::string> tokens;
    while (iss >> token) tokens.push_back(token);

    if (tokens.empty()) {
        cmd.type = CommandType::UNKNOWN;
        return cmd;
    }

    if (tokens[0] == "GET" && tokens.size() == 2) {
        cmd.type = CommandType::GET;
        cmd.key = tokens[1];
    } else if (tokens[0] == "DEL" && tokens.size() == 2) {
        cmd.type = CommandType::DEL;
        cmd.key = tokens[1];
    } else if (tokens[0] == "SET" && (tokens.size() == 3 || tokens.size() == 4)) {
        cmd.type = CommandType::SET;
        cmd.key = tokens[1];
        cmd.value = tokens[2];
        if (tokens.size() == 4) {
            try {
                cmd.ttl_seconds = std::stoi(tokens[3]);
            } catch (...) {
                cmd.type = CommandType::UNKNOWN;
            }
        }
    } else {
        cmd.type = CommandType::UNKNOWN;
    }

    return cmd;
}
