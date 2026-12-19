/*
 * Berserker Bob emblem as an LVGL A8 (alpha-only) image. Colour it at run time
 * with lv_obj_set_style_image_recolor() so one asset serves any theme.
 */

#pragma once

#include "lvgl.h"

namespace view {

// 140 x 140 px, for the splash screen.
const lv_image_dsc_t* logo_large();
// 26 x 26 px, for the browse-screen header.
const lv_image_dsc_t* logo_small();

} // namespace view
