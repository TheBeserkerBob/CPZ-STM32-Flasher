/*
 * Tiny terminal emulator: just enough to show the text output of a command
 * line tool (carriage returns, line erase, cursor up/down, auto-wrap).
 * Pure C++, no LVGL dependency.
 */

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace platform {

class MiniTerm {
public:
    MiniTerm(int cols, int rows);

    void feed(const char* data, size_t length);
    void clear();

    // The last `rows` lines, joined with '\n', trailing spaces trimmed.
    std::string render() const;
    // The last `count` non-empty lines (for error summaries).
    std::vector<std::string> tail(size_t count) const;
    // True if the visible text changed since the previous call.
    bool consume_dirty();

private:
    enum class Mode { Normal, Escape, Csi, Osc, OscEscape, Charset };

    void put_char(char c);
    void line_feed();
    void ensure_row(size_t row);
    void handle_csi(char final_byte);
    int param(size_t index, int fallback) const;

    int cols_;
    int rows_;
    std::vector<std::string> lines_;
    size_t row_ = 0;
    int col_ = 0;
    Mode mode_ = Mode::Normal;
    std::string csi_buffer_;
    int utf8_skip_ = 0;
    bool dirty_ = true;
};

} // namespace platform
