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
#include <glib-2.0/glib.h>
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
int  nonudev_poll_loop_millisec = DEFAULT_POLL_WATCH_LOOP_MILLISEC;
int  retry_thread_sleep_factor_millisec = WATCH_RETRY_THREAD_SLEEP_FACTOR_MILLISEC;

/* ============================================================
 * Internal State Machine Worker (Asynchronous decoupled probing)
 * ============================================================ */

static GThreadPool * dw_prober_pool = NULL;
static _Atomic bool  full_scan_is_queued = false; 
static _Atomic bool  bus_probes_pending[I2C_BUS_MAX];
static GMutex        prober_pool_mutex;

typedef struct {
   int target_bus;
   bool force;
} DW_Update_Task;

/** Parallel worker that executes the state machine update for a single bus. */
static void dw_prober_worker(gpointer data, gpointer user_data) {
    DW_Update_Task *task = (DW_Update_Task *)data;
    if (!task) return;
    int bus = task->target_bus;
    bool force = task->force;
    
    if (!terminate_watch_thread) {
        // invoke_process_screen_change_event handles master_dw_mutex synchronization
        invoke_process_screen_change_event(bus, force);
    }

    if (bus >= 0 && bus < I2C_BUS_MAX) {
        atomic_store(&bus_probes_pending[bus], false);
    }
    free(task);
}

static void init_dw_worker() {
    g_mutex_lock(&prober_pool_mutex);
    if (!dw_prober_pool) {
        GError *err = NULL;
        dw_prober_pool = g_thread_pool_new(dw_prober_worker, NULL, 4, FALSE, &err);
    }
    g_mutex_unlock(&prober_pool_mutex);
}

/** Helper to allocate and push a single task to the worker pool */
static void push_bus_task(int bus, bool force) {
    if (bus < 0 || bus >= I2C_BUS_MAX) return;

    // Prevent redundant prober tasks for the same bus from piling up in the pool
    if (!atomic_exchange(&bus_probes_pending[bus], true)) {
        DW_Update_Task *task = malloc(sizeof(DW_Update_Task));
        if (task) {
            task->target_bus = bus;
            task->force = force;
            g_thread_pool_push(dw_prober_pool, task, NULL);
        } else {
            // Restore flag if allocation fails
            atomic_store(&bus_probes_pending[bus], false);
        }
    }
}

static void queue_process_screen_change_event(int target_bus, bool force) {
   g_mutex_lock(&prober_pool_mutex);
   if (!dw_prober_pool) {
        g_mutex_unlock(&prober_pool_mutex);
        invoke_process_screen_change_event(target_bus, force);
        return;
    }

   if (target_bus == -1) {
       // Explode full scan into individual parallel tasks, but prevent redundant queue pileups
       if (!atomic_exchange(&full_scan_is_queued, true)) {
           Bit_Set_256 existing = EMPTY_BIT_SET_256;
           GDir *dir = g_dir_open("/dev", 0, NULL);
           if (dir) {
               const gchar *name;
               while ((name = g_dir_read_name(dir)) != NULL) {
                   if (name[0] == 'i' && name[1] == '2' && name[2] == 'c' && name[3] == '-') {
                       int busno = atoi(name + 4);
                       if (busno >= 0 && busno < I2C_BUS_MAX) existing = bs256_insert(existing, busno);
                   }
               }
               g_dir_close(dir);
           }
           for (int i = 0; i < I2C_BUS_MAX; i++) {
               if (bs256_contains(existing, i) || bus_status_machines[i].state != BUS_ST_EMPTY) {
                   push_bus_task(i, force);
               }
           }
           atomic_store(&full_scan_is_queued, false); // Safe to queue a new wave now
       }
   } else {
       push_bus_task(target_bus, force);
   }
   g_mutex_unlock(&prober_pool_mutex);
}

/** Queues background updates for any bus currently not in the EMPTY state. 
 *  This ensures state transitions for tracked displays are processed. 
 *  Also performs throttled background discovery for new monitors on existing nodes. */
static void queue_tracked_buses(DDC_Watch_Mode watch_mode) {
   static int discovery_throttle_counter = 0;
   // Background discovery on EMPTY nodes is expensive but necessary as a fallback 
   // for missed hotplug events or slow hardware initialization.
   // Check EMPTY nodes every 15 loops (~30s) in event-driven modes, 
   // or every 5 loops (10s) in Poll mode.
   int throttle_factor = (watch_mode == Watch_Mode_Poll) ? 5 : 15;
   bool discovery_loop = (++discovery_throttle_counter % throttle_factor) == 0;

   Bit_Set_256 existing = EMPTY_BIT_SET_256;
   if (discovery_loop) {
       GDir *dir = g_dir_open("/dev", 0, NULL);
       if (dir) {
           const gchar *name;
           while ((name = g_dir_read_name(dir)) != NULL) {
               if (name[0] == 'i' && name[1] == '2' && name[2] == 'c' && name[3] == '-') {
                   int busno = atoi(name + 4);
                   if (busno >= 0 && busno < I2C_BUS_MAX) existing = bs256_insert(existing, busno);
               }
           }
           g_dir_close(dir);
       }
   }

   for (int i = 0; i < I2C_BUS_MAX; i++) {
      bool is_tracked = (bus_status_machines[i].state != BUS_ST_EMPTY);
      bool discovery_hit = (discovery_loop && bs256_contains(existing, i));

      if (is_tracked || discovery_hit) {
         queue_process_screen_change_event(i, false);
      }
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

/** Checks if a recovery scan is needed after resume from sleep. */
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
         dw_sync_bus_state_machine_with_current_displays();
         g_mutex_unlock(&master_dw_mutex);

         queue_process_screen_change_event(-1, true); // Force a full scan after resume
         return true;
      }
   }
   return false;
}

/* ============================================================
 * Watch Loops
 * ============================================================ */

/** Polling loop for Watch_Mode_Poll. */
static void watch_loop_poll(Watch_Displays_Data *wdd) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "Watch_Mode_Poll loop started");

   while (!terminate_watch_thread) {
      
      if (check_resume_recovery(wdd)) continue;

      // Get current state of existing I2C devices
      Bit_Set_256 current_existing_buses = EMPTY_BIT_SET_256;
      GDir *dir = g_dir_open("/dev", 0, NULL);
      if (dir) {
          const gchar *name;
          while ((name = g_dir_read_name(dir)) != NULL) {
              if (name[0] == 'i' && name[1] == '2' && name[2] == 'c' && name[3] == '-') {
                  int busno = atoi(name + 4);
                  if (busno >= 0 && busno < I2C_BUS_MAX) {
                      current_existing_buses = bs256_insert(current_existing_buses, busno);
                  }
              }
          }
          g_dir_close(dir);
      }

      // Identify buses that have appeared or disappeared
      Bit_Set_256 newly_appeared_buses = bs256_and_not(current_existing_buses, wdd->prev_existing_buses);
      Bit_Set_256 newly_disappeared_buses = bs256_and_not(wdd->prev_existing_buses, current_existing_buses);

      // Queue updates for changed buses
      Bit_Set_256_Iterator appeared_iter = bs256_iter_new(newly_appeared_buses);
      int busno;
      while ((busno = bs256_iter_next(appeared_iter)) >= 0) {
          DBGTRC(debug, TRACE_GROUP, "Bus %d newly appeared. Queuing update.", busno);
          queue_process_screen_change_event(busno, true); // Force update for newly appeared
      }
      bs256_iter_free(appeared_iter);

      Bit_Set_256_Iterator disappeared_iter = bs256_iter_new(newly_disappeared_buses);
      while ((busno = bs256_iter_next(disappeared_iter)) >= 0) {
          DBGTRC(debug, TRACE_GROUP, "Bus %d newly disappeared. Queuing update.", busno);
          queue_process_screen_change_event(busno, true); // Force update for newly disappeared
      }
      bs256_iter_free(disappeared_iter);

      // Also queue updates for any buses currently in a transitional or ready state
      // to ensure their state machines are advanced.
      queue_tracked_buses(wdd->watch_mode); 

      wdd->prev_existing_buses = current_existing_buses;

      dw_split_sleep(wdd->watch_loop_millisec);

      if (terminate_watch_thread) continue;
      
   }
   DBGTRC_DONE(debug, TRACE_GROUP, "Watch_Mode_Poll loop terminated");
}

/** Polling loop for Watch_Mode_Udev. */
static void watch_loop_udev(Watch_Displays_Data *wdd) {
   dw_udev_setup_monitor();
   while (!terminate_watch_thread) {
      if (check_resume_recovery(wdd)) continue;

      GPtrArray *events = dw_udev_watch(wdd->watch_loop_millisec);
      if (terminate_watch_thread) {
         if (events) g_ptr_array_free(events, true);
         continue;
      }

      if (events) {
         bool full_scan_requested = false;
         for (int i = 0; i < events->len; i++) {
            Udev_Event_Result *res = g_ptr_array_index(events, i);
            if (res->busno == -1) full_scan_requested = true; // Udev event indicates a change, so force=true
            else queue_process_screen_change_event(res->busno, true); // Udev event indicates a change, so force=true
         }

         if (full_scan_requested) { // Udev event indicates a change, so force=true
            queue_process_screen_change_event(-1, true);
         }
         g_ptr_array_free(events, true);
       
      } else {
         queue_tracked_buses(wdd->watch_mode);
      }
   }
   dw_udev_stop_monitor();
}

#ifdef USE_X11
/** Polling loop for Watch_Mode_Xevent. */
static void watch_loop_xevent(Watch_Displays_Data *wdd) {
   bool debug = false;
   while (!terminate_watch_thread) {
      if (check_resume_recovery(wdd)) continue;

      // Wait for X11 events or timeout using blocking poll.
      // This eliminates idle wakeups and reduces syscall overhead.
      bool has_events = dw_xevent_wait(wdd->evdata, wdd->watch_loop_millisec);

      if (terminate_watch_thread) continue;

      if (has_events) {
         GArray * x11_buses = NULL;
         if (!terminate_using_x11_event) {
            x11_buses = dw_detect_xevent_screen_change(wdd->evdata);
            if (x11_buses) {
               DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Screen change event occurred");
               if (x11_buses->len == 0) {
                  queue_process_screen_change_event(-1, true); // X11 event indicates a change, so force=true
               } else {
                  for (guint i = 0; i < x11_buses->len; i++) {
                     int busno = g_array_index(x11_buses, int, i);
                     queue_process_screen_change_event(busno, true); // X11 event indicates a change, so force=true
                  }
               }
               g_array_free(x11_buses, TRUE);
            }
         }
      }

      if (!has_events || dw_has_any_transitional_bus_machines()) {
         queue_tracked_buses(wdd->watch_mode);
      }
   }
}
#endif

static void dispatch_watch_loop(Watch_Displays_Data *wdd) {
   switch (wdd->watch_mode) {
   case Watch_Mode_Poll:   watch_loop_poll(wdd);   break;
   case Watch_Mode_Udev:   watch_loop_udev(wdd);   break;
#ifdef USE_X11
   case Watch_Mode_Xevent: watch_loop_xevent(wdd); break;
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
         "Caller process id: %d, caller thread id: %d, our thread id: %d, event_classes=0x%02x, terminate_using_x11_event=%s",
         wdd->main_process_id, wdd->main_thread_id, tid(), wdd->event_classes, sbool(terminate_using_x11_event));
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

   init_dw_worker();

   ldbus_register_prepare_for_sleep_callback(dw_prepare_for_sleep_callback);

   dispatch_watch_loop(wdd);

   ldbus_unregister_prepare_for_sleep_callback(dw_prepare_for_sleep_callback);

   g_mutex_lock(&prober_pool_mutex);
   if (dw_prober_pool) {
       g_thread_pool_free(dw_prober_pool, TRUE, TRUE);
       dw_prober_pool = NULL;
   }
   g_mutex_unlock(&prober_pool_mutex);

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