/** @file  dw_poll.h */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DW_POLL_H_
#define DW_POLL_H_

#include "dw_common.h"
#include "util/data_structures.h"
#include <glib.h>
#include <gio/gio.h>
#include <stdbool.h>


enum {
    DW_SCAN_ALL_BUSES    = -1,
    DW_SCAN_MAINTENANCE  = -2
};

gpointer dw_watch_display_connections(gpointer data);
void invoke_process_screen_change_event(DW_Context *ctx, int target_bus, bool force);
Bit_Set_256 dw_get_present_i2c_buses(void);

void dw_watch_loop_poll(Watch_Displays_Data *wdd);
void dw_watch_loop_udev(Watch_Displays_Data *wdd);
void dw_watch_loop_xevent(Watch_Displays_Data *wdd);
void queue_process_screen_change_event(DW_Context *ctx, int target_bus, bool force, DDC_Watch_Mode watch_mode);
void queue_tracked_buses(DW_Context *ctx, DDC_Watch_Mode watch_mode, const Bit_Set_256 *existing_buses);

void init_dw_poll(void);

#endif /* DW_POLL_H_ */
