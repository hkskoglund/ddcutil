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

_Atomic bool is_system_preparing_for_sleep = false;

static struct udev* udev = NULL;
static struct udev_monitor *mon = NULL;
static int monitor_fd= 0;
static GMutex udev_monitor_mutex;

/** Internal function to create and start the udev monitor. */
static void dw_udev_monitor_setup_internal() {
   g_mutex_lock(&udev_monitor_mutex);
   if (!mon) {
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
   g_mutex_unlock(&udev_monitor_mutex);
}

/** Internal function to stop and destroy the udev monitor. */
static void dw_udev_monitor_teardown_internal() {
   g_mutex_lock(&udev_monitor_mutex);
   if (mon) {
      udev_monitor_unref(mon);
      mon = NULL;
      monitor_fd = 0;
      SYSLOG2(DDCA_SYSLOG_NOTICE, "udev: Monitor stopped");
   }
   g_mutex_unlock(&udev_monitor_mutex);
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
    } else {
        // PC is resuming. Re-establish the udev monitor. 
        // This provides a clean socket with no stale events.
        dw_udev_monitor_setup_internal();
        is_system_preparing_for_sleep = false;
    }
    SYSLOG2(DDCA_SYSLOG_NOTICE, "udev: System is %s for sleep. is_system_preparing_for_sleep = %s",
            preparing ? "preparing" : "resuming", sbool(is_system_preparing_for_sleep));
}


void dw_udev_setup() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   udev = udev_new();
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
   udev_unref(udev);
   DBGTRC_EXECUTED(debug, TRACE_GROUP, "");
}


static void log_excluded_udev_event_details(Udev_Event_Detail * detail, bool debug, const char* reason_msg) {
    if (debug || report_udev_events) {
        DBGTRC(debug, TRACE_GROUP, "Excluded udev event details (%s):", reason_msg);
        dbgrpt_udev_event_basic_detail(detail, 1);
    }
    GPtrArray* collector = udev_event_detail_to_collector(detail, NULL);
    g_ptr_array_to_syslog(LOG_DEBUG, collector, /*ornament*/ true, /*tag*/ "Excluded Udev Event");
    g_ptr_array_free(collector, true);
}

bool exclude_event(Udev_Event_Detail * detail, bool debug) {
   bool exclude = false;
   const char* exclusion_reason = NULL;

   // Ignore udev events if the system is preparing for sleep.
   if (is_system_preparing_for_sleep) {
      exclusion_reason = "System preparing for sleep";
      SYSLOG2(DDCA_SYSLOG_NOTICE, "Ignoring udev event: %s.", exclusion_reason);
      log_excluded_udev_event_details(detail, debug, exclusion_reason);
      return true;
   }
/*
   // Exclude udev events during the post-resume window to avoid processing
   // transient hardware states as the GPU and monitors wake up.
   char* dynamic_exclusion_reason = NULL; // For dynamically allocated reason strings
   uint64_t elapsed_since_resume_ns = ldbus_elapsed_since_resume_from_sleep_ns();
   if (elapsed_since_resume_ns != UINT64_MAX) { // Only calculate if a resume has occurred
       uint64_t elapsed_since_resume_ms = NANOS2MILLIS(elapsed_since_resume_ns);
       if (elapsed_since_resume_ms < post_resume_delay_millisec) {
           dynamic_exclusion_reason = g_strdup_printf("During resume window (%" PRIu64 " ms elapsed)", elapsed_since_resume_ms);
           exclusion_reason = dynamic_exclusion_reason;
           SYSLOG2(DDCA_SYSLOG_NOTICE, "Ignoring udev event: %s.", exclusion_reason);
           log_excluded_udev_event_details(detail, debug, exclusion_reason);
           g_free(dynamic_exclusion_reason); // Free the dynamically allocated string
           return true;
       }
   }

   // Ignore events that do not specify a connector
   if (detail->prop_connector == NULL) {
      exclusion_reason = "No connector property";
      return true;
   }
      */

#ifdef NO
   // excludes drm change events
   if (str_starts_with(detail->prop_devname, "/dev/dri"))
      exclude = true;
   if (streq(detail->prop_major, "226"))   // same as above
      exclude = true;
#endif


   if (exclude) {
       // If exclusion_reason is still NULL, it means one of the #ifdef NO blocks
       // was hit and set `exclude = true` without setting a specific reason.
       // Provide a generic reason in that case.
       if (exclusion_reason == NULL) {
           exclusion_reason = "Generic exclusion rule";
       }
       SYSLOG2(DDCA_SYSLOG_NOTICE, "Ignoring udev event: %s.", exclusion_reason);
       log_excluded_udev_event_details(detail, debug, exclusion_reason);
   }
   return exclude;
}



/** Poll udev to watch for display connection/disconnection
 *
 *  @param  watch_loop_millisec
 *  @retval true   returning because watching terminated
 *  @retval false  display change detected
 */
bool dw_udev_watch(int watch_loop_millisec) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "watch_loop_millisec=%d", watch_loop_millisec);
   int poll_timeout_millisec = watch_loop_millisec;
   if (IS_DBGTRC(debug, DDCA_TRC_NONE)) {
      poll_timeout_millisec = 5000;
      DBGTRC(true, DDCA_TRC_NONE, "resetting poll_timeout_millisec to %d for testing", poll_timeout_millisec);
   }

   bool found = false;
   int pollctr = 0;
   while(!found && !terminate_watch_thread) {
      g_mutex_lock(&udev_monitor_mutex);
      if (!mon) {
         g_mutex_unlock(&udev_monitor_mutex);
         // PC is likely suspended. Just wait for the loop interval.
         SLEEP_MILLIS_SIMPLE(watch_loop_millisec);
         return false;
      }

      struct pollfd fds;
      fds.fd = monitor_fd;
      fds.events = POLLIN;
      g_mutex_unlock(&udev_monitor_mutex);

      int j = ++pollctr%10;
      // DBGF(true, "pollctr=%d, j=%d", pollctr, j);
      if (j == 1)
         DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Calling poll()...(%d)", pollctr);

      struct timespec timeout_ts = {
         .tv_sec = poll_timeout_millisec / 1000,
         .tv_nsec = (poll_timeout_millisec % 1000) * 1000000L
      };
      int rc = ppoll(&fds, 1, &timeout_ts, NULL);

      if (rc == 0) {
         // DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "poll() timed out");
         break;
      }
      else if (rc < 0) {
         if (errno != EINTR) {
            if (errno == EBADF) {
               // Socket was likely closed by teardown during sleep preparation.
               break;
            }
            DBGTRC_NOPREFIX(true, DDCA_TRC_NONE, "ppoll() failed, errno=%d", errno);
            SYSLOG2(DDCA_SYSLOG_ERROR,  "ppoll() failed, errno=%d", errno);
            break;
         }
         // If EINTR, loop continues and checks terminate_watch_thread
      }
      else {
         if (fds.revents&POLLIN) {
            struct udev_device *dev = NULL;
            g_mutex_lock(&udev_monitor_mutex);
            dev = udev_monitor_receive_device(mon);
            g_mutex_unlock(&udev_monitor_mutex);

            if (dev) {
               Udev_Event_Detail * detail = collect_udev_event_detail(dev);
               if (!exclude_event(detail, debug)) {
                  DBGTRC(debug, DDCA_TRC_NONE, "Udev event detected");
                  SYSLOG2(DDCA_SYSLOG_NOTICE, "Udev event detected");
                  found = true;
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
                  GPtrArray* collector = udev_event_detail_to_collector(detail, NULL);  // allocates collector
                  if (connector_msg) {
                     g_ptr_array_add(collector, strdup(connector_msg));
                     free(connector_msg);
                  }
                  g_ptr_array_to_syslog(LOG_DEBUG, collector, /*ornament*/ true, /*tag*/ NULL);
                  g_ptr_array_free(collector, true);
               }
               free_udev_event_detail(detail);
               udev_device_unref(dev);
            }
            else {
               DBGTRC(true, DDCA_TRC_NONE, "udev_monitor_receive_device() failed");
               SYSLOG2(DDCA_SYSLOG_ERROR,  "udev_monitor_receive_device() failed");
            }
         }
         else {
            if (fds.revents & (POLLERR | POLLHUP | POLLNVAL)) {
               if (is_system_preparing_for_sleep) {
                  DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Udev monitor FD error (0x%04x) during sleep preparation. Ignoring.", fds.revents);
                  return false;
               }
               DBGTRC(true, DDCA_TRC_NONE, "Udev monitor FD error: 0x%04x. Terminating watch.", fds.revents);
               SYSLOG2(DDCA_SYSLOG_ERROR, "Udev monitor FD error: 0x%04x. Terminating watch.", fds.revents);
               terminate_watch_thread = true;
               break;
            }
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Not for us. fds.revents=0x%04x", fds.revents);
         }
      }
   }

   DBGTRC_RET_BOOL(debug, TRACE_GROUP, found, "");
   return found;
}


void init_dw_udev2() {
   RTTI_ADD_FUNC(dw_udev_setup);
   RTTI_ADD_FUNC(dw_udev_teardown);
   RTTI_ADD_FUNC(dw_udev_watch);
}
