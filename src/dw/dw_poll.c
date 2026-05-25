/** @file dw_poll.c
 *
 *  Watch for display changes without using UDEV
 */

// Copyright (C) 2018-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"
#include "public/ddcutil_types.h"

/** \cond */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <glib-2.0/glib.h>
#include <libudev.h>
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
#include "sysfs/sysfs_sys_drm_connector.h"

#include "i2c/i2c_bus_core.h"

#include "ddc/ddc_displays.h"
#include "ddc/ddc_packet_io.h"
#include "ddc/ddc_vcp.h"

#include "dw_common.h"
#include "dw_dref.h"
#include "dw_status_events.h"
#include "dw_udev2.h"
#ifdef USE_X11
#include "dw_xevent.h"
#endif

#include "dw_poll.h"


// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

uint64_t post_resume_delay_millisec = DEFAULT_POST_RESUME_DELAY_MILLISEC;  
int  nonudev_poll_loop_millisec = DEFAULT_UDEV_WATCH_LOOP_MILLISEC;
int  retry_thread_sleep_factor_millisec = WATCH_RETRY_THREAD_SLEEP_FACTOR_MILLISEC;

/* ============================================================
 * Internal State Machine Worker (Asynchronous decoupled probing)
 * ============================================================ */

static GThreadPool * dw_prober_pool = NULL;
static _Atomic bool  full_scan_is_queued = false; // Tracks if a full scan (-1) is already in the queue
static GMutex        prober_pool_mutex;

typedef struct {
   int target_bus;
} DW_Update_Task;

/** Parallel worker that executes the state machine update for a single bus. */
static void dw_prober_worker(gpointer data, gpointer user_data) {
    DW_Update_Task *task = (DW_Update_Task *)data;
    if (!task) return;
    if (terminate_watch_thread) {
        free(task);
        return;
    }

    if (task->target_bus == -1) {
        atomic_store(&full_scan_is_queued, false);
    }

    // invoke_process_screen_change_event handles master_dw_mutex synchronization
    invoke_process_screen_change_event(task->target_bus);
    free(task);
}

static void init_dw_worker() {
    g_mutex_lock(&prober_pool_mutex);
    if (!dw_prober_pool) {
        GError *err = NULL;
        // Use a pool size of 4. Most systems have 1-3 GPUs. 
        // Parallel probing across different GPUs/adapters is safe and efficient.
        dw_prober_pool = g_thread_pool_new(dw_prober_worker, NULL, 4, FALSE, &err);
    }
    g_mutex_unlock(&prober_pool_mutex);
}

static void queue_process_screen_change_event(int target_bus) {
   g_mutex_lock(&prober_pool_mutex);
   if (!dw_prober_pool) {
        g_mutex_unlock(&prober_pool_mutex);
        invoke_process_screen_change_event(target_bus);
        return;
    }

   if (target_bus == -1) {
       if (atomic_load(&full_scan_is_queued)) {
           // A full scan is already in the queue, no need to add another.
         g_mutex_unlock(&prober_pool_mutex);
         return;
       }
       atomic_store(&full_scan_is_queued, true);
          // Explode full scan into individual parallel tasks
       for (int i = 0; i < 256; i++) {
           if (i2c_device_exists(i) || bus_status_machines[i].state != BUS_ST_EMPTY) {
               DW_Update_Task *st = malloc(sizeof(DW_Update_Task));
               st->target_bus = i;
               g_thread_pool_push(dw_prober_pool, st, NULL);
           }
       }
       g_mutex_unlock(&prober_pool_mutex);
       return;

   }
   DW_Update_Task *task = malloc(sizeof(DW_Update_Task));
   task->target_bus = target_bus;
   g_thread_pool_push(dw_prober_pool, task, NULL);
   g_mutex_unlock(&prober_pool_mutex);
}

/** Updates the bus state machine in response to a screen change event.
 * 
 *  @param  target_bus  The specific bus number to update, or -1 for all.
 */
void process_screen_change_event(int target_bus)
{
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "target_bus=%d", target_bus);
   dw_update_bus_state_machine(target_bus);
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

/** Orchestrates the processing of a screen change event with proper locking.
 * 
 *  Ensures the system isn't preparing for sleep before acquiring the master 
 *  display watch mutex and invoking the state machine update.
 *  @param  target_bus  Passed to the underlying state machine update.
 */
void invoke_process_screen_change_event(int target_bus)
{
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "target_bus=%d", target_bus);

   if (is_system_preparing_for_sleep) {
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "System preparing for sleep. Skipping event processing.");
      DBGTRC_DONE(debug, DDCA_TRC_NONE, "");
      return;
   }
   
   // dw_update_bus_state_machine (via process_screen_change_event) now handles 
   // fine-grained locking internally to allow parallel discovery and DDC probes.
   process_screen_change_event(target_bus);

   DBGTRC_DONE(debug, DDCA_TRC_NONE, "");
}

/** Callback function to update the is_system_preparing_for_sleep flag.
 *  Registered with the DBus sleep watch thread.
 */
static void dw_prepare_for_sleep_callback(bool preparing) {
   if (preparing) {
      is_system_preparing_for_sleep = true;
      // Stop the udev monitor if active. This ensures that no events generated 
      // during the hardware power-down phase are buffered.
      dw_udev_stop_monitor();
      
      // Reset the state machine to EMPTY. Avoids ghost events from hardware
      // vanishing during power-down.
      g_mutex_lock(&master_dw_mutex);
      dw_clear_bus_state_machine();
      g_mutex_unlock(&master_dw_mutex);
      
      dw_resume_scan_needed = false;
   } else {
      is_system_preparing_for_sleep = false;
      // Trigger full scan logic when stabilization period ends
      dw_resume_scan_needed = true;
   }
   SYSLOG2(DDCA_SYSLOG_NOTICE, "System is %s for sleep. is_system_preparing_for_sleep = %s",
           preparing ? "preparing" : "resuming", sbool(is_system_preparing_for_sleep));
}


/** Checks if a recovery scan is needed after resume from sleep.
 *  @return true if a recovery scan was performed, signaling the caller to restart its loop.
 */
static bool check_resume_recovery(Watch_Displays_Data *wdd) {
   if (dw_resume_scan_needed && !is_system_preparing_for_sleep) {
      uint64_t elapsed_ns = ldbus_elapsed_since_resume_from_sleep_ns();
      if (elapsed_ns != UINT64_MAX && NANOS2MILLIS(elapsed_ns) >= post_resume_delay_millisec) {
         dw_resume_scan_needed = false;
         SYSLOG2(DDCA_SYSLOG_NOTICE, "Resume stabilization period ended. Performing recovery scan.");
         if (wdd->watch_mode == Watch_Mode_Udev) {
            dw_udev_setup_monitor();
         }
         g_mutex_lock(&master_dw_mutex);
         // Sync known displays into READY state to avoid redundant stabilization delays.
         dw_sync_bus_state_machine_with_current_displays();
         g_mutex_unlock(&master_dw_mutex);

         // Trigger full discovery scan via worker pool. 
         // This avoids deadlock as workers handle their own locking.
         queue_process_screen_change_event(-1);
         return true;
      }
   }
   return false;
}

/** Polling loop for Watch_Mode_Poll. */
static void watch_loop_poll(Watch_Displays_Data *wdd, GArray *deferred_events) {
   while (!terminate_watch_thread) {
      if (check_resume_recovery(wdd)) continue;

      if (deferred_events && deferred_events->len > 0) {
         dw_emit_deferred_events(deferred_events);
      }

      // Skip polling loop sleep if transitional state machines need updates.
      bool is_transitional = dw_has_any_transitional_bus_machines();
      if (!is_transitional) {
         dw_split_sleep(wdd->watch_loop_millisec);
      } else {
         dw_split_sleep(100); // Rapid updates during stabilization
      }

      if (terminate_watch_thread) continue;

      if (is_transitional) {
         // Stabilization phase: update only specific buses to avoid costly full scans.
         for (int i = 0; i < 256; i++) {
            if (bus_status_machines[i].state == BUS_ST_ATTACHING ||
                bus_status_machines[i].state == BUS_ST_DETACHING ||
                bus_status_machines[i].state == BUS_ST_RECHECKING) {
               queue_process_screen_change_event(i);
            }
         }
      } else {
         queue_process_screen_change_event(-1);
      }
   }
}

/** Polling loop for Watch_Mode_Udev. */
static void watch_loop_udev(Watch_Displays_Data *wdd, GArray *deferred_events) {
   dw_udev_setup_monitor();
   while (!terminate_watch_thread) {
      if (check_resume_recovery(wdd)) continue;

      if (deferred_events && deferred_events->len > 0) {
         dw_emit_deferred_events(deferred_events);
      }

      GPtrArray * events = dw_udev_watch(wdd->watch_loop_millisec);
      if (terminate_watch_thread) {
         if (events) g_ptr_array_free(events, true);
         continue;
      }

      if (events) {
         bool full_scan_requested = false;
         Bit_Set_256 target_buses = EMPTY_BIT_SET_256;

         for (int i = 0; i < events->len; i++) {
            Udev_Event_Result *res = g_ptr_array_index(events, i);
            if (res->busno == -1)
               full_scan_requested = true;
            else
               target_buses = bs256_insert(target_buses, res->busno);
         }

         if (full_scan_requested) {
            queue_process_screen_change_event(-1);
         } else {
            for (int i = 0; i < 256; i++) {
               if (bs256_contains(target_buses, i))
                  queue_process_screen_change_event(i);
            }
         }
         g_ptr_array_free(events, true);
       
      } else if (dw_has_any_transitional_bus_machines()) {
         // If no new udev events, update only the buses that are in the middle of stabilization.
         for (int i = 0; i < 256; i++) {
            if (bus_status_machines[i].state == BUS_ST_ATTACHING ||
                bus_status_machines[i].state == BUS_ST_DETACHING ||
                bus_status_machines[i].state == BUS_ST_RECHECKING) {
               queue_process_screen_change_event(i);
            }
         }
      }
   }
   dw_udev_stop_monitor();
}

#ifdef USE_X11
/** Polling loop for Watch_Mode_Xevent. */
static void watch_loop_xevent(Watch_Displays_Data *wdd, GArray *deferred_events) {
   bool debug = false;
   while (!terminate_watch_thread) {
      if (check_resume_recovery(wdd)) continue;

      if (deferred_events && deferred_events->len > 0) {
         dw_emit_deferred_events(deferred_events);
      }

      bool event_found = false;
      if (!terminate_using_x11_event) {
         event_found = dw_detect_xevent_screen_change(wdd->evdata, wdd->watch_loop_millisec);
         if (event_found) {
            DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Screen change event occurred");
            queue_process_screen_change_event(-1);
            SLEEP_MILLIS_SIMPLE(100);
         }
      }

      // Ensure transitional machines are updated even if no X11 event is pending
      bool is_transitional = dw_has_any_transitional_bus_machines();
      if (is_transitional) {
         for (int i = 0; i < 256; i++) {
            if (bus_status_machines[i].state == BUS_ST_ATTACHING ||
                bus_status_machines[i].state == BUS_ST_DETACHING ||
                bus_status_machines[i].state == BUS_ST_RECHECKING) {
               queue_process_screen_change_event(i);
            }
         }
      }

      if (terminate_watch_thread) continue;

      if (!is_transitional && !event_found) {
         dw_split_sleep(wdd->watch_loop_millisec);
      } else {
         dw_split_sleep(100); // Rapid updates during stabilization
      }
   }
}
#endif

static void dispatch_watch_loop(Watch_Displays_Data *wdd, GArray *deferred_events) {
   switch (wdd->watch_mode) {
   case Watch_Mode_Poll:   watch_loop_poll(wdd, deferred_events);   break;
   case Watch_Mode_Udev:   watch_loop_udev(wdd, deferred_events);   break;
#ifdef USE_X11
   case Watch_Mode_Xevent: watch_loop_xevent(wdd, deferred_events); break;
#endif
   default: PROGRAM_LOGIC_ERROR("Unexpected watch_mode: %d", wdd->watch_mode); break;
   }
}

/** Function that executes in the display watch thread.
 *
 *  @param   data  pointer to a #Watch_Displays_Data struct
 */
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
         "Caller process id: %d, caller thread id: %d, our thread id: %d, event_classes=0x%02x, terminate_using_x11_event=%s",
         wdd->main_process_id, wdd->main_thread_id, tid(), wdd->event_classes, sbool(terminate_using_x11_event));
   DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Watching for display connection events: %s",
         sbool(wdd->event_classes & DDCA_EVENT_CLASS_DISPLAY_CONNECTION));
   DBGTRC_NOPREFIX(debug, TRACE_GROUP, "watch_mode = %s, watch_loop_millisec=%d", watch_mode_name(wdd->watch_mode), wdd->watch_loop_millisec);
#ifdef WATCH_DPMS
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Watching for dpms events: %s",
          sbool(wdd->event_classes & DDCA_EVENT_CLASS_DPMS));
#endif

   // Sync the state machine with existing displays. This ensures that we start 
   // in BUS_ST_READY for hardware already known to the library, avoiding
   // redundant stabilization delays on startup or resume.
   g_mutex_lock(&master_dw_mutex);
   dw_sync_bus_state_machine_with_current_displays();
   g_mutex_unlock(&master_dw_mutex);

   init_dw_worker();

   GArray * deferred_events = NULL;
   bool use_deferred_event_queue = false;
   if (use_deferred_event_queue) {
      deferred_events = g_array_new(false,      // zero_terminated
                                    false,      // clear
                                    sizeof(DDCA_Display_Status_Event));
   }

   ldbus_register_prepare_for_sleep_callback(dw_prepare_for_sleep_callback);

   dispatch_watch_loop(wdd, deferred_events);

   ldbus_unregister_prepare_for_sleep_callback(dw_prepare_for_sleep_callback);

   // Cleanup the prober pool
   g_mutex_lock(&prober_pool_mutex);
   if (dw_prober_pool) {
       g_thread_pool_free(dw_prober_pool, TRUE, TRUE);
       dw_prober_pool = NULL;
   }
   g_mutex_unlock(&prober_pool_mutex);

   DBGTRC_DONE(debug, TRACE_GROUP, "Terminating thread.");

   // Take ownership of cleanup to prevent leaks in detached stop scenarios.
   dw_free_watch_displays_data(wdd);
   
   free_current_traced_function_stack();
   return NULL;    // satisfy compiler check that value returned
}

/** Initializes RTTI for the polling-related functions.
 */
void init_dw_poll() {
   RTTI_ADD_FUNC(dw_watch_display_connections);
   RTTI_ADD_FUNC(invoke_process_screen_change_event);
   RTTI_ADD_FUNC(process_screen_change_event);
   RTTI_ADD_FUNC(dw_prepare_for_sleep_callback);
}
