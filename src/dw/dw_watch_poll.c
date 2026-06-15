/** @file dw_watch_poll.c */

// Copyright (C) 2018-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"
#include "util/data_structures.h"
#include "util/debug_util.h"
#include "dw_common.h"
#include "dw_poll.h"

static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

void dw_watch_loop_poll(Watch_Displays_Data *wdd) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "Watch_Mode_Poll loop started");

   while (!g_cancellable_is_cancelled(wdd->ctx->watch_cancellable)) {
      // Get current state of existing I2C devices
      Bit_Set_256 current_existing_buses = dw_get_present_i2c_buses();

      // Identify buses that have appeared or disappeared
      Bit_Set_256 newly_appeared_buses = bs256_and_not(current_existing_buses, wdd->prev_existing_buses);
      Bit_Set_256 newly_disappeared_buses = bs256_and_not(wdd->prev_existing_buses, current_existing_buses);

      // Queue updates for changed buses
      Bit_Set_256_Iterator appeared_iter = bs256_iter_new(newly_appeared_buses);
      int busno;
      while ((busno = bs256_iter_next(appeared_iter)) >= 0) {
          DBGTRC(debug, TRACE_GROUP, "Bus %d newly appeared. Queuing update.", busno);
          queue_process_screen_change_event(wdd->ctx, busno, true, wdd->watch_mode); 
      }
      bs256_iter_free(appeared_iter);

      Bit_Set_256_Iterator disappeared_iter = bs256_iter_new(newly_disappeared_buses);
      while ((busno = bs256_iter_next(disappeared_iter)) >= 0) {
          DBGTRC(debug, TRACE_GROUP, "Bus %d newly disappeared. Queuing update.", busno);
          queue_process_screen_change_event(wdd->ctx, busno, true, wdd->watch_mode);
      }
      bs256_iter_free(disappeared_iter);

      // Also queue updates for any buses currently in a transitional or ready state
      // to ensure their state machines are advanced.
      queue_tracked_buses(wdd->ctx, wdd->watch_mode, &current_existing_buses); 

      wdd->prev_existing_buses = current_existing_buses;

      dw_split_sleep(wdd->ctx, wdd->watch_loop_millisec);
   }
   DBGTRC_DONE(debug, TRACE_GROUP, "Watch_Mode_Poll loop terminated");
}