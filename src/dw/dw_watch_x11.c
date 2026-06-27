/** @file dw_watch_x11.c */

// Copyright (C) 2018-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"
#include <glib.h>
#include <gio/gio.h>
#include "util/debug_util.h"
#include "dw_common.h"
#include "dw_poll.h"

#ifdef USE_X11
#include "dw_xevent.h"

static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

/** Polling loop for Watch_Mode_Xevent. */
void dw_watch_loop_xevent(Watch_Displays_Data *wdd) {
   bool debug = false;
   while (!g_cancellable_is_cancelled(wdd->ctx->watch_cancellable)) {
      // Wait for X11 events or timeout using blocking poll.
      // This eliminates idle wakeups and reduces syscall overhead.
      bool has_events = dw_xevent_wait(wdd->ctx, wdd->evdata, wdd->watch_loop_millisec);

      if (g_cancellable_is_cancelled(wdd->ctx->watch_cancellable)) continue;

      if (has_events) {
         GArray * x11_buses = NULL;
         x11_buses = dw_detect_xevent_screen_change(wdd->evdata);
         if (x11_buses) {
            DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Screen change event occurred");
            if (x11_buses->len == 0) {
               queue_process_screen_change_event(wdd->ctx, DW_SCAN_ALL_BUSES, true, wdd->watch_mode);
            } else {
               for (guint i = 0; i < x11_buses->len; i++) {
                  int busno = g_array_index(x11_buses, int, i);
                  queue_process_screen_change_event(wdd->ctx, busno, true, wdd->watch_mode);
               }
            }
            g_array_free(x11_buses, TRUE);
         }
      }

      if (!has_events || dw_has_any_transitional_bus_machines(wdd->ctx)) {
         queue_tracked_buses(wdd->ctx, wdd->watch_mode, NULL);
      }
   }
}

#else
void dw_watch_loop_xevent(Watch_Displays_Data *wdd) {
    (void)wdd;
}
#endif