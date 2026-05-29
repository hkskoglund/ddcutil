/** @file dw_poll.c
 *
 * Watch for display changes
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

uint64_t post_resume_delay_millisec = DEFAULT_POST_RESUME_DELAY_MILLISEC;  
int  nonudev_poll_loop_millisec = DEFAULT_POLL_WATCH_LOOP_MILLISEC;
int  retry_thread_sleep_factor_millisec = WATCH_RETRY_THREAD_SLEEP_FACTOR_MILLISEC;

/* ============================================================
 * Utilities
 * ============================================================ */

/** Helper function to scan /dev and return a bitset of existing I2C buses. */
Bit_Set_256 dw_get_present_i2c_buses() {
   Bit_Set_256 existing = EMPTY_BIT_SET_256;
   GDir *dir = g_dir_open("/sys/class/i2c-dev", 0, NULL);
   if (dir) {
       const gchar *name;
       while ((name = g_dir_read_name(dir)) != NULL) {
           // Optimized check for "i2c-" prefix
           if (name[0] == 'i' && name[1] == '2' && name[2] == 'c' && name[3] == '-') {
               int busno = atoi(name + 4);
               if (busno >= 0 && busno < I2C_BUS_MAX) {
                  if (!sysfs_is_ignorable_i2c_device(busno))
                      existing = bs256_insert(existing, busno);
               }
           }
       }
       g_dir_close(dir);
   }
   return existing;
}

/**
 * Centralized gateway for queuing state machine updates.
 * Handles system power state (sleep/resume) transitions.
 *
 * @param target_bus Bus number to probe. -1 for full scan. -2 for heartbeat/maintenance.
 * @param force If true, bypass sysfs status optimizations.
 * @param watch_mode Current loop mode, needed for post-resume initialization.
 */
void queue_process_screen_change_event(int target_bus, bool force, DDC_Watch_Mode watch_mode) {
   // Gateway 1: Reject all tasks while system is going to sleep.
   if (is_system_preparing_for_sleep || g_cancellable_is_cancelled(dw_watch_cancellable)) return;

   // Gateway 2: Manage resume stabilization.
   if (dw_resume_scan_needed) {
      uint64_t elapsed_ns = ldbus_elapsed_since_resume_from_sleep_ns();
      if (elapsed_ns != UINT64_MAX && NANOS2MILLIS(elapsed_ns) >= post_resume_delay_millisec) {
         dw_resume_scan_needed = false;
         SYSLOG2(DDCA_SYSLOG_NOTICE, "Resume stabilization period ended. Performing recovery scan.");
         if (watch_mode == Watch_Mode_Udev) {
            dw_udev_setup_monitor();
         }
         g_mutex_lock(&master_dw_mutex);
         dw_sync_bus_state_machine_with_current_displays();
         g_mutex_unlock(&master_dw_mutex);
         // Upgrade this request to a full scan to ensure everything is caught up.
         target_bus = -1;
         force = true;
      } else {
         return; // Still in stabilization window, ignore probing requests.
      }
   }

   if (target_bus == -2) return; // Maintenance call handled.

   if (target_bus == -1) {
       dw_worker_queue_full_scan(force);
   } else {
       dw_worker_queue_bus_scan(target_bus, force);
   }
}

/** Queues background updates for any bus currently not in the EMPTY state. 
 *  This ensures state transitions for tracked displays are processed. 
 *  Also performs throttled background discovery for new monitors on existing nodes.
 *  @param existing_buses Optional bitset of already detected i2c nodes to avoid redundant dir scans. */
void queue_tracked_buses(DDC_Watch_Mode watch_mode, const Bit_Set_256 *existing_buses) {
   static int discovery_throttle_counter = 0;
   // Background discovery on EMPTY nodes is expensive but necessary as a fallback 
   // for missed hotplug events or slow hardware initialization.
   // Check EMPTY nodes every 15 loops (~30s) in event-driven modes, 
   // or every 5 loops (10s) in Poll mode.
   int throttle_factor = (watch_mode == Watch_Mode_Poll) ? 5 : 15;
   bool discovery_loop = (++discovery_throttle_counter % throttle_factor) == 0;

   Bit_Set_256 existing = EMPTY_BIT_SET_256;
   if (discovery_loop) {
       if (existing_buses)
           existing = *existing_buses;
       else
           existing = dw_get_present_i2c_buses();
   }

   bool any_bus_queued = false;
   for (int i = 0; i < I2C_BUS_MAX; i++) {
      bool is_tracked = (bus_status_machines[i].state != BUS_ST_EMPTY);
      bool discovery_hit = (discovery_loop && bs256_contains(existing, i));

      if (is_tracked || discovery_hit) {
         queue_process_screen_change_event(i, false, watch_mode);
         any_bus_queued = true;
      }
   }

   if (!any_bus_queued) {
      // Maintenance call to ensure resume logic is evaluated even when no buses are active.
      queue_process_screen_change_event(-2, false, watch_mode);
   }
}

/** Updates the bus state machine in response to a screen change event. */
void process_screen_change_event(int target_bus, bool force) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "target_bus=%d", target_bus);
   dw_update_bus_state_machine(target_bus, force);
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

/** Orchestrates the processing of a screen change event with proper locking. */
void invoke_process_screen_change_event(int target_bus, bool force) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "target_bus=%d", target_bus);

   if (is_system_preparing_for_sleep) {
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "System preparing for sleep. Skipping event processing.");
      DBGTRC_DONE(debug, DDCA_TRC_NONE, "");
      return;
   }
   
   process_screen_change_event(target_bus, force);
   DBGTRC_DONE(debug, DDCA_TRC_NONE, "");
}

/** Callback function to update the is_system_preparing_for_sleep flag. */
static void dw_prepare_for_sleep_callback(bool preparing) {
   if (preparing) {
      is_system_preparing_for_sleep = true;
      dw_udev_stop_monitor();
      
      g_mutex_lock(&master_dw_mutex);
      dw_clear_bus_state_machine();
      g_mutex_unlock(&master_dw_mutex);
      
      dw_resume_scan_needed = false;
   } else {
      is_system_preparing_for_sleep = false;
      dw_resume_scan_needed = true;
   }
   SYSLOG2(DDCA_SYSLOG_NOTICE, "System is %s for sleep. is_system_preparing_for_sleep = %s",
           preparing ? "preparing" : "resuming", sbool(is_system_preparing_for_sleep));
}

static void dispatch_watch_loop(Watch_Displays_Data *wdd) {
   switch (wdd->watch_mode) {
   case Watch_Mode_Poll:   dw_watch_loop_poll(wdd);   break;
   case Watch_Mode_Udev:   dw_watch_loop_udev(wdd);   break;
#ifdef USE_X11
   case Watch_Mode_Xevent: dw_watch_loop_xevent(wdd); break;
#endif
   default: PROGRAM_LOGIC_ERROR("Unexpected watch_mode: %d", wdd->watch_mode); break;
   }
}

/** Function that executes in the display watch thread. */
gpointer dw_watch_display_connections(gpointer data) {
   bool debug = false;
   Watch_Displays_Data * wdd = data;
   assert(wdd && memcmp(wdd->marker, WATCH_DISPLAYS_DATA_MARKER, 4) == 0);
   assert(wdd->watch_mode == Watch_Mode_Xevent  || wdd->watch_mode == Watch_Mode_Poll || wdd->watch_mode == Watch_Mode_Udev);
#ifdef USE_X11
   if (wdd->watch_mode == Watch_Mode_Xevent)
      assert(wdd->evdata);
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

   g_mutex_lock(&master_dw_mutex);
   dw_sync_bus_state_machine_with_current_displays();
   g_mutex_unlock(&master_dw_mutex);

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

/** Initializes RTTI for the polling-related functions. */
void init_dw_poll() {
   RTTI_ADD_FUNC(dw_watch_display_connections);
   RTTI_ADD_FUNC(invoke_process_screen_change_event);
   RTTI_ADD_FUNC(process_screen_change_event);
   RTTI_ADD_FUNC(dw_prepare_for_sleep_callback);
}