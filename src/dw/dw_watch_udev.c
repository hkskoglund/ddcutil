/** @file dw_watch_udev.c */

// Copyright (C) 2018-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"
#include <glib-2.0/glib.h>
#include "dw_common.h"
#include "dw_poll.h"
#include "dw_udev2.h"

/** Polling loop for Watch_Mode_Udev. */
void dw_watch_loop_udev(Watch_Displays_Data *wdd) {
   dw_udev_setup_monitor();
   while (!terminate_watch_thread) {
      GPtrArray *events = dw_udev_watch(wdd->watch_loop_millisec);
      if (terminate_watch_thread) {
         if (events) g_ptr_array_free(events, true);
         continue;
      }

      if (events) {
         bool full_scan_requested = false;
         for (guint i = 0; i < events->len; i++) {
            Udev_Event_Result *res = g_ptr_array_index(events, i);
            if (res->busno == -1) {
               full_scan_requested = true;
            } else {
               queue_process_screen_change_event(res->busno, true, wdd->watch_mode);
            }
         }

         if (full_scan_requested) { 
            queue_process_screen_change_event(-1, true, wdd->watch_mode);
         }
         g_ptr_array_free(events, true);
       
      } else {
         queue_tracked_buses(wdd->watch_mode);
      }
   }
   dw_udev_stop_monitor();
}