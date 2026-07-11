/** @file dw_main.h */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DW_MAIN_H_
#define DW_MAIN_H_

/** \cond */
#include <glib.h>
#include <gio/gio.h>

#include "public/ddcutil_types.h"

#include "util/error_info.h"
/** \endcond */

/** Forward declaration of the internal context struct. */
typedef struct dw_context_s DW_Context;

extern DDC_Watch_Mode watch_displays_mode;
extern bool           enable_watch_displays;
extern bool           enable_dw_start_check_dev_i2c_devices_rw;
extern int            dw_start_watch_delay_ms;

Error_Info * dw_start_watch_displays(DW_Context *ctx, DDCA_Display_Event_Class event_classes);
DDCA_Status  dw_stop_watch_displays(DW_Context *ctx, bool wait, DDCA_Display_Event_Class* enabled_classes);
DDCA_Status  dw_get_active_watch_classes(DW_Context *ctx, DDCA_Display_Event_Class * classes_loc);
Error_Info * dw_redetect_displays(DW_Context *ctx);
bool         dw_is_running_under_powerdevil(void);
bool         dw_is_watch_displays_executing(void);
void         dw_get_display_watch_settings(DW_Context *ctx, DDCA_DW_Settings * settings_buffer);
DDCA_Status  dw_set_display_watch_settings(DW_Context *ctx, const DDCA_DW_Settings * settings_buffer);
void         init_dw_main(void);

#endif /* DW_MAIN_H_ */
