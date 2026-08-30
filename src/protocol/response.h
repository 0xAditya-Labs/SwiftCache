#pragma once
#include <string>

// Formats responses for the wire. Kept separate from parsing so protocol
// framing changes later (e.g. moving to a binary format) touch one file.
namespace Response {
    std::string ok();
    std::string value(const std::string& v);
    std::string nil();
    std::string error(const std::string& message);
}

// TODO (Antigravity, Phase 2): implement per the exact format in
// README.md > Input & Output.
