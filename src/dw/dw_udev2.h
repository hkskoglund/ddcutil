/** @file dw_udev2.h
 *  Watch for monitor addition and removal using UDEV
 */

// Copyright (C) 2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DW_UDEV2_H_
#define DW_UDEV2_H_

/** \cond */
#include <glib-2.0/glib.h>
#include <stdbool.h>
#include "public/ddcutil_types.h"
#include "dw_common.h"
#include "util/udev_util.h"
/** \endcond */

extern bool report_udev_events;

typedef struct {
   Udev_Event_Detail * detail;
   int                 busno; // -1 if not applicable or not found
} Udev_Event_Result;

void dw_udev_stop_monitor(bool wait);
void dw_udev_setup_monitor();

GPtrArray * dw_udev_watch(DW_Context *ctx, int watch_loop_millisec); // Returns array of Udev_Event_Result *

void init_dw_udev2();
#endif /* DW_UDEV2_H_ */
