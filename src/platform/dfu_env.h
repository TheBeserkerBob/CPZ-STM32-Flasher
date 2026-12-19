/*
 * Helpers for the STM32 flasher: finding dfu-util, spotting a USB DFU device,
 * browsing firmware files and converting Intel HEX to a raw binary.
 * Pure C++/POSIX, no LVGL dependency.
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform {

// Full path of dfu-util, or "" if it cannot be found.
// Looks in: the copy bundled with this app, /usr/local/bin, /usr/bin, ~/.local/bin, $PATH.
std::string find_dfu_util();

struct DfuDevice {
    std::string vid;  // 4 hex digits, lower case, e.g. "0483"
    std::string pid;  // e.g. "df11"
    std::string id() const { return vid + ":" + pid; }
};

// True if a USB device with a known DFU bootloader ID (ST 0483:df11 and compatible
// clones) is plugged in right now.
bool find_dfu_device(DfuDevice& device);

enum class FirmwareKind { Bin, Hex, Dfu };

struct FileEntry {
    std::string name;
    bool is_dir = false;
    uint64_t size = 0;
};

// Folders where firmware files are likely to be (SD card mounts, home folders), existing ones only.
std::vector<std::string> firmware_roots();

// Sub-folders and *.bin / *.hex / *.dfu files of `directory`, folders first, each group sorted.
std::vector<FileEntry> list_firmware_dir(const std::string& directory);

bool firmware_kind(const std::string& name, FirmwareKind& kind);
std::string parent_dir(const std::string& path);
std::string join_path(const std::string& directory, const std::string& name);
std::string human_size(uint64_t bytes);

// Parses a hex string such as "08000000" or "0x8000000". False if invalid or above 32 bit.
bool parse_hex_address(const std::string& text, uint32_t& value);

// Converts an Intel HEX file to a raw binary that starts at the lowest address in the file
// (gaps are filled with 0xFF). On success base_address and size are set. On failure error says why.
bool hex_to_bin(const std::string& hex_path,
                const std::string& bin_path,
                uint32_t& base_address,
                uint64_t& size,
                std::string& error);

} // namespace platform
