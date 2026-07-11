/** @file dw_poll.c
 *
 * @brief Watch for display changes and handle I2C bus scanning.
 *
 * This module provides functionality to monitor display connections,
 * handle system power state transitions (sleep/resume), and queue
 * appropriate scans for I2C buses.
 */

// Copyright (C) 2018-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"
#include "public/ddcutil_types.h"

/** \cond */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <gio/gio.h>
#include <libudev.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef USE_X11
#include <X11/Xlib.h>
#endif

#include "util/common_inlines.h"
#include "util/coredefs.h"
#include "util/data_structures.h"
#include "util/dbus_util.h"
#include "util/file_util.h"
#include "util/glib_string_util.h"
#include "util/glib_util.h"
#include "util/libdrm_aux_util.h"
#include "util/linux_util.h"
#include "util/report_util.h"
#include "util/string_util.h"
#include "util/sysfs_filter_functions.h"
#include "util/sysfs_i2c_util.h"
#include "util/sysfs_util.h"
#include "util/traced_function_stack.h"
#include "util/udev_util.h"

#include "base/core.h"
#include "base/displays.h"
#include "base/ddc_errno.h"
#include "base/drm_connector_state.h"
#include "base/i2c_bus_base.h"
#include "base/linux_errno.h"
#include "base/rtti.h"
#include "base/sleep.h"
/** \endcond */

#include "sysfs/sysfs_dpms.h"
#include "sysfs/sysfs_base.h"
#include "sysfs/sysfs_i2c_info.h"
#include "sysfs/sysfs_sys_drm_connector.h"
#include "i2c/i2c_bus_core.h"
#include "ddc/ddc_displays.h"
#include "ddc/ddc_packet_io.h"
#include "ddc/ddc_vcp.h"

#include "dw_common.h"
#include "dw_dref.h"
#include "dw_status_events.h"
#include "dw_worker.h"
#include "dw_udev2.h"
#ifdef USE_X11
#include "dw_xevent.h"
#endif

#include "dw_poll.h"

// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

// Define scan constants for readability
#define DW_SCAN_ALL_BUSES   -1  ///< Full scan of all I2C buses.
#define DW_SCAN_MAINTENANCE -2  ///< Maintenance call (no actual scan).

/* ============================================================
 * Utilities
 * ============================================================ */

/**
 * @brief Scans /sys/class/i2c-dev and returns a bitset of existing I2C buses.
 *
 * This function reads the /sys/class/i2c-dev directory to detect available I2C buses.
 * It filters out ignorable devices (e.g., virtual or non-DDC buses) and returns a bitset
 * where each bit represents an existing I2C bus.
 *
 * @return A Bit_Set_256 where each bit represents an existing I2C bus.
 */
Bit_Set_256 dw_get_present_i2c_buses(void) {
   Bit_Set_256 existing = EMPTY_BIT_SET_256;
   GDir *dir = g_dir_open("/sys/class/i2c-dev", 0, NULL);
   if (dir) {
       const gchar *name;
       while ((name = g_dir_read_name(dir)) != NULL) {
           // Optimized check for "i2c-" prefix
           if (name[0] == 'i' && name[1] == '2' && name[2] == 'c' && name[3] == '-') {
               int busno = atoi(name + 4);
               if (busno < 0 || busno >= I2C_BUS_MAX) {
                   continue;
               }

               if (sysfs_is_ignorable_i2c_device(busno)) {
                   SYSLOG2(DDCA_SYSLOG_DEBUG, "Ignoring i2c bus %d", busno);
                   continue;
               }

               existing = bs256_insert(existing, busno);
           }
       }
       g_dir_close(dir);
   } else {
      SYSLOG2(DDCA_SYSLOG_WARNING, "Failed to open /sys/class/i2c-dev: %s", strerror(errno));
   }
   return existing;
}

/**
 * @brief Handles resume stabilization logic.
 *
 * Checks if the system has stabilized after resume from sleep.
 * If stabilized, performs recovery actions (e.g., udev monitor setup, bus sync)
 * and upgrades the request to a full scan.
 *
 * @param ctx The display watch context.
 * @param watch_mode Current loop mode.
 * @param target_bus Pointer to the target bus (may be updated to DW_SCAN_ALL_BUSES).
 * @param force Pointer to the force flag (may be updated to true to bypass sysfs caching).
 * @return true if stabilization is complete and the request should proceed, false otherwise.
 */
static bool handle_resume_stabilization(DW_Context *ctx, DDC_Watch_Mode watch_mode, int *target_bus, bool *force) {
   const uint64_t elapsed_ns = ldbus_elapsed_since_resume_from_sleep_ns();
   if (elapsed_ns == UINT64_MAX) {
      SYSLOG2(DDCA_SYSLOG_WARNING, "Failed to get elapsed time since resume. Ignoring request.");
      return false;
   }

   if (NANOS2MILLIS(elapsed_ns) < post_resume_delay_millisec) {
      return false; // Still in stabilization window.
   }

   // Stabilization period ended.
   ctx->resume_scan_needed = false;
   SYSLOG2(DDCA_SYSLOG_NOTICE, "Resume stabilization period ended. Performing recovery scan.");

   if (watch_mode == Watch_Mode_Udev) {
      dw_udev_setup_monitor();
   }

   g_mutex_lock(&ctx->mutex);
   dw_sync_bus_state_machine_with_current_displays(ctx);
   g_mutex_unlock(&ctx->mutex);

   // Upgrade to full scan.
   *target_bus = DW_SCAN_ALL_BUSES;
   *force = true;
   return true;
}

/**
 * @brief Centralized gateway for queuing state machine updates.
 *
 * Handles system power state (sleep/resume) transitions and queues appropriate scans.
 * If the system is sleeping or a cancellation is requested, the function returns early.
 * If resume stabilization is needed, it performs recovery actions and upgrades the request
 * to a full scan.
 *
 * @param ctx The display watch context.
 * @param target_bus Bus number to probe. Use DW_SCAN_ALL_BUSES for a full scan,
 *                   or DW_SCAN_MAINTENANCE for heartbeat/maintenance.
 * @param force If true, bypass sysfs status caching and force a rescan.
 * @param watch_mode Current loop mode, needed for post-resume initialization.
 */
void queue_process_screen_change_event(DW_Context *ctx, int target_bus, bool force, DDC_Watch_Mode watch_mode) {
   // Gateway 1: Reject all tasks while system is going to sleep.
   g_mutex_lock(&ctx->mutex);
   bool is_cancelled = g_cancellable_is_cancelled(ctx->watch_cancellable);
   g_mutex_unlock(&ctx->mutex);

   if (ctx->is_sleeping || is_cancelled) {
      return;
   }

   // Gateway 2: Handle resume stabilization.
   if (ctx->resume_scan_needed) {
      if (!handle_resume_stabilization(ctx, watch_mode, &target_bus, &force)) {
         return;
      }
   }

   // Ignore maintenance calls.
   if (target_bus == DW_SCAN_MAINTENANCE) {
      return;
   }

   // Queue the appropriate scan.
   if (target_bus == DW_SCAN_ALL_BUSES) {
      dw_worker_queue_full_scan(ctx, force);
   } else {
      dw_worker_queue_bus_scan(ctx, target_bus, force);
   }
}

/**
 * @brief Queues background updates for any bus currently not in the EMPTY state.
 *
 * This ensures state transitions for tracked displays are processed.
 * Also performs throttled background discovery for new monitors on existing nodes.
 * The throttling frequency depends on the watch mode (Poll: every 5 loops, Udev: every 15 loops).
 *
 * @param ctx The display watch context.
 * @param watch_mode Current loop mode (affects throttling frequency).
 * @param existing_buses Optional bitset of already detected i2c nodes.
 *                        If provided, avoids rescanning /sys/class/i2c-dev.
 */
void queue_tracked_buses(DW_Context *ctx, DDC_Watch_Mode watch_mode, const Bit_Set_256 *existing_buses) {
   // Use atomic counter for thread safety
   const unsigned int counter = atomic_fetch_add(&ctx->discovery_throttle_counter, 1);
   const int throttle_factor = (watch_mode == Watch_Mode_Poll) ? 5 : 15;
   const bool discovery_loop = (counter % throttle_factor) == 0;

   Bit_Set_256 existing = EMPTY_BIT_SET_256;
   if (discovery_loop) {
      existing = existing_buses ? *existing_buses : dw_get_present_i2c_buses();
   }

   bool any_bus_queued = false;
   for (int i = 0; i < I2C_BUS_MAX; i++) {
      bool should_queue = ctx->machines[i].state != BUS_ST_EMPTY || (discovery_loop && bs256_contains(existing, i));

      if (should_queue) {
         queue_process_screen_change_event(ctx, i, false, watch_mode);
         any_bus_queued = true;
      }
   }

   if (!any_bus_queued) {
      // Maintenance call to ensure resume logic is evaluated even when no buses are active.
      queue_process_screen_change_event(ctx, DW_SCAN_MAINTENANCE, false, watch_mode);
   }
}

/**
 * @brief Updates the bus state machine in response to a screen change event.
 *
 * Calls dw_update_bus_state_machine with the given target_bus and force flag.
 *
 * @param ctx The display watch context.
 * @param target_bus Bus number to update.
 * @param force If true, bypass sysfs status caching.
 */
static void process_screen_change_event(DW_Context *ctx, int target_bus, bool force) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "target_bus=%d", target_bus);
   dw_update_bus_state_machine(ctx, target_bus, force);
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

/**
 * @brief Orchestrates the processing of a screen change event with proper locking.
 *
 * Checks if the system is sleeping (with mutex protection) before processing.
 *
 * @param ctx The display watch context.
 * @param target_bus Bus number to update.
 * @param force If true, bypass sysfs status caching.
 */
void invoke_process_screen_change_event(DW_Context *ctx, int target_bus, bool force) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "target_bus=%d", target_bus);

   g_mutex_lock(&ctx->mutex);
   bool is_sleeping = ctx->is_sleeping;
   g_mutex_unlock(&ctx->mutex);

   if (is_sleeping) {
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "System preparing for sleep. Skipping event processing.");
      DBGTRC_DONE(debug, DDCA_TRC_NONE, "");
      return;
   }

   process_screen_change_event(ctx, target_bus, force);
   DBGTRC_DONE(debug, DDCA_TRC_NONE, "");
}

/**
 * @brief Callback function to update the system sleep state.
 *
 * This function is called when the system is preparing for sleep or resuming.
 * It updates the is_sleeping flag and performs necessary cleanup or initialization.
 *
 * @param preparing If true, the system is preparing for sleep. If false, the system is resuming.
 */
static void dw_prepare_for_sleep_callback(bool preparing) {
   g_mutex_lock(&dw_ctx.mutex);
   if (preparing) {
      dw_ctx.is_sleeping = true;
      dw_udev_stop_monitor(false);

      dw_clear_bus_state_machine(&dw_ctx);
      dw_ctx.resume_scan_needed = false;
   } else {
      dw_ctx.is_sleeping = false;
      dw_ctx.resume_scan_needed = true;
   }
   g_mutex_unlock(&dw_ctx.mutex);

   SYSLOG2(DDCA_SYSLOG_NOTICE, "System is %s for sleep. is_sleeping = %s",
           preparing ? "preparing" : "resuming", sbool(dw_ctx.is_sleeping));
}

static void dispatch_watch_loop(Watch_Displays_Data *wdd) {
   switch (wdd->watch_mode) {
   case Watch_Mode_Poll:    dw_watch_loop_poll(wdd);    break;
   case Watch_Mode_Udev:    dw_watch_loop_udev(wdd);    break;
   case Watch_Mode_Dynamic: dw_watch_loop_udev(wdd);    break;
#ifdef USE_X11
   case Watch_Mode_Xevent:  dw_watch_loop_xevent(wdd);  break;
#endif
   default: PROGRAM_LOGIC_ERROR("Unexpected watch_mode: %d", wdd->watch_mode); break;
   }
}

/**
 * @brief Function that executes in the display watch thread.
 *
 * This function initializes the watch loop, registers callbacks, and processes
 * display connection events. It runs in a separate thread and handles cleanup
 * upon termination.
 *
 * @param data Pointer to Watch_Displays_Data structure.
 * @return NULL (always).
 */
gpointer dw_watch_display_connections(gpointer data) {
   bool debug = false;
   Watch_Displays_Data *wdd = data;

   // Replace assert with g_return_val_if_fail
   g_return_val_if_fail(wdd != NULL, NULL);
   g_return_val_if_fail(memcmp(wdd->marker, WATCH_DISPLAYS_DATA_MARKER, 4) == 0, NULL);
   g_return_val_if_fail(wdd->watch_mode == Watch_Mode_Xevent || wdd->watch_mode == Watch_Mode_Poll || wdd->watch_mode == Watch_Mode_Udev, NULL);
#ifdef USE_X11
   if (wdd->watch_mode == Watch_Mode_Xevent)
      g_return_val_if_fail(wdd->evdata != NULL, NULL);
#endif

   DBGTRC_STARTING(debug, TRACE_GROUP,
         "Caller process id: %d, caller thread id: %d, our thread id: %d, event_classes=0x%02x",
         wdd->main_process_id, wdd->main_thread_id, tid(), wdd->event_classes);
   DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Watching for display connection events: %s",
         sbool(wdd->event_classes & DDCA_EVENT_CLASS_DISPLAY_CONNECTION));
   DBGTRC_NOPREFIX(debug, TRACE_GROUP, "watch_mode = %s, watch_loop_millisec=%d", watch_mode_name(wdd->watch_mode), wdd->watch_loop_millisec);
#ifdef WATCH_DPMS
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Watching for dpms events: %s",
          sbool(wdd->event_classes & DDCA_EVENT_CLASS_DPMS));
#endif

   g_mutex_lock(&wdd->ctx->mutex);
   dw_sync_bus_state_machine_with_current_displays(wdd->ctx);
   g_mutex_unlock(&wdd->ctx->mutex);

   dw_worker_init();

   ldbus_register_prepare_for_sleep_callback(dw_prepare_for_sleep_callback);

   dispatch_watch_loop(wdd);

   ldbus_unregister_prepare_for_sleep_callback(dw_prepare_for_sleep_callback);

   dw_worker_deinit();

   DBGTRC_DONE(debug, TRACE_GROUP, "Terminating thread.");

   dw_free_watch_displays_data(wdd);
   free_current_traced_function_stack();
   return NULL;
}

/**
 * @brief Initializes RTTI for the polling-related functions.
 *
 * Registers the functions in this module with the RTTI system for debugging and introspection.
 */
void init_dw_poll(void) {
   RTTI_ADD_FUNC(dw_watch_display_connections);
   RTTI_ADD_FUNC(invoke_process_screen_change_event);
   RTTI_ADD_FUNC(process_screen_change_event);
   RTTI_ADD_FUNC(dw_prepare_for_sleep_callback);
}