#include "dfu_env.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <map>
#include <sys/stat.h>
#include <unistd.h>

namespace platform {
namespace {

// USB IDs of ROM DFU bootloaders that dfu-util can talk to.
struct KnownId {
    const char* vid;
    const char* pid;
};
constexpr KnownId kKnownIds[] = {
    {"0483", "df11"},  // STMicroelectronics STM32 BOOTROM
    {"2e3c", "df11"},  // Artery AT32
    {"28e9", "0189"},  // GigaDevice GD32
    {"314b", "0106"},  // Geehy APM32
};

bool is_executable_file(const std::string& path) {
    return !path.empty() && access(path.c_str(), X_OK) == 0;
}

bool is_directory(const std::string& path) {
    struct stat info {};
    return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

bool is_mount_point(const std::string& path) {
    struct stat here {};
    struct stat above {};
    if (stat(path.c_str(), &here) != 0 || stat((path + "/..").c_str(), &above) != 0) {
        return false;
    }
    return here.st_dev != above.st_dev;
}

std::vector<std::string> list_dir(const std::string& directory) {
    std::vector<std::string> names;
    DIR* dir = opendir(directory.c_str());
    if (!dir) {
        return names;
    }
    while (const dirent* entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name != "." && name != "..") {
            names.push_back(name);
        }
    }
    closedir(dir);
    std::sort(names.begin(), names.end());
    return names;
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string read_first_line(const std::string& path) {
    std::ifstream file(path);
    std::string line;
    if (file) {
        std::getline(file, line);
    }
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) {
        line.pop_back();
    }
    return line;
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parse_hex_bytes(const std::string& text, size_t pos, size_t count, std::vector<uint8_t>& out) {
    out.clear();
    if (pos + count * 2 > text.size()) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        const int hi = hex_value(text[pos + i * 2]);
        const int lo = hex_value(text[pos + i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out.push_back(static_cast<uint8_t>(hi * 16 + lo));
    }
    return true;
}

} // namespace

std::string find_dfu_util() {
    std::vector<std::string> candidates;
    candidates.emplace_back("/usr/share/stm32-flasher/bin/dfu-util"); // bundled with this app
    candidates.emplace_back("/usr/local/bin/dfu-util");
    candidates.emplace_back("/usr/bin/dfu-util");
    if (const char* home = std::getenv("HOME")) {
        if (home[0] == '/') {
            candidates.emplace_back(std::string(home) + "/.local/bin/dfu-util");
        }
    }
    if (const char* path_env = std::getenv("PATH")) {
        const std::string path_list = path_env;
        size_t start = 0;
        while (start <= path_list.size()) {
            const size_t end = path_list.find(':', start);
            const std::string dir = path_list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!dir.empty()) {
                candidates.push_back(dir + "/dfu-util");
            }
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
        }
    }
    for (const auto& candidate : candidates) {
        if (is_executable_file(candidate)) {
            return candidate;
        }
    }
    return "";
}

bool find_dfu_device(DfuDevice& device) {
    const std::string base = "/sys/bus/usb/devices";
    for (const auto& name : list_dir(base)) {
        const std::string vid = lower(read_first_line(base + "/" + name + "/idVendor"));
        if (vid.empty()) {
            continue;
        }
        const std::string pid = lower(read_first_line(base + "/" + name + "/idProduct"));
        for (const auto& known : kKnownIds) {
            if (vid == known.vid && pid == known.pid) {
                device.vid = vid;
                device.pid = pid;
                return true;
            }
        }
    }
    return false;
}

std::vector<std::string> firmware_roots() {
    std::vector<std::string> candidates;
    // Removable media first: that is where an SD card shows up.
    for (const char* parent : {"/media", "/run/media", "/mnt"}) {
        for (const auto& name : list_dir(parent)) {
            const std::string path = std::string(parent) + "/" + name;
            if (!is_directory(path)) {
                continue;
            }
            candidates.push_back(path);
            // /media/<user>/<label> and /run/media/<user>/<label>: look one level deeper, but
            // not when this folder is itself the mounted card (it is on a different device).
            if (std::string(parent) != "/mnt" && !is_mount_point(path)) {
                for (const auto& inner : list_dir(path)) {
                    if (is_directory(path + "/" + inner)) {
                        candidates.push_back(path + "/" + inner);
                    }
                }
            }
        }
    }
    candidates.emplace_back("/sdcard");
    for (const auto& user : list_dir("/home")) {
        candidates.push_back("/home/" + user + "/CardputerFiles");
        candidates.push_back("/home/" + user);
    }
    candidates.emplace_back("/root");

    std::vector<std::string> roots;
    for (const auto& path : candidates) {
        if (is_directory(path) && std::find(roots.begin(), roots.end(), path) == roots.end()) {
            roots.push_back(path);
        }
    }
    return roots;
}

bool firmware_kind(const std::string& name, FirmwareKind& kind) {
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos) {
        return false;
    }
    const std::string ext = lower(name.substr(dot + 1));
    if (ext == "bin") {
        kind = FirmwareKind::Bin;
    } else if (ext == "hex") {
        kind = FirmwareKind::Hex;
    } else if (ext == "dfu") {
        kind = FirmwareKind::Dfu;
    } else {
        return false;
    }
    return true;
}

std::vector<FileEntry> list_firmware_dir(const std::string& directory) {
    std::vector<FileEntry> dirs;
    std::vector<FileEntry> files;
    for (const auto& name : list_dir(directory)) {
        if (name[0] == '.') {
            continue;
        }
        const std::string path = join_path(directory, name);
        struct stat info {};
        if (stat(path.c_str(), &info) != 0) {
            continue;
        }
        FileEntry entry;
        entry.name = name;
        if (S_ISDIR(info.st_mode)) {
            entry.is_dir = true;
            dirs.push_back(entry);
        } else if (S_ISREG(info.st_mode)) {
            FirmwareKind kind;
            if (firmware_kind(name, kind)) {
                entry.size = static_cast<uint64_t>(info.st_size);
                files.push_back(entry);
            }
        }
    }
    dirs.insert(dirs.end(), files.begin(), files.end());
    return dirs;
}

std::string parent_dir(const std::string& path) {
    if (path.size() <= 1) {
        return "/";
    }
    std::string trimmed = path;
    while (trimmed.size() > 1 && trimmed.back() == '/') {
        trimmed.pop_back();
    }
    const size_t slash = trimmed.rfind('/');
    if (slash == std::string::npos || slash == 0) {
        return "/";
    }
    return trimmed.substr(0, slash);
}

std::string join_path(const std::string& directory, const std::string& name) {
    if (directory.empty() || directory.back() == '/') {
        return directory + name;
    }
    return directory + "/" + name;
}

std::string human_size(uint64_t bytes) {
    char buffer[32];
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buffer, sizeof(buffer), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buffer, sizeof(buffer), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buffer;
}

bool parse_hex_address(const std::string& text, uint32_t& value) {
    size_t pos = 0;
    if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        pos = 2;
    }
    if (pos >= text.size() || text.size() - pos > 8) {
        return false;
    }
    uint32_t result = 0;
    for (; pos < text.size(); ++pos) {
        const int digit = hex_value(text[pos]);
        if (digit < 0) {
            return false;
        }
        result = (result << 4) | static_cast<uint32_t>(digit);
    }
    value = result;
    return true;
}

bool hex_to_bin(const std::string& hex_path,
                const std::string& bin_path,
                uint32_t& base_address,
                uint64_t& size,
                std::string& error) {
    std::ifstream in(hex_path);
    if (!in) {
        error = "Cannot open the HEX file";
        return false;
    }

    // Collect data bytes by absolute address, then lay them out.
    std::map<uint32_t, uint8_t> memory;
    uint32_t upper = 0;  // extended linear/segment address, already shifted
    bool saw_eof = false;
    int line_number = 0;
    std::string line;
    while (std::getline(in, line)) {
        ++line_number;
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        if (line[0] != ':') {
            error = "Not an Intel HEX file (line " + std::to_string(line_number) + ")";
            return false;
        }
        std::vector<uint8_t> header;
        if (!parse_hex_bytes(line, 1, 4, header)) {
            error = "Bad record on line " + std::to_string(line_number);
            return false;
        }
        const size_t count = header[0];
        std::vector<uint8_t> record;
        if (!parse_hex_bytes(line, 1, count + 5, record) || line.size() != 1 + (count + 5) * 2) {
            error = "Bad record on line " + std::to_string(line_number);
            return false;
        }
        uint8_t sum = 0;
        for (uint8_t byte : record) {
            sum = static_cast<uint8_t>(sum + byte);
        }
        if (sum != 0) {
            error = "Checksum error on line " + std::to_string(line_number);
            return false;
        }
        const uint32_t offset = (static_cast<uint32_t>(record[1]) << 8) | record[2];
        const uint8_t type = record[3];
        switch (type) {
            case 0x00:
                for (size_t i = 0; i < count; ++i) {
                    memory[upper + ((offset + static_cast<uint32_t>(i)) & 0xFFFFU)] = record[4 + i];
                }
                break;
            case 0x01:
                saw_eof = true;
                break;
            case 0x02:
                if (count != 2) {
                    error = "Bad record on line " + std::to_string(line_number);
                    return false;
                }
                upper = ((static_cast<uint32_t>(record[4]) << 8) | record[5]) << 4;
                break;
            case 0x04:
                if (count != 2) {
                    error = "Bad record on line " + std::to_string(line_number);
                    return false;
                }
                upper = ((static_cast<uint32_t>(record[4]) << 8) | record[5]) << 16;
                break;
            default:
                break;  // start-address records (03/05) are not needed
        }
        if (saw_eof) {
            break;
        }
    }

    if (memory.empty()) {
        error = "The HEX file has no data";
        return false;
    }
    const uint32_t first = memory.begin()->first;
    const uint32_t last = memory.rbegin()->first;
    const uint64_t length = static_cast<uint64_t>(last) - first + 1;
    if (length > 64ULL * 1024ULL * 1024ULL) {
        error = "HEX spans too much memory (" + human_size(length) + ")";
        return false;
    }

    std::vector<uint8_t> image(static_cast<size_t>(length), 0xFF);
    for (const auto& item : memory) {
        image[item.first - first] = item.second;
    }
    std::ofstream out(bin_path, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "Cannot write " + bin_path;
        return false;
    }
    out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    out.close();
    if (!out) {
        error = "Cannot write " + bin_path;
        return false;
    }
    base_address = first;
    size = length;
    return true;
}

} // namespace platform
