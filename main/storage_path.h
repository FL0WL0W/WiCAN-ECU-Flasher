#pragma once
#include <string>
#include <stdexcept>
inline std::string storage_path(const std::string &uri, const std::string &folder = "") {
    // Decode once and reject traversal/separators concealed in percent escapes.
    std::string decoded;
    for (size_t i = 0; i < uri.size(); ++i) {
        unsigned char c = uri[i];
        if (c == '%') {
            if (i + 2 >= uri.size()) throw std::invalid_argument("invalid URL encoding");
            auto digit = [](char d) -> int {
                if (d >= '0' && d <= '9') return d - '0';
                if (d >= 'a' && d <= 'f') return d - 'a' + 10;
                if (d >= 'A' && d <= 'F') return d - 'A' + 10;
                throw std::invalid_argument("invalid URL encoding");
            };
            c = (digit(uri[i+1]) << 4) | digit(uri[i+2]); i += 2;
            if (c == '/' || c == '\\') throw std::invalid_argument("encoded separator");
        }
        if (c < 32 || c == 127 || c == '\\' || c == '%') throw std::invalid_argument("invalid file path");
        decoded += char(c);
    }
    if (decoded.empty() || decoded[0] != '/' || decoded.size() > 240) throw std::invalid_argument("invalid file path");
    size_t start = 1;
    while (start <= decoded.size()) {
        auto end = decoded.find('/', start);
        auto part = decoded.substr(start, end == std::string::npos ? end : end - start);
        if (part == "." || part == "..") throw std::invalid_argument("path traversal");
        if (end == std::string::npos) break;
        start = end + 1;
    }
    if (decoded == "/") decoded = "/index.html";
    if (!folder.empty() && folder != "Flasher" && folder != "EFIGenie") throw std::invalid_argument("invalid site folder");
    auto relative = (folder.empty() ? "" : "/" + folder) + decoded;
    if (relative.size() - 1 > 255) throw std::invalid_argument("file path too long");
    return "/mm" + relative;
}
