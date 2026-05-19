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
#include "dw_recheck.h"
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
GMutex process_event_mutex;

// Global cache for syspath/sysname/prop_connector to full_subdir mapping
static GHashTable *s_connector_path_cache = NULL;

static char *create_connector_cache_key(const char *syspath, const char *sysname, const char *prop_connector) {
    return g_strdup_printf("%s|%s|%s", syspath, sysname, prop_connector);
}

/** Reads the 'status' attribute from a given DRM connector sysfs path.
 *
 *  @param connector_path The full path to the DRM connector directory.
 *  @return A newly allocated string containing the status, or NULL if not found.
 *          The caller is responsible for freeing the returned string.
 */
static char *read_sysfs_status(const char *connector_path) {
   char *full_path = g_build_filename(connector_path, "status", NULL);
   char *status = file_get_first_line(full_path, false);
   g_free(full_path);
   return status;
}

/** Reads the 'dpms' attribute from a given DRM connector sysfs path.
 *
 *  @param connector_path The full path to the DRM connector directory.
 *  @return A newly allocated string containing the DPMS state, or NULL if not found.
 *          The caller is responsible for freeing the returned string.
 */
static char *read_sysfs_dpms(const char *connector_path) {
   char *full_path = g_build_filename(connector_path, "dpms", NULL);
   char *dpms = file_get_first_line(full_path, false);
   g_free(full_path);
   return dpms;
}

/** Updates the bus state machine in response to a screen change event.
 * 
 *  @param  full_scan  If true, forces a complete rescan of all possible I2C buses.
 */
void process_screen_change_event(bool full_scan)
{
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "full_scan=%s", sbool(full_scan));
   dw_update_bus_state_machine(full_scan);
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

void dw_process_screen_change_event_locked(bool full_scan);

/** Orchestrates the processing of a screen change event with proper locking.
 * 
 *  Ensures the system isn't preparing for sleep before acquiring the master 
 *  display watch mutex and invoking the state machine update.
 *  @param  full_scan  Passed to the underlying state machine update.
 */
void invoke_process_screen_change_event(bool full_scan)
{
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "");

   if (is_system_preparing_for_sleep) {
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "System preparing for sleep. Skipping event processing.");
      DBGTRC_DONE(debug, DDCA_TRC_NONE, "");
      return;
   }

   DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Locking master_dw_mutex, thread_id = %d", TID());
   g_mutex_lock(&master_dw_mutex);

   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "locking process_event_mutex");
   g_mutex_lock(&process_event_mutex);
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Processing screen change event");

   // The per-bus state machine handles stabilization and hotplug logic
   dw_process_screen_change_event_locked(full_scan);

   g_mutex_unlock(&process_event_mutex);
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "unlocked process_event_mutex");

   DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Unlocking master_dw_mutex, thread_id = %d", TID());
   g_mutex_unlock(&master_dw_mutex);

   DBGTRC_DONE(debug, DDCA_TRC_NONE, "");
}



/** Function that executes in the display watch thread.
 *
 *  @param   data  pointer to a #Watch_Displays_Data struct
 */
gpointer dw_watch_display_connections(gpointer data) {
   bool debug = false;
   bool use_deferred_event_queue = false;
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

   /* May need to wait on startup or during redetection when buses are discarded.
   int wait_loop_ct = 0;
   while (!all_i2c_buses && !terminate_watch_thread) {
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Waiting for all_i2c_buses initialization...");
      if (wait_loop_ct++ % 20 == 0) {
         SYSLOG2(DDCA_SYSLOG_NOTICE, "Waiting for all_i2c_buses (loop count: %d)", wait_loop_ct);
      }
      SLEEP_MILLIS_SIMPLE(500);
   } */

   // Sync the state machine with existing displays. This ensures that we start 
   // in BUS_ST_READY for hardware already known to the library, avoiding
   // redundant stabilization delays on startup or resume.
   g_mutex_lock(&master_dw_mutex);
   dw_sync_bus_state_machine_with_current_displays();
   g_mutex_unlock(&master_dw_mutex);

   pid_t cur_pid = getpid();
   pid_t cur_tid = get_thread_id();
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Our process id: %d, our thread id: %d", cur_pid, cur_tid);

#ifdef WATCH_DPMS
   bool watch_dpms = wdd->event_classes & DDCA_EVENT_CLASS_DPMS;
   BS256 bs_sleepy_buses   = EMPTY_BIT_SET_256;
#endif

   GArray * deferred_events = NULL;
   if (use_deferred_event_queue) {
      deferred_events = g_array_new(false,      // zero_terminated
                                    false,      // clear
                                    sizeof(DDCA_Display_Status_Event));
   }

   if (!s_connector_path_cache)
      s_connector_path_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

   if (wdd->watch_mode == Watch_Mode_Udev) {
      dw_udev_setup();
   }

   int slept_millisec = 0;   // will contain length of final sleep

   while (!terminate_watch_thread) {
      if (deferred_events && deferred_events->len > 0) {
         dw_emit_deferred_events(deferred_events);
      }
      else if (wdd->watch_mode == Watch_Mode_Poll) {
         // Skip polling loop sleep if transitional state machines need updates.
         // This ensures faster stabilization than the full poll interval.
         if (!dw_has_any_transitional_bus_machines()) {
            slept_millisec = dw_split_sleep(wdd->watch_loop_millisec);
         }
      }

      if (terminate_watch_thread)
         continue;

      bool event_occurred = true;
      bool full_scan = true;
      char *connector_path = NULL;
      if (wdd->watch_mode == Watch_Mode_Udev) {
         GPtrArray * events = dw_udev_watch(wdd->watch_loop_millisec);
         if (terminate_watch_thread) {
            if (events) g_ptr_array_free(events, true);
            continue;
         }
         event_occurred = (events != NULL);
         full_scan = event_occurred;
         if (events) {
            SYSLOG2(DDCA_SYSLOG_NOTICE, "udev events detected, count=%u", events->len);
            if (events->len > 0) {
               Udev_Event_Result * first_event_result = g_ptr_array_index(events, 0);
               // Collect all fields into a printable array and send to syslog
               GPtrArray* collector = udev_event_detail_to_collector(first_event_result->detail, NULL);

               // Search subdirectories of syspath for a matching connector_id
               if (first_event_result->detail->syspath && first_event_result->detail->sysname && first_event_result->detail->prop_connector) {
                  char *cache_key = create_connector_cache_key(first_event_result->detail->syspath, first_event_result->detail->sysname, first_event_result->detail->prop_connector);
                  connector_path = g_hash_table_lookup(s_connector_path_cache, cache_key);

                  if (connector_path) {
                     g_ptr_array_add(collector, g_strdup_printf("   found_connector_path (cached): %s", connector_path));
                     g_free(cache_key);
                  } else {
                     GDir *dir = g_dir_open(first_event_result->detail->syspath, 0, NULL);
                     bool found = false;
                     if (dir) {
                        const char *name;
                        while ((name = g_dir_read_name(dir)) != NULL) {
                           if (str_starts_with(name, first_event_result->detail->sysname)) {
                              char *full_subdir = g_build_filename(first_event_result->detail->syspath, name, NULL);
                              char *cid = read_sysfs_attr(full_subdir, "connector_id", false);
                              if (cid) {
                                 char *trimmed_cid = g_strstrip(cid); // This might modify `cid` in place.
                                 if (streq(trimmed_cid, first_event_result->detail->prop_connector)) {
                                    g_ptr_array_add(collector, g_strdup_printf("   found_connector_path: %s", full_subdir));
                                    g_hash_table_insert(s_connector_path_cache, cache_key, g_strdup(full_subdir));
                                    connector_path = g_hash_table_lookup(s_connector_path_cache, cache_key);
                                    free(cid);
                                    g_free(full_subdir);
                                    found = true;
                                    break;
                                 }
                                 free(cid);
                              }
                              g_free(full_subdir);
                           }
                        }
                        g_dir_close(dir);
                     }
                     if (!found) {
                        g_free(cache_key);
                     }
                  }

                 
               }

               g_ptr_array_to_syslog(LOG_NOTICE, collector, /*ornament*/ true, "First Udev Event");
               g_ptr_array_free(collector, true);
            }
            // Potential optimization: inspect events to decide if a full_scan is needed
            
            g_ptr_array_free(events, true);

            // Debounce delay to let sysfs/drivers settle after the burst of events
            SLEEP_MILLIS_SIMPLE(100);

             if (connector_path) {
                     char *status = read_sysfs_status(connector_path);
                     char *dpms = read_sysfs_dpms(connector_path);
                     SYSLOG2(DDCA_SYSLOG_NOTICE, "   sysfs status: %s", status ? status : "unknown");
                     SYSLOG2(DDCA_SYSLOG_NOTICE, "   sysfs dpms:   %s", dpms ? dpms : "unknown");
                     g_free(status);
                     g_free(dpms);
            }
            
         }
         if (!event_occurred && !dw_has_any_transitional_bus_machines())
            continue;
      }

#ifdef USE_X11
      else
      if (wdd->watch_mode == Watch_Mode_Xevent) {
         if (terminate_using_x11_event) {
            bool event_found = dw_next_X11_event_of_interest(wdd->evdata);
            // either display changed or terminate signaled
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "event_found=%s", sbool(event_found));
            if (!event_found) {
               terminate_watch_thread = true;
               continue;
            }
            SLEEP_MILLIS_SIMPLE(100);
         }

         else {
            bool event_found = dw_detect_xevent_screen_change(wdd->evdata,  wdd->watch_loop_millisec);
            if (event_found) {
               DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Screen change event occurred");
               SLEEP_MILLIS_SIMPLE(100);
            }
            else
               continue;
         }
      }
#endif

      invoke_process_screen_change_event(full_scan);

   } // while()

   if (wdd->watch_mode == Watch_Mode_Udev) {
      dw_udev_teardown();
   }

   // n. slept == 0 if no sleep was performed
   DBGTRC_DONE(debug, TRACE_GROUP,
         "Terminating thread.  Final polling sleep was %d millisec.", slept_millisec);
   
   // Note: wdd is managed by dw_main.c to avoid dangling pointers in global_wdd.
   // The watch loop cleanup here should focus on thread-local resources.
   
   if (deferred_events)
      g_array_free(deferred_events, true);
#ifdef WATCH_DPMS
   if (watch_dpms)
      g_ptr_array_free(sleepy_connectors, true);
#endif
   free_current_traced_function_stack();
   g_thread_exit(0);
   assert(false);    // avoid clang warning re wdd use after free
   return NULL;    // satisfy compiler check that value returned
}

/** Initializes RTTI for the polling-related functions.
 */
void init_dw_poll() {
   RTTI_ADD_FUNC(dw_watch_display_connections);
   RTTI_ADD_FUNC(invoke_process_screen_change_event);
   RTTI_ADD_FUNC(process_screen_change_event);
}
