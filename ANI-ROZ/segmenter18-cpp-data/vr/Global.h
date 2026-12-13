/* Small set of VR/Pres constants used by the portable segmenter.
 * Requires C++20 or newer (std::u8string). */

#ifndef SEGMENTER_PORT_GLOBAL_H
#define SEGMENTER_PORT_GLOBAL_H

#include <filesystem>
#include <string>

#define IMGIO_OK 0
#define IMGIO_FILE_NOT_OPENED -1
#define IMGIO_FILE_READ_PROBLEM -4
#define IMGIO_FILE_WRITE_PROBLEM -5
#define IMGIO_FILE_CONTENTS_PROBLEM -6
#define IMGIO_WRONG_PARAMETER -7

#define IOPOK 255

namespace segmenter_port {

// Path -> UTF-8 std::string (u8string() returns std::u8string since C++20,
// which must not be passed to printf-style "%s").
inline std::string to_utf8(const std::filesystem::path &path) {
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char *>(text.data()),
                       text.size());
}

// UTF-8 std::string -> path (replacement for deprecated
// std::filesystem::u8path).
inline std::filesystem::path from_utf8(const std::string &text) {
    return std::filesystem::path(std::u8string(
        reinterpret_cast<const char8_t *>(text.data()), text.size()));
}

} // namespace segmenter_port

#endif // SEGMENTER_PORT_GLOBAL_H