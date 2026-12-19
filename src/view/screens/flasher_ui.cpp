/*
 * STM32 Flasher: pick a firmware file from the SD card and flash it to an STM32
 * in USB DFU mode with dfu-util.
 */

#include "flasher_ui.h"

#include "linux_input.h"
#include "logo_image.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <unistd.h>

namespace view {
namespace {

constexpr int kScreenW = 320;
constexpr int kScreenH = 170;
constexpr int kTermCols = 42;
constexpr int kTermRows = 8;
constexpr int kRowH = 16;
constexpr uint32_t kSplashMs = 1500;  // how long the logo screen stays up
constexpr int kFoundStableMs = 600;  // let the DFU device finish enumerating before flashing

constexpr uint32_t kBlack = 0x000000;
constexpr uint32_t kWhite = 0xFFFFFF;
constexpr uint32_t kGrey  = 0xB4B4B4;  // hints at the bottom of each screen
constexpr uint32_t kLine  = 0x555555;  // thin divider lines
constexpr uint32_t kGreen = 0x39FF14;  // selection / success

constexpr const char* kLogPath = "/tmp/stm32-flasher.log";
constexpr const char* kConvertedBin = "/tmp/stm32-flasher-converted.bin";

// Common start addresses, cycled with UP / DOWN on the address screen.
constexpr const char* kPresets[] = {
    "08000000",  // start of flash on virtually every STM32
    "08004000",  // after a 16 KB bootloader
    "08008000",  // after a 32 KB bootloader
    "0800C000",
    "08010000",  // after a 64 KB bootloader
    "08020000",
    "08040000",
};
constexpr int kPresetCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));

FlasherUi* g_instance = nullptr;

void tick_cb(lv_timer_t*) {
    if (g_instance) {
        g_instance->tick();
    }
}

bool key_cb(uint32_t key, const char*, bool long_pressed, void* user_data) {
    auto* ui = static_cast<FlasherUi*>(user_data);
    return ui && ui->on_key(key, long_pressed);
}

const lv_font_t* ui_font(app::AssetManager& assets, int size) {
    const lv_font_t* font = assets.load_standard_font(static_cast<uint32_t>(size), app::StandardFontWeight::Regular);
    if (font) {
        return font;
    }
    if (size <= 10) {
        return &lv_font_montserrat_10;
    }
    if (size <= 12) {
        return &lv_font_montserrat_12;
    }
    if (size <= 14) {
        return &lv_font_montserrat_14;
    }
    if (size <= 16) {
        return &lv_font_montserrat_16;
    }
    return &lv_font_montserrat_20;
}

lv_obj_t* make_page(lv_obj_t* parent) {
    lv_obj_t* page = lv_obj_create(parent);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, kScreenW, kScreenH);
    lv_obj_set_pos(page, 0, 0);
    lv_obj_remove_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    return page;
}

lv_obj_t* make_label(lv_obj_t* parent, const lv_font_t* font, uint32_t color, int x, int y, int width) {
    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, "");
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, width);
    return label;
}

void set_label_color(lv_obj_t* label, uint32_t color) {
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
}

void set_hidden(lv_obj_t* obj, bool hidden) {
    if (hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

lv_obj_t* make_line(lv_obj_t* parent, int x, int y, int width) {
    lv_obj_t* line = lv_obj_create(parent);
    lv_obj_remove_style_all(line);
    lv_obj_set_size(line, width, 1);
    lv_obj_set_pos(line, x, y);
    lv_obj_set_style_bg_color(line, lv_color_hex(kLine), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    return line;
}

// Keeps the start of a long text and marks the cut with '~'.
std::string clip_line(const std::string& line, size_t max_chars) {
    if (line.size() <= max_chars) {
        return line;
    }
    return line.substr(0, max_chars - 1) + "~";
}

// Keeps the end of a long path (the part that matters) and marks the cut with '~'.
std::string clip_path(const std::string& path, size_t max_chars) {
    if (path.size() <= max_chars) {
        return path;
    }
    return "~" + path.substr(path.size() - (max_chars - 1));
}

std::string hex_address(uint32_t value) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned>(value));
    return buffer;
}

bool contains_any(const std::vector<std::string>& lines, std::initializer_list<const char*> needles) {
    for (const auto& line : lines) {
        for (const char* needle : needles) {
            if (line.find(needle) != std::string::npos) {
                return true;
            }
        }
    }
    return false;
}

// Commands that touch USB or install packages need root. Use sudo without a
// password prompt (-n) unless the app already runs as root.
std::vector<std::string> as_root(std::vector<std::string> command) {
    if (geteuid() != 0) {
        command.insert(command.begin(), {"sudo", "-n"});
    }
    return command;
}

} // namespace

FlasherUi::FlasherUi(app::AssetManager& assets, bool& running)
    : assets_(assets), running_(running), terminal_(kTermCols, kTermRows) {
    g_instance = this;
    build();
    platform::set_global_key_listener(key_cb, this);
    timer_ = lv_timer_create(tick_cb, 100, nullptr);
    splash_start_ = lv_tick_get();
    set_state(State::Splash);
}

FlasherUi::~FlasherUi() {
    platform::clear_global_key_listener(key_cb, this);
    if (timer_) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (log_file_) {
        std::fclose(log_file_);
        log_file_ = nullptr;
    }
    if (g_instance == this) {
        g_instance = nullptr;
    }
}

void FlasherUi::build() {
    root_ = lv_obj_create(nullptr);
    lv_obj_remove_style_all(root_);
    lv_obj_set_size(root_, kScreenW, kScreenH);
    lv_obj_set_style_bg_color(root_, lv_color_hex(kBlack), 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);

    const lv_font_t* font_big   = ui_font(assets_, 20);
    const lv_font_t* font_title = ui_font(assets_, 14);
    const lv_font_t* font_body  = ui_font(assets_, 12);
    const lv_font_t* font_small = ui_font(assets_, 10);

    // ---- Splash page: logo + name ----
    splash_page_ = make_page(root_);
    lv_obj_t* splash_logo = lv_image_create(splash_page_);
    lv_image_set_src(splash_logo, logo_large());
    lv_obj_set_style_image_recolor(splash_logo, lv_color_hex(kWhite), 0);
    lv_obj_set_style_image_recolor_opa(splash_logo, LV_OPA_COVER, 0);
    lv_obj_set_pos(splash_logo, 12, 15);
    // Branded splash fonts (Fira Sans, shipped in assets/fonts); fall back to the
    // normal UI font if a file is missing so the splash still shows.
    auto brand_font = [&](const char* file, int size) -> const lv_font_t* {
        const lv_font_t* f = assets_.load_font(file, static_cast<uint32_t>(size));
        return f ? f : ui_font(assets_, size);
    };
    lv_obj_t* splash_name = make_label(splash_page_, brand_font("FiraSans-ExtraBoldItalic.ttf", 38), kGreen, 168, 30, 150);
    lv_label_set_text(splash_name, "STM32");
    lv_obj_t* splash_sub = make_label(splash_page_, brand_font("FiraSans-MediumItalic.ttf", 17), kWhite, 172, 80, 146);
    lv_obj_set_style_text_letter_space(splash_sub, 8, 0);
    lv_label_set_text(splash_sub, "FLASHER");
    for (int i = 0; i < 8; ++i) {
        lv_obj_t* pin = lv_obj_create(splash_page_);
        lv_obj_remove_style_all(pin);
        lv_obj_set_size(pin, 9, 3);
        lv_obj_set_pos(pin, 172 + i * 17, 108);
        lv_obj_set_style_bg_color(pin, lv_color_hex(0x1A700A), 0);
        lv_obj_set_style_bg_opa(pin, LV_OPA_COVER, 0);
    }
    const lv_font_t* font_tag = brand_font("FiraSans-Regular.ttf", 10);
    lv_obj_t* splash_tag = make_label(splash_page_, font_tag, kGrey, 172, 120, 146);
    lv_label_set_text(splash_tag, "USB DFU for CardputerZero");
    lv_obj_t* splash_by = make_label(splash_page_, font_tag, kGrey, 172, 134, 146);
    lv_label_set_text(splash_by, "by Berserker Bob");

    // ---- Browse page: file list ----
    list_page_ = make_page(root_);
    lv_obj_t* header_logo = lv_image_create(list_page_);
    lv_image_set_src(header_logo, logo_small());
    lv_obj_set_style_image_recolor(header_logo, lv_color_hex(kWhite), 0);
    lv_obj_set_style_image_recolor_opa(header_logo, LV_OPA_COVER, 0);
    lv_obj_set_pos(header_logo, 6, 3);
    list_title_ = make_label(list_page_, font_title, kWhite, 38, 7, 276);
    make_line(list_page_, 6, 31, 308);
    for (int i = 0; i < kListRows; ++i) {
        lv_obj_t* row = make_label(list_page_, font_body, kWhite, 6, 34 + i * kRowH, 308);
        lv_label_set_long_mode(row, LV_LABEL_LONG_CLIP);
        lv_obj_set_height(row, kRowH);
        lv_obj_set_style_pad_left(row, 3, 0);
        lv_obj_set_style_pad_top(row, 1, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(kGreen), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        list_rows_[i] = row;
    }
    make_line(list_page_, 6, 148, 308);
    list_footer_ = make_label(list_page_, font_small, kGrey, 6, 153, 308);

    // ---- Text page: address entry, DFU guide, waiting ----
    text_page_ = make_page(root_);
    text_title_ = make_label(text_page_, font_title, kWhite, 10, 8, 300);
    make_line(text_page_, 10, 34, 300);
    text_body_ = make_label(text_page_, font_body, kWhite, 10, 42, 300);
    make_line(text_page_, 10, 148, 300);
    text_footer_ = make_label(text_page_, font_small, kGrey, 10, 153, 300);

    // ---- Run page: live output of dfu-util ----
    run_page_ = make_page(root_);
    run_header_ = make_label(run_page_, font_title, kWhite, 6, 7, 308);
    make_line(run_page_, 6, 31, 308);
    lv_obj_t* text_box = lv_obj_create(run_page_);
    lv_obj_remove_style_all(text_box);
    lv_obj_set_size(text_box, 312, 112);
    lv_obj_set_pos(text_box, 4, 34);
    lv_obj_remove_flag(text_box, LV_OBJ_FLAG_SCROLLABLE);
    run_text_ = make_label(text_box, font_body, kWhite, 0, 0, 312);
    make_line(run_page_, 6, 148, 308);
    run_footer_ = make_label(run_page_, font_small, kGrey, 6, 153, 308);
    lv_label_set_text(run_footer_, "Hold ESC: cancel");

    // ---- Result page ----
    result_page_ = make_page(root_);
    result_title_ = make_label(result_page_, font_big, kWhite, 10, 8, 300);
    make_line(result_page_, 10, 38, 300);
    result_body_ = make_label(result_page_, font_body, kWhite, 10, 46, 300);
    make_line(result_page_, 10, 148, 300);
    result_footer_ = make_label(result_page_, font_small, kGrey, 10, 153, 300);

    lv_screen_load(root_);
}

void FlasherUi::show_text(const char* title, const std::string& body, const char* footer) {
    lv_label_set_text(text_title_, title);
    lv_label_set_text(text_body_, body.c_str());
    lv_label_set_text(text_footer_, footer);
}

void FlasherUi::show_result(const char* title, const std::string& body, const char* footer) {
    lv_label_set_text(result_title_, title);
    lv_label_set_text(result_body_, body.c_str());
    lv_label_set_text(result_footer_, footer);
}

void FlasherUi::set_state(State state) {
    state_ = state;

    set_hidden(splash_page_, state != State::Splash);
    set_hidden(list_page_, state != State::Browse);
    set_hidden(text_page_, !(state == State::Address || state == State::Guide || state == State::Waiting));
    set_hidden(run_page_, state != State::Running);
    set_hidden(result_page_, state != State::Result);

    switch (state) {
        case State::Splash:
            break;
        case State::Browse:
            refresh_list();
            draw_list();
            break;
        case State::Address:
            show_address();
            break;
        case State::Guide:
            show_guide();
            break;
        case State::Waiting:
            found_ = false;
            set_label_color(text_title_, kWhite);
            show_text("WAITING FOR DFU DEVICE",
                      "Plug the board into the USB port\nwith BOOT0 held high.",
                      "ESC: back");
            break;
        case State::Running:
        case State::Result:
            break;
    }
}

// ---------------------------------------------------------------- file browser

void FlasherUi::enter_browse() {
    dfu_util_path_ = platform::find_dfu_util();
    if (dfu_util_path_.empty()) {
        missing_tool_ = true;
        show_missing();
        set_state(State::Result);
        return;
    }
    missing_tool_ = false;
    roots_ = platform::firmware_roots();
    root_dir_.clear();
    cur_dir_.clear();
    selected_ = 0;
    top_ = 0;
    set_state(State::Browse);
}

void FlasherUi::refresh_list() {
    entries_.clear();
    if (cur_dir_.empty()) {
        roots_ = platform::firmware_roots();
        for (const auto& root : roots_) {
            platform::FileEntry entry;
            entry.name = root;
            entry.is_dir = true;
            entries_.push_back(entry);
        }
    } else {
        entries_ = platform::list_firmware_dir(cur_dir_);
    }
    const int count = static_cast<int>(entries_.size());
    selected_ = std::max(0, std::min(selected_, count - 1));
    if (selected_ < top_) {
        top_ = selected_;
    }
    if (selected_ >= top_ + kListRows) {
        top_ = selected_ - kListRows + 1;
    }
}

void FlasherUi::draw_list() {
    if (cur_dir_.empty()) {
        lv_label_set_text(list_title_, "Where is the firmware?");
        lv_label_set_text(list_footer_, "UP/DOWN: move   ENTER: open   ESC: exit");
    } else {
        lv_label_set_text(list_title_, clip_path(cur_dir_, 34).c_str());
        lv_label_set_text(list_footer_, ".bin .hex .dfu   ENTER: pick   ESC: back");
    }

    for (int i = 0; i < kListRows; ++i) {
        lv_obj_t* row = list_rows_[i];
        const int index = top_ + i;
        std::string text;
        bool selected = false;
        uint32_t color = kWhite;

        if (index < static_cast<int>(entries_.size())) {
            const auto& entry = entries_[static_cast<size_t>(index)];
            if (entry.is_dir) {
                text = cur_dir_.empty() ? entry.name : "[" + entry.name + "]";
            } else {
                text = entry.name + "  (" + platform::human_size(entry.size) + ")";
            }
            selected = index == selected_;
        } else if (entries_.empty() && i == 0) {
            text = cur_dir_.empty() ? "(no SD card or folder found)" : "(no .bin / .hex / .dfu files here)";
            color = kGrey;
        }

        lv_label_set_text(row, clip_line(text, 44).c_str());
        lv_obj_set_style_bg_opa(row, selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        set_label_color(row, selected ? kBlack : color);
    }
}

void FlasherUi::open_selected() {
    if (selected_ < 0 || selected_ >= static_cast<int>(entries_.size())) {
        return;
    }
    const platform::FileEntry entry = entries_[static_cast<size_t>(selected_)];
    if (cur_dir_.empty()) {
        root_dir_ = entry.name;
        cur_dir_ = entry.name;
    } else if (entry.is_dir) {
        cur_dir_ = platform::join_path(cur_dir_, entry.name);
    } else {
        select_file(entry.name, entry.size);
        return;
    }
    selected_ = 0;
    top_ = 0;
    refresh_list();
    draw_list();
}

void FlasherUi::go_up() {
    if (cur_dir_.empty()) {
        running_ = false;
        return;
    }
    if (cur_dir_ == root_dir_) {
        cur_dir_.clear();
        root_dir_.clear();
    } else {
        cur_dir_ = platform::parent_dir(cur_dir_);
    }
    selected_ = 0;
    top_ = 0;
    refresh_list();
    draw_list();
}

void FlasherUi::select_file(const std::string& name, uint64_t size) {
    fw_name_ = name;
    fw_path_ = platform::join_path(cur_dir_, name);
    fw_size_ = size;
    platform::firmware_kind(name, fw_kind_);

    switch (fw_kind_) {
        case platform::FirmwareKind::Bin:
            set_state(State::Address);
            break;
        case platform::FirmwareKind::Hex:
        case platform::FirmwareKind::Dfu:
            if (!prepare_firmware()) {
                set_state(State::Result);
                break;
            }
            set_state(State::Guide);
            break;
    }
}

// Works out the file and address that dfu-util will get. HEX files are
// converted to a raw binary here because dfu-util cannot read HEX itself.
bool FlasherUi::prepare_firmware() {
    switch (fw_kind_) {
        case platform::FirmwareKind::Bin: {
            uint32_t address = 0;
            if (!platform::parse_hex_address(addr_text_, address)) {
                show_result("Bad address", "Enter the flash address as hex,\nfor example 08000000.", "ENTER: back");
                return false;
            }
            flash_file_ = fw_path_;
            flash_addr_ = address;
            use_address_ = true;
            return true;
        }
        case platform::FirmwareKind::Hex: {
            uint32_t base = 0;
            uint64_t size = 0;
            std::string error;
            if (!platform::hex_to_bin(fw_path_, kConvertedBin, base, size, error)) {
                show_result("Cannot read HEX", clip_line(fw_name_, 40) + "\n\n" + error, "ENTER: back");
                return false;
            }
            flash_file_ = kConvertedBin;
            flash_addr_ = base;
            fw_size_ = size;
            use_address_ = true;
            return true;
        }
        case platform::FirmwareKind::Dfu:
            flash_file_ = fw_path_;
            use_address_ = false;
            return true;
    }
    return false;
}

// ------------------------------------------------------------ address / guide

uint32_t FlasherUi::current_address() const {
    uint32_t value = 0;
    platform::parse_hex_address(addr_text_, value);
    return value;
}

void FlasherUi::show_address() {
    set_label_color(text_title_, kWhite);
    std::string body = clip_line(fw_name_, 42) + "\n" + platform::human_size(fw_size_) + "\n\n";
    body += "Flash address:  0x" + addr_text_ + "_\n\n";
    const uint32_t value = current_address();
    if (addr_text_.empty()) {
        body += "Type the start address in hex.";
    } else if (value < 0x08000000U) {
        body += "Unusual: STM32 flash normally starts\nat 0x08000000.";
    } else {
        body += "0x08000000 is the start of flash.";
    }
    show_text("Where should it go?", body, "0-9 A-F type   UP/DN: preset   ENTER: ok");
}

void FlasherUi::show_guide() {
    set_label_color(text_title_, kWhite);
    std::string body = clip_line(fw_name_, 42) + "\n";
    body += platform::human_size(fw_size_);
    body += use_address_ ? "  to  " + hex_address(flash_addr_) : "  (addresses are in the file)";
    body += "\n\n";
    body += "1  Hold BOOT0 (button, or jumper to 1)\n";
    body += "2  Tap RESET, or plug in USB\n";
    body += "3  Let go once the USB cable is in";
    show_text("Put the STM32 in DFU mode", body, "ENTER: ready      ESC: back");
}

bool FlasherUi::on_address_key(uint32_t key) {
    if ((key >= '0' && key <= '9') || (key >= 'a' && key <= 'f') || (key >= 'A' && key <= 'F')) {
        if (addr_text_.size() < 8) {
            addr_text_.push_back(static_cast<char>(std::toupper(static_cast<int>(key))));
            show_address();
        }
        return true;
    }
    switch (key) {
        case LV_KEY_BACKSPACE:
            if (!addr_text_.empty()) {
                addr_text_.pop_back();
                show_address();
            }
            break;
        case LV_KEY_UP:
            preset_index_ = (preset_index_ + kPresetCount - 1) % kPresetCount;
            addr_text_ = kPresets[preset_index_];
            show_address();
            break;
        case LV_KEY_DOWN:
            preset_index_ = (preset_index_ + 1) % kPresetCount;
            addr_text_ = kPresets[preset_index_];
            show_address();
            break;
        case LV_KEY_ENTER:
            if (!addr_text_.empty() && prepare_firmware()) {
                set_state(State::Guide);
            } else if (addr_text_.empty()) {
                show_address();
            } else {
                set_state(State::Result);
            }
            break;
        case LV_KEY_ESC:
            set_state(State::Browse);
            break;
        default:
            break;
    }
    return true;
}

// ----------------------------------------------------------------------- tick

void FlasherUi::tick() {
    ++tick_count_;

    switch (state_) {
        case State::Splash:
            if (lv_tick_elaps(splash_start_) >= kSplashMs) {
                enter_browse();
            }
            break;
        case State::Waiting: {
            if (tick_count_ % 3 != 0) {
                break;
            }
            platform::DfuDevice device;
            if (platform::find_dfu_device(device)) {
                if (!found_) {
                    found_ = true;
                    found_since_ = lv_tick_get();
                    device_ = device;
                    set_label_color(text_title_, kGreen);
                    show_text("DFU DEVICE FOUND",
                              "USB ID " + device.id() + "\n\nStarting in a moment...",
                              "ESC: back");
                } else if (lv_tick_elaps(found_since_) >= static_cast<uint32_t>(kFoundStableMs)) {
                    start_flash(false);
                }
            } else {
                if (found_) {
                    found_ = false;
                    set_label_color(text_title_, kWhite);
                }
                const int dots = (tick_count_ / 3) % 4;
                show_text("WAITING FOR DFU DEVICE",
                          std::string("Plug the board into the USB port\nwith BOOT0 held high.\n\nLooking") +
                              std::string(static_cast<size_t>(dots), '.'),
                          "ESC: back");
            }
            break;
        }
        case State::Running:
            pump_process();
            break;
        default:
            break;
    }
}

// ------------------------------------------------------------------- flashing

bool FlasherUi::launch(const std::vector<std::string>& command, const char* header) {
    terminal_.clear();
    cancelled_ = false;
    lv_label_set_text(run_text_, "");
    lv_label_set_text(run_header_, header);

    if (log_file_) {
        std::fclose(log_file_);
        log_file_ = nullptr;
    }
    log_file_ = std::fopen(kLogPath, "wb");

    if (!process_.start(command, kTermCols, kTermRows)) {
        return false;
    }
    set_state(State::Running);
    return true;
}

void FlasherUi::start_flash(bool use_root) {
    job_ = Job::Flash;
    last_as_root_ = use_root;
    offer_sudo_ = false;

    std::vector<std::string> command = {dfu_util_path_, "-d", device_.id(), "-a", "0"};
    if (use_address_) {
        char target[32];
        std::snprintf(target, sizeof(target), "0x%08X:leave", static_cast<unsigned>(flash_addr_));
        command.push_back("-s");
        command.push_back(target);
    }
    command.push_back("-D");
    command.push_back(flash_file_);
    if (use_root) {
        command = as_root(command);
    }

    const std::string header = "Flashing " + clip_line(fw_name_, 34);
    if (!launch(command, header.c_str())) {
        show_result("Could not start", "dfu-util would not start.", "ENTER: back      ESC: exit");
        set_state(State::Result);
    }
}

void FlasherUi::start_install() {
    job_ = Job::Install;
    std::vector<std::string> command =
        as_root({"sh", "-c", "apt-get update && apt-get install -y dfu-util"});
    if (!launch(command, "Installing dfu-util")) {
        show_result("Could not start", "The installer would not start.", "Y: try again      ESC: exit");
        set_state(State::Result);
    }
}

void FlasherUi::feed_output(const char* data, size_t length) {
    terminal_.feed(data, length);
    if (log_file_) {
        std::fwrite(data, 1, length, log_file_);
    }
}

void FlasherUi::pump_process() {
    char buffer[512];
    for (int round = 0; round < 16; ++round) {
        const long count = process_.read_some(buffer, sizeof(buffer));
        if (count <= 0) {
            break;
        }
        feed_output(buffer, static_cast<size_t>(count));
    }

    int exit_code = 0;
    if (process_.poll_exit(exit_code)) {
        // Collect any output that was still waiting.
        for (int round = 0; round < 64; ++round) {
            const long count = process_.read_some(buffer, sizeof(buffer));
            if (count <= 0) {
                break;
            }
            feed_output(buffer, static_cast<size_t>(count));
        }
        if (terminal_.consume_dirty()) {
            lv_label_set_text(run_text_, terminal_.render().c_str());
        }
        if (job_ == Job::Install) {
            finish_install(exit_code);
        } else {
            finish_flash(exit_code);
        }
        return;
    }

    if (terminal_.consume_dirty()) {
        lv_label_set_text(run_text_, terminal_.render().c_str());
    }
}

void FlasherUi::finish_flash(int exit_code) {
    if (log_file_) {
        std::fclose(log_file_);
        log_file_ = nullptr;
    }

    const std::vector<std::string> tail = terminal_.tail(40);
    // After "leave" some chips reset before dfu-util can read the final status, so it
    // reports an error even though the whole file was written. Trust the download line.
    const bool downloaded = contains_any(tail, {"File downloaded successfully"});

    if (cancelled_) {
        show_result("Cancelled", "The flash was stopped.", "ENTER: back      ESC: exit");
    } else if (exit_code == 0 || downloaded) {
        std::string body = clip_line(fw_name_, 42) + " is on the board.\n\n";
        body += "Set BOOT0 back to 0 if you moved a\njumper, then reset the board.";
        show_result("Flash complete!", body, "ENTER: flash another      ESC: exit");
    } else {
        const bool access_problem =
            contains_any(tail, {"LIBUSB_ERROR_ACCESS", "Permission denied", "Operation not permitted"});
        const bool sudo_problem = contains_any(tail, {"password is required", "no tty present"});
        offer_sudo_ = access_problem && !last_as_root_;

        std::string body = "dfu-util exit code " + std::to_string(exit_code) + "\n";
        const bool has_hint = offer_sudo_ || sudo_problem;
        const size_t shown = std::min<size_t>(has_hint ? 3 : 4, tail.size());
        for (size_t i = tail.size() - shown; i < tail.size(); ++i) {
            body += clip_line(tail[i], 38) + "\n";
        }
        if (offer_sudo_) {
            body += "USB access denied: press S for root.\n";
        } else if (sudo_problem) {
            body += "sudo needs a password: run as root.\n";
        }
        body += std::string("Log: ") + kLogPath;
        show_result("Flash failed",
                    body,
                    offer_sudo_ ? "ENTER: back     S: retry as root     ESC: exit" : "ENTER: back      ESC: exit");
    }
    set_state(State::Result);
}

void FlasherUi::finish_install(int exit_code) {
    if (log_file_) {
        std::fclose(log_file_);
        log_file_ = nullptr;
    }

    dfu_util_path_ = platform::find_dfu_util();
    if (exit_code == 0 && !cancelled_ && !dfu_util_path_.empty()) {
        enter_browse();
        return;
    }

    missing_tool_ = true;
    if (cancelled_) {
        show_result("Cancelled", "The install was stopped.", "Y: try again      ESC: exit");
    } else {
        const std::vector<std::string> tail = terminal_.tail(4);
        std::string body = "Install failed (code " + std::to_string(exit_code) + ")\n";
        for (const auto& line : tail) {
            body += clip_line(line, 38) + "\n";
        }
        body += std::string("Log: ") + kLogPath;
        show_result("Install failed", body, "Y: try again      ESC: exit");
    }
    set_state(State::Result);
}

void FlasherUi::cancel_job() {
    cancelled_ = true;
    process_.terminate();
}

void FlasherUi::show_missing() {
    show_result("dfu-util not installed",
                "This app needs the dfu-util program.\n\n"
                "Install it now with apt?\n"
                "(needs internet and sudo)",
                "Y: install now      ESC: exit");
}

// ----------------------------------------------------------------------- keys

bool FlasherUi::on_key(uint32_t key, bool long_pressed) {
    switch (state_) {
        case State::Splash:
            if (!long_pressed) {
                enter_browse();  // any key skips the logo
            }
            return true;
        case State::Browse:
            if (long_pressed) {
                return true;
            }
            switch (key) {
                case LV_KEY_UP:
                    if (selected_ > 0) {
                        --selected_;
                        top_ = std::min(top_, selected_);
                        draw_list();
                    }
                    break;
                case LV_KEY_DOWN:
                    if (selected_ + 1 < static_cast<int>(entries_.size())) {
                        ++selected_;
                        if (selected_ >= top_ + kListRows) {
                            top_ = selected_ - kListRows + 1;
                        }
                        draw_list();
                    }
                    break;
                case LV_KEY_ENTER:
                case LV_KEY_RIGHT:
                    open_selected();
                    break;
                case LV_KEY_ESC:
                case LV_KEY_LEFT:
                    go_up();
                    break;
                default:
                    break;
            }
            return true;
        case State::Address:
            return long_pressed ? true : on_address_key(key);
        case State::Guide:
            if (long_pressed) {
                return true;
            }
            if (key == LV_KEY_ENTER) {
                set_state(State::Waiting);
            } else if (key == LV_KEY_ESC) {
                set_state(fw_kind_ == platform::FirmwareKind::Bin ? State::Address : State::Browse);
            }
            return true;
        case State::Waiting:
            if (key == LV_KEY_ESC && !long_pressed) {
                set_state(State::Guide);
            }
            return true;
        case State::Running:
            if (key == LV_KEY_ESC && long_pressed) {
                cancel_job();
            }
            return true;
        case State::Result:
            if (long_pressed) {
                return true;
            }
            if (missing_tool_) {
                if (key == 'y' || key == 'Y') {
                    start_install();
                } else if (key == LV_KEY_ESC) {
                    running_ = false;
                }
                return true;
            }
            if (key == LV_KEY_ENTER) {
                set_state(State::Browse);
            } else if ((key == 's' || key == 'S') && offer_sudo_) {
                start_flash(true);
            } else if (key == LV_KEY_ESC) {
                running_ = false;
            }
            return true;
    }
    return false;
}

} // namespace view
