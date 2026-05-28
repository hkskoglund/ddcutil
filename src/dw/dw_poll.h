/** @file  dw_poll.h */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DW_POLL_H_
#define DW_POLL_H_

#include "util/data_structures.h"
#include <glib-2.0/glib.h>
#include <stdbool.h>

extern int  nonudev_poll_loop_millisec;
extern int  retry_thread_sleep_factor_millisec;
extern uint64_t post_resume_delay_millisec;

gpointer dw_watch_display_connections(gpointer data);
void invoke_process_screen_change_event(int target_bus, bool force);
Bit_Set_256 dw_get_present_i2c_buses();
void init_dw_poll();

#endif /* DW_POLL_H_ */
