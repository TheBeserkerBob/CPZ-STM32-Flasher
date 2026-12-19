#include "mini_term.h"

#include <algorithm>
#include <cstdlib>

namespace platform {
namespace {
constexpr size_t kMaxLines = 400;

std::string trim_right(const std::string& text) {
    size_t end = text.size();
    while (end > 0 && text[end - 1] == ' ') {
        --end;
    }
    return text.substr(0, end);
}
} // namespace

MiniTerm::MiniTerm(int cols, int rows) : cols_(std::max(cols, 8)), rows_(std::max(rows, 1)) {
    lines_.emplace_back();
}

void MiniTerm::clear() {
    lines_.clear();
    lines_.emplace_back();
    row_ = 0;
    col_ = 0;
    mode_ = Mode::Normal;
    csi_buffer_.clear();
    utf8_skip_ = 0;
    dirty_ = true;
}

void MiniTerm::ensure_row(size_t row) {
    while (lines_.size() <= row) {
        lines_.emplace_back();
    }
}

void MiniTerm::line_feed() {
    ++row_;
    col_ = 0;
    ensure_row(row_);
    if (lines_.size() > kMaxLines) {
        const size_t drop = lines_.size() - kMaxLines;
        lines_.erase(lines_.begin(), lines_.begin() + static_cast<std::ptrdiff_t>(drop));
        row_ = row_ >= drop ? row_ - drop : 0;
    }
}

void MiniTerm::put_char(char c) {
    if (col_ >= cols_) {
        line_feed();
    }
    ensure_row(row_);
    std::string& line = lines_[row_];
    if (line.size() < static_cast<size_t>(col_)) {
        line.resize(static_cast<size_t>(col_), ' ');
    }
    if (line.size() == static_cast<size_t>(col_)) {
        line.push_back(c);
    } else {
        line[static_cast<size_t>(col_)] = c;
    }
    ++col_;
    dirty_ = true;
}

int MiniTerm::param(size_t index, int fallback) const {
    size_t start = 0;
    size_t current = 0;
    const std::string params = csi_buffer_;
    while (true) {
        const size_t end = params.find(';', start);
        const std::string piece = params.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (current == index) {
            if (piece.empty() || piece[0] < '0' || piece[0] > '9') {
                return fallback;
            }
            return std::atoi(piece.c_str());
        }
        if (end == std::string::npos) {
            return fallback;
        }
        start = end + 1;
        ++current;
    }
}

void MiniTerm::handle_csi(char final_byte) {
    const int n = param(0, 1);
    switch (final_byte) {
        case 'A':
            row_ = row_ >= static_cast<size_t>(n) ? row_ - static_cast<size_t>(n) : 0;
            break;
        case 'B':
            row_ += static_cast<size_t>(n);
            ensure_row(row_);
            break;
        case 'C':
            col_ = std::min(col_ + n, cols_ - 1);
            break;
        case 'D':
            col_ = std::max(col_ - n, 0);
            break;
        case 'G':
            col_ = std::min(std::max(n - 1, 0), cols_ - 1);
            break;
        case 'H':
        case 'f': {
            const int r = param(0, 1);
            const int c = param(1, 1);
            const size_t top = lines_.size() > static_cast<size_t>(rows_) ? lines_.size() - static_cast<size_t>(rows_) : 0;
            row_ = top + static_cast<size_t>(std::max(r - 1, 0));
            ensure_row(row_);
            col_ = std::min(std::max(c - 1, 0), cols_ - 1);
            break;
        }
        case 'K': {
            ensure_row(row_);
            std::string& line = lines_[row_];
            const int mode = param(0, 0);
            if (mode == 0) {
                if (line.size() > static_cast<size_t>(col_)) {
                    line.resize(static_cast<size_t>(col_));
                }
            } else if (mode == 1) {
                const size_t upto = std::min(line.size(), static_cast<size_t>(col_) + 1);
                for (size_t i = 0; i < upto; ++i) {
                    line[i] = ' ';
                }
            } else {
                line.clear();
            }
            break;
        }
        case 'J': {
            const int mode = param(0, 0);
            ensure_row(row_);
            if (mode == 0) {
                std::string& line = lines_[row_];
                if (line.size() > static_cast<size_t>(col_)) {
                    line.resize(static_cast<size_t>(col_));
                }
                lines_.resize(row_ + 1);
            } else if (mode == 2 || mode == 3) {
                for (auto& line : lines_) {
                    line.clear();
                }
            }
            break;
        }
        default:
            break; // colors (m), modes (h/l) and the rest are ignored
    }
    dirty_ = true;
}

void MiniTerm::feed(const char* data, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = static_cast<unsigned char>(data[i]);

        switch (mode_) {
            case Mode::Escape:
                if (c == '[') {
                    mode_ = Mode::Csi;
                    csi_buffer_.clear();
                } else if (c == ']') {
                    mode_ = Mode::Osc;
                } else if (c == '(' || c == ')') {
                    mode_ = Mode::Charset;
                } else {
                    mode_ = Mode::Normal;
                }
                continue;
            case Mode::Charset:
                mode_ = Mode::Normal;
                continue;
            case Mode::Csi:
                if ((c >= '0' && c <= '9') || c == ';' || c == '?' || c == '>' || c == '=' || c == ' ') {
                    csi_buffer_.push_back(static_cast<char>(c));
                } else {
                    if (!csi_buffer_.empty() && (csi_buffer_[0] == '?' || csi_buffer_[0] == '>' || csi_buffer_[0] == '=')) {
                        csi_buffer_.clear(); // private mode sequences carry no text effect
                        if (c == 'h' || c == 'l') {
                            mode_ = Mode::Normal;
                            continue;
                        }
                    }
                    handle_csi(static_cast<char>(c));
                    mode_ = Mode::Normal;
                }
                continue;
            case Mode::Osc:
                if (c == 0x07) {
                    mode_ = Mode::Normal;
                } else if (c == 0x1b) {
                    mode_ = Mode::OscEscape;
                }
                continue;
            case Mode::OscEscape:
                mode_ = Mode::Normal;
                continue;
            case Mode::Normal:
                break;
        }

        if (utf8_skip_ > 0 && c >= 0x80 && c < 0xC0) {
            --utf8_skip_;
            continue;
        }
        utf8_skip_ = 0;

        switch (c) {
            case 0x1b:
                mode_ = Mode::Escape;
                break;
            case '\r':
                col_ = 0;
                break;
            case '\n':
                line_feed();
                dirty_ = true;
                break;
            case '\b':
                if (col_ > 0) {
                    --col_;
                }
                break;
            case '\t':
                col_ = std::min(((col_ / 8) + 1) * 8, cols_ - 1);
                break;
            default:
                if (c >= 0x20 && c < 0x7f) {
                    put_char(static_cast<char>(c));
                } else if (c >= 0xC0) {
                    // Non-ASCII glyphs are not in the font: show one '*' per character.
                    utf8_skip_ = c >= 0xF0 ? 3 : (c >= 0xE0 ? 2 : 1);
                    put_char('*');
                }
                break;
        }
    }
}

std::string MiniTerm::render() const {
    const size_t total = lines_.size();
    const size_t first = total > static_cast<size_t>(rows_) ? total - static_cast<size_t>(rows_) : 0;
    std::string out;
    for (size_t i = first; i < total; ++i) {
        if (i != first) {
            out.push_back('\n');
        }
        out += trim_right(lines_[i]);
    }
    return out;
}

std::vector<std::string> MiniTerm::tail(size_t count) const {
    std::vector<std::string> result;
    for (size_t i = lines_.size(); i > 0 && result.size() < count; --i) {
        const std::string line = trim_right(lines_[i - 1]);
        if (!line.empty()) {
            result.push_back(line);
        }
    }
    std::reverse(result.begin(), result.end());
    return result;
}

bool MiniTerm::consume_dirty() {
    const bool was_dirty = dirty_;
    dirty_ = false;
    return was_dirty;
}

} // namespace platform
