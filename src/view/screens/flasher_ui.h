/*
 * STM32 Flasher: pick a firmware file (.bin / .hex / .dfu) from the SD card and
 * flash it to an STM32 in USB DFU mode with dfu-util.
 */

#pragma once

#include "asset_manager.h"
#include "dfu_env.h"
#include "lvgl.h"
#include "mini_term.h"
#include "pty_process.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace view {

class FlasherUi {
public:
    FlasherUi(app::AssetManager& assets, bool& running);
    ~FlasherUi();

    FlasherUi(const FlasherUi&) = delete;
    FlasherUi& operator=(const FlasherUi&) = delete;

    void tick();
    bool on_key(uint32_t key, bool long_pressed);

private:
    enum class State { Splash, Browse, Address, Guide, Waiting, Running, Result };
    enum class Job { Flash, Install };

    static constexpr int kListRows = 7;

    void build();
    void set_state(State state);

    // Browse
    void enter_browse();
    void refresh_list();
    void draw_list();
    void open_selected();
    void go_up();
    void select_file(const std::string& name, uint64_t size);

    // Address / guide / waiting
    void show_text(const char* title, const std::string& body, const char* footer);
    void show_address();
    void show_guide();
    bool on_address_key(uint32_t key);
    uint32_t current_address() const;

    // Flashing
    bool prepare_firmware();
    bool launch(const std::vector<std::string>& command, const char* header);
    void start_flash(bool as_root);
    void start_install();
    void pump_process();
    void feed_output(const char* data, size_t length);
    void finish_flash(int exit_code);
    void finish_install(int exit_code);
    void cancel_job();

    void show_result(const char* title, const std::string& body, const char* footer);
    void show_missing();

    app::AssetManager& assets_;
    bool& running_;

    State state_ = State::Splash;
    uint32_t splash_start_ = 0;
    Job job_ = Job::Flash;
    bool missing_tool_ = false;
    bool cancelled_ = false;
    bool offer_sudo_ = false;
    bool last_as_root_ = false;
    int tick_count_ = 0;
    uint32_t found_since_ = 0;
    bool found_ = false;

    std::string dfu_util_path_;
    platform::DfuDevice device_;

    // File browser
    std::vector<std::string> roots_;
    std::string root_dir_;  // chosen root, "" while the root list is shown
    std::string cur_dir_;
    std::vector<platform::FileEntry> entries_;
    int selected_ = 0;
    int top_ = 0;

    // Chosen firmware
    std::string fw_name_;
    std::string fw_path_;
    uint64_t fw_size_ = 0;
    platform::FirmwareKind fw_kind_ = platform::FirmwareKind::Bin;
    std::string addr_text_ = "08000000";
    std::string flash_file_;   // what dfu-util gets (the converted .bin for HEX files)
    uint32_t flash_addr_ = 0;
    bool use_address_ = true;  // false for .dfu files, which carry their own addresses
    int preset_index_ = 0;

    platform::PtyProcess process_;
    platform::MiniTerm terminal_;
    std::FILE* log_file_ = nullptr;

    lv_obj_t* root_ = nullptr;
    lv_obj_t* splash_page_ = nullptr;
    lv_obj_t* list_page_ = nullptr;
    lv_obj_t* text_page_ = nullptr;
    lv_obj_t* run_page_ = nullptr;
    lv_obj_t* result_page_ = nullptr;

    lv_obj_t* list_title_ = nullptr;
    lv_obj_t* list_rows_[kListRows] = {};
    lv_obj_t* list_footer_ = nullptr;
    lv_obj_t* text_title_ = nullptr;
    lv_obj_t* text_body_ = nullptr;
    lv_obj_t* text_footer_ = nullptr;
    lv_obj_t* run_header_ = nullptr;
    lv_obj_t* run_text_ = nullptr;
    lv_obj_t* run_footer_ = nullptr;
    lv_obj_t* result_title_ = nullptr;
    lv_obj_t* result_body_ = nullptr;
    lv_obj_t* result_footer_ = nullptr;
    lv_timer_t* timer_ = nullptr;
};

} // namespace view
