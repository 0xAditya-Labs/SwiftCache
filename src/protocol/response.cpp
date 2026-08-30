#include "response.h"

namespace Response {
    std::string ok() {
        return "+OK\r\n";
    }

    std::string value(const std::string& v) {
        return "$" + v + "\r\n";
    }

    std::string nil() {
        return "(nil)\r\n";
    }

    std::string error(const std::string& message) {
        return "-ERR " + message + "\r\n";
    }
}
