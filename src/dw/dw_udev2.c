/** @file dw_udev2.c
 *
 *  Watch for monitor addition and removal using UDEV
 */

// Copyright (C) 2021-2025 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"
#include "public/ddcutil_types.h"

/** \cond */
#include <assert.h>
#include <errno.h>
#include <glib-2.0/glib.h>
#include <fcntl.h>
#include <libudev.h>
#include <poll.h>
#include <stdatomic.h>
#include <signal.h>
#include <time.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "util/coredefs.h"
#include "util/debug_util.h"
#include "util/report_util.h"
#include "util/string_util.h"
#include "util/timestamp.h"  // For NANOS2MILLIS
#include "util/udev_util.h"
#include "util/dbus_util.h"   // For ldbus_elapsed_since_resume_from_sleep_ns

#include "base/core.h"
#include "base/sleep.h" 
#include "base/rtti.h"
/** \endcond */

#include "dw_common.h"

#include "dw/dw_udev2.h"

#include "dw_poll.h" // For post_resume_delay_millisec
// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

// globals
bool    report_udev_events = false;

static struct udev* udev = NULL;
static struct udev_monitor *mon = NULL;
static int monitor_fd = -1;
static GMutex udev_monitor_mutex;
static _Atomic bool resume_scan_needed = false;

// Post-resume scan deferral tracking: avoids scanning while other processes
// (e.g., PowerDevil) are accessing displays during system resume
static _Atomic uint64_t last_resume_scan_deferral_ms = 0;
static _Atomic int resume_scan_deferral_count = 0;
#define MAX_RESUME_SCAN_DEFERRALS 3
#define RESUME_SCAN_DEFERRAL_WINDOW_MS 2000  // Additional delay between deferrals

/** Internal function to create and start the udev monitor. */
static void dw_udev_monitor_setup_internal() {
   g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&udev_monitor_mutex);
   if (!mon) {
      if (!udev) {
         SYSLOG2(DDCA_SYSLOG_ERROR, "udev: Context is NULL, cannot setup monitor");
         return;
      }
      mon = udev_monitor_new_from_netlink(udev, "udev");
      if (mon) {
         udev_monitor_filter_add_match_subsystem_devtype(mon, "drm", NULL);
         udev_monitor_filter_add_match_subsystem_devtype(mon, "i2c-dev", NULL);
         udev_monitor_enable_receiving(mon);
         monitor_fd = udev_monitor_get_fd(mon);
         SYSLOG2(DDCA_SYSLOG_NOTICE, "udev: Monitor started (fd=%d)", monitor_fd);
      }
      else {
         SYSLOG2(DDCA_SYSLOG_ERROR, "udev: Failed to create udev monitor");
      }
   }
}

/** Internal function to stop and destroy the udev monitor. */
static void dw_udev_monitor_teardown_internal() {
   g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&udev_monitor_mutex);
   if (mon) {
      udev_monitor_unref(mon);
      mon = NULL;
      monitor_fd = -1;
      SYSLOG2(DDCA_SYSLOG_NOTICE, "udev: Monitor stopped");
   }
}

/** Callback function to update the is_system_preparing_for_sleep flag.
 *  Registered with the DBus sleep watch thread.
 */
static void udev_prepare_for_sleep_callback(bool preparing) {
    if (preparing) {
        is_system_preparing_for_sleep = true;
        // Stop the udev monitor. This ensures that no events generated 
        // during the hardware power-down phase are buffered.
        dw_udev_monitor_teardown_internal();
        // Reset the state machine to EMPTY. Avoids ghost events from hardware
        // vanishing during power-down.
        g_mutex_lock(&master_dw_mutex);
        dw_clear_bus_state_machine();
        g_mutex_unlock(&master_dw_mutex);
        resume_scan_needed = false;
        // Reset post-resume scan deferral tracking
        atomic_store(&last_resume_scan_deferral_ms, 0);
        atomic_store(&resume_scan_deferral_count, 0);
    } else {
        is_system_preparing_for_sleep = false;
        // PC is resuming. Delay re-establishing the udev monitor to avoid
        // processing false events during hardware stabilization.
        // Handled in dw_udev_watch().
        resume_scan_needed = true;
        // Reset deferral tracking for this resume cycle
        atomic_store(&last_resume_scan_deferral_ms, 0);
        atomic_store(&resume_scan_deferral_count, 0);
    }
    SYSLOG2(DDCA_SYSLOG_NOTICE, "udev: System is %s for sleep. is_system_preparing_for_sleep = %s",
            preparing ? "preparing" : "resuming", sbool(is_system_preparing_for_sleep));
}

void dw_udev_setup() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   udev = udev_new();
   if (!udev) {
      SYSLOG2(DDCA_SYSLOG_ERROR, "udev: Failed to initialize udev library");
      return;
   }
   g_mutex_init(&udev_monitor_mutex);
   dw_udev_monitor_setup_internal();

   ldbus_register_prepare_for_sleep_callback(udev_prepare_for_sleep_callback);
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}


void dw_udev_teardown() {
   bool debug = false;
   ldbus_unregister_prepare_for_sleep_callback(udev_prepare_for_sleep_callback);
   dw_udev_monitor_teardown_internal();
   g_mutex_clear(&udev_monitor_mutex);
   if (udev) {
      udev_unref(udev);
      udev = NULL;
   }
   DBGTRC_EXECUTED(debug, TRACE_GROUP, "");
}

/** Checks if the post-resume window is still busy, based on deferral tracking.
 *
 *  During system resume, external processes (e.g., PowerDevil) may be accessing
 *  displays. This function defers the full hardware scan if recent activity is detected.
 *  
 *  Deferral works by:
 *  1. Allowing up to MAX_RESUME_SCAN_DEFERRALS deferral attempts
 *  2. Requiring RESUME_SCAN_DEFERRAL_WINDOW_MS between deferrals
 *  3. Forcing the scan if max deferrals exceeded
 *
 *  @return true if scan should be deferred, false if it should proceed
 */
static bool should_defer_resume_scan() {
   uint64_t now_ns = cur_monotonic_nanosec();
   uint64_t now_ms = NANOS2MILLIS(now_ns);
   uint64_t last_deferral = atomic_load(&last_resume_scan_deferral_ms);
   int deferral_count = atomic_load(&resume_scan_deferral_count);

   // If we've deferred too many times, force the scan to proceed
   if (deferral_count >= MAX_RESUME_SCAN_DEFERRALS) {
      return false;
   }

   // If not enough time has passed since last deferral, defer again
   if (last_deferral > 0 && (now_ms - last_deferral) < RESUME_SCAN_DEFERRAL_WINDOW_MS) {
      atomic_store(&resume_scan_deferral_count, deferral_count + 1);
      SYSLOG2(DDCA_SYSLOG_DEBUG, 
              "udev: Deferring post-resume scan (attempt %d/%d) - external activity detected",
              deferral_count + 1, MAX_RESUME_SCAN_DEFERRALS);
      return true;
   }

   // Time window expired, attempt the scan
   return false;
}

/** Records that a resume scan was deferred.
 *
 *  Called when we decide to skip the resume scan due to ongoing activity.
 */
static void record_resume_scan_deferral() {
   uint64_t now_ns = cur_monotonic_nanosec();
   uint64_t now_ms = NANOS2MILLIS(now_ns);
   atomic_store(&last_resume_scan_deferral_ms, now_ms);
}

static void free_udev_event_result(Udev_Event_Result * res) {
   if (res) {
      free_udev_event_detail(res->detail);
      free(res);
   }
}

static void log_excluded_udev_event_details(Udev_Event_Detail * detail, bool debug, const char * reason_msg) {
    if (debug || report_udev_events) {
        DBGTRC(debug, TRACE_GROUP, "Excluded udev event details (%s):", reason_msg);
        dbgrpt_udev_event_basic_detail(detail, 1);
    }
    GPtrArray* collector = udev_event_detail_to_collector(detail, NULL);
    g_ptr_array_to_syslog(LOG_DEBUG, collector, /*ornament*/ true, /*tag*/ "Excluded Udev Event");
    g_ptr_array_free(collector, true);
}

/** Determines if a udev event should be ignored.
 * 
 *  @param  detail  Detailed udev event information
 *  @param  debug   Whether debug tracing is enabled
 *  @retval true    The event should be excluded (ignored)
 *  @retval false   The event should be processed
 */
static bool exclude_event(Udev_Event_Detail * detail, bool debug) {
   const char* exclusion_reason = NULL;

   // Ignore udev events if the system is preparing for sleep.
   if (is_system_preparing_for_sleep) {
      exclusion_reason = "System preparing for sleep";
       SYSLOG2(DDCA_SYSLOG_NOTICE, "Ignoring udev event: %s.", exclusion_reason);
       log_excluded_udev_event_details(detail, debug, exclusion_reason);
       return true;
   }
   
   return false;
}



/** Poll udev to watch for display connection/disconnection
 *
 *  @param  watch_loop_millisec
 *  @return GPtrArray of Udev_Event_Detail* if events detected, NULL on timeout/termination.
 *          The caller is responsible for freeing the array and its contents.
 */
GPtrArray * dw_udev_watch(int watch_loop_millisec) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "watch_loop_millisec=%d", watch_loop_millisec);
   int poll_timeout_millisec = watch_loop_millisec;

   GPtrArray * events = NULL;
   while (!events && !terminate_watch_thread) {
      if (!is_system_preparing_for_sleep) {
         uint64_t elapsed_ns = ldbus_elapsed_since_resume_from_sleep_ns();
         if (elapsed_ns != UINT64_MAX && NANOS2MILLIS(elapsed_ns) >= post_resume_delay_millisec) {
            dw_udev_monitor_setup_internal();
            if (resume_scan_needed) {
               // Check if external processes are still accessing displays.
               // Defer scan if activity is detected to avoid race conditions.
               if (should_defer_resume_scan()) {
                  record_resume_scan_deferral();
                  // Don't clear resume_scan_needed; will retry in next cycle
               }
               else {
                  resume_scan_needed = false;
                  atomic_store(&resume_scan_deferral_count, 0);  // Reset for next resume cycle
                  SYSLOG2(DDCA_SYSLOG_NOTICE, "udev: Delay over after resume. Triggering full hardware scan.");
                  g_mutex_lock(&master_dw_mutex);
                  dw_sync_bus_state_machine_with_current_displays();
                  g_mutex_unlock(&master_dw_mutex);
                  events = g_ptr_array_new_with_free_func((GDestroyNotify)free_udev_event_result);
                  break;
               }
            }
         }
      }

      struct pollfd monitor_poll_fd = { .fd = -1, .events = POLLIN };
      {
         g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&udev_monitor_mutex);
         if (mon) monitor_poll_fd.fd = monitor_fd;
      }

      if (monitor_poll_fd.fd == -1) {
         SLEEP_MILLIS_SIMPLE(watch_loop_millisec);
         break;
      }

      struct timespec timeout_ts = {
         .tv_sec = poll_timeout_millisec / 1000,
         .tv_nsec = (poll_timeout_millisec % 1000) * 1000000L
      };
      int rc = ppoll(&monitor_poll_fd, 1, &timeout_ts, NULL);

      if (rc == 0) {
         // DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "poll() timed out");
         break;
      }
      else if (rc < 0) {
         if (errno != EINTR) {
            if (errno == EBADF) { // LCOV_EXCL_START
               // Socket was likely closed by teardown during sleep preparation.
               break;
            }
            DBGTRC_NOPREFIX(true, DDCA_TRC_NONE, "ppoll() failed, errno=%d", errno);
            SYSLOG2(DDCA_SYSLOG_ERROR,  "ppoll() failed, errno=%d", errno);
            break; // LCOV_EXCL_STOP
         }
         // If EINTR, loop continues and checks terminate_watch_thread
      }
      else {
         if (monitor_poll_fd.revents & POLLIN) {
            struct udev_device *dev;
            int received_ct = 0;
            // Drain the udev event queue. ppoll() indicates data is available, 
            // but there may be multiple events buffered in the socket.
            while (true) {
               {
                  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&udev_monitor_mutex);
                  dev = mon ? udev_monitor_receive_device(mon) : NULL;
               }
               if (!dev)
                  break;
               received_ct++;

               Udev_Event_Detail * detail = collect_udev_event_detail(dev);
               int busno = -1;
               if (!exclude_event(detail, debug)) {
                  DBGTRC(debug, DDCA_TRC_NONE, "Udev event detected");
                  SYSLOG2(DDCA_SYSLOG_NOTICE, "Udev event detected");

                 Udev_Event_Result * res = calloc(1, sizeof(Udev_Event_Result));
                 res->detail = detail;

                  if (debug || report_udev_events) {
                     dbgrpt_udev_event_basic_detail(detail,1);
                  }

                  char * connector_msg = NULL;
                  if (detail->prop_connector) {
                     I2C_Bus_Info * businfo = NULL;
                     int ival = 0;
                     bool valid_int = str_to_int(detail->prop_connector, &ival, 10);
                     if (valid_int) {
                        businfo = i2c_find_businfo_by_drm_connector_id(ival);
                       if (businfo) busno = businfo->busno;
                        if (businfo) {
                           connector_msg = g_strdup_printf(
                               "prop_connector = %d -> /dev/i2c-%d",
                                 ival, businfo->busno);
                        }
                     }
                     if (!businfo) {
                        connector_msg = g_strdup_printf(
                              "Could not find I2C_Bus_Info for connector id: %s",
                              detail->prop_connector);
                     }
                  }

                 res->busno = busno;
                 if (!events) {
                    events = g_ptr_array_new_with_free_func((GDestroyNotify)free_udev_event_result);
                 }
                 g_ptr_array_add(events, res);

                  GPtrArray* collector = udev_event_detail_to_collector(detail, NULL);  // allocates collector
                  if (collector) {
                     if (connector_msg) {
                        g_ptr_array_add(collector, connector_msg);
                     }
                     g_ptr_array_to_syslog(LOG_DEBUG, collector, /*ornament*/ true, /*tag*/ NULL);
                     g_ptr_array_free(collector, true);
                  }
               } else {
                  free_udev_event_detail(detail);
               }
               udev_device_unref(dev);
            }
            if (received_ct == 0) {
               // This indicates a spurious wake-up or a race condition where the monitor was closed.
               DBGTRC(true, DDCA_TRC_NONE, "Spurious udev wake-up: POLLIN signaled but no device received (errno=%d)", errno);
               SYSLOG2(DDCA_SYSLOG_ERROR,  "Spurious udev wake-up: POLLIN signaled but no device received (errno=%d)", errno);
            }
         }
         else {
            if (monitor_poll_fd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
               if (is_system_preparing_for_sleep) {
                  DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Udev monitor FD error (0x%04x) during sleep preparation. Ignoring.", monitor_poll_fd.revents);
                  goto bye;
               }
               DBGTRC(true, DDCA_TRC_NONE, "Udev monitor FD error: 0x%04x. Terminating watch.", monitor_poll_fd.revents);
               SYSLOG2(DDCA_SYSLOG_ERROR, "Udev monitor FD error: 0x%04x. Terminating watch.", monitor_poll_fd.revents);
               terminate_watch_thread = true;
               break;
            }
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Not for us. monitor_poll_fd.revents=0x%04x", monitor_poll_fd.revents);
         }
      }
   }

bye:
   DBGTRC_DONE(debug, TRACE_GROUP, "Returning %p", (void*)events);
   return events;
}


void init_dw_udev2() {
   RTTI_ADD_FUNC(dw_udev_setup);
   RTTI_ADD_FUNC(dw_udev_teardown);
   RTTI_ADD_FUNC(dw_udev_watch);
}
