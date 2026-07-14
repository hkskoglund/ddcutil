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
#include <glib.h>
#include <gio/gio.h>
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

/** Function to create and start the udev monitor. 
 *  Initializes the udev library context and mutex if not already set. */
void dw_udev_setup_monitor(void) {
   bool debug = false;
   if (!udev) {
      udev = udev_new();
      if (!udev) {
         SYSLOG2(DDCA_SYSLOG_ERROR, "udev: Failed to initialize udev library");
         return;
      }
      DBGTRC_STARTING(debug, TRACE_GROUP, "Initial udev context setup");
   }

   g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&udev_monitor_mutex);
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
}

/** Function to stop the udev monitor and release the library context. */
void dw_udev_stop_monitor(bool wait) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "wait=%s", sbool(wait));

   // During non-blocking shutdown (wait=false), we avoid destroying the monitor
   // or context to prevent use-after-free crashes in the watch thread, 
   // which may still be polling or receiving devices.
   if (wait) {
      {
         g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&udev_monitor_mutex);
         if (mon) {
            udev_monitor_unref(mon);
            mon = NULL;
            monitor_fd = -1;
            SYSLOG2(DDCA_SYSLOG_NOTICE, "udev: Monitor stopped");
         }
      }
      if (udev) {
         udev_unref(udev);
         udev = NULL;
      }
   }
   else {
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Shutdown mode: skipping resource destruction");
   }
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}

static void free_udev_event_result(Udev_Event_Result * res) {
   if (res) {
      free_udev_event_detail(res->detail);
      free(res);
   }
}

static void log_excluded_udev_event_details(const Udev_Event_Detail * detail, bool debug, const char * reason_msg) {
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
static bool exclude_event(DW_Context *ctx, const Udev_Event_Detail * detail, bool debug) {
   const char* exclusion_reason = NULL;

   // Ignore udev events if the system is preparing for sleep.
   if (ctx->is_sleeping) {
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
GPtrArray * dw_udev_watch(DW_Context *ctx, int watch_loop_millisec) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "watch_loop_millisec=%d", watch_loop_millisec);

   GPtrArray * events = NULL;

   while (!events && !g_cancellable_is_cancelled(ctx->watch_cancellable)) {
      GPollFD fds[2] = {0};
      int nfds = 0;
      int monitor_idx = -1;

      {
         g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&udev_monitor_mutex);
         if (mon) {
            fds[nfds].fd = monitor_fd;
            fds[nfds].events = G_IO_IN;
            monitor_idx = nfds++;
         }
      }

      if (ctx->watch_cancellable && g_cancellable_make_pollfd(ctx->watch_cancellable, &fds[nfds])) {
         nfds++;
      }

      if (nfds == 0) {
         SLEEP_MILLIS_SIMPLE(watch_loop_millisec);
         break;
      }

      int rc = g_poll(fds, nfds, watch_loop_millisec);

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
            DBGTRC_NOPREFIX(true, DDCA_TRC_NONE, "g_poll() failed, errno=%d", errno);
            SYSLOG2(DDCA_SYSLOG_ERROR,  "g_poll() failed, errno=%d", errno);
            break; // LCOV_EXCL_STOP
         }
         // If EINTR, loop continues and checks cancellation
      }
      else if (rc > 0) {
         if (monitor_idx != -1 && (fds[monitor_idx].revents & G_IO_IN)) {
            struct udev_device *dev;
            int received_ct = 0;

            g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&udev_monitor_mutex);
            if (mon) {
               while ((dev = udev_monitor_receive_device(mon)) != NULL) {
               received_ct++;

               Udev_Event_Detail * detail = collect_udev_event_detail(dev);
               int busno = -1;
               if (!exclude_event(ctx, detail, debug)) {
                  DBGTRC(debug, DDCA_TRC_NONE, "Udev event detected");
                  SYSLOG2(DDCA_SYSLOG_NOTICE, "Udev event detected");

                 Udev_Event_Result * res = calloc(1, sizeof(Udev_Event_Result));
                 if (!res) {
                    free_udev_event_detail(detail);
                    udev_device_unref(dev);
                    break;
                 }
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
                     }
                     if (businfo) {
                        connector_msg = g_strdup_printf(
                            "prop_connector = %d -> /dev/i2c-%d",
                              ival, businfo->busno);
                     } else {
                        connector_msg = g_strdup_printf(
                              "Could not find I2C_Bus_Info for connector id: %s",
                              detail->prop_connector);
                     }
                  } else if (detail->prop_subsystem && streq(detail->prop_subsystem, "i2c-dev")) {
                     if (detail->sysname && strncmp(detail->sysname, "i2c-", 4) == 0) {
                        busno = atoi(detail->sysname + 4);
                        connector_msg = g_strdup_printf("i2c-dev event detected for /dev/i2c-%d", busno);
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
               DBGTRC(true, DDCA_TRC_NONE, "Spurious udev wake-up: G_IO_IN signaled but no device received (errno=%d)", errno);
               SYSLOG2(DDCA_SYSLOG_ERROR,  "Spurious udev wake-up: G_IO_IN signaled but no device received (errno=%d)", errno);
            }
         }
         else if (monitor_idx != -1 && (fds[monitor_idx].revents & (G_IO_ERR | G_IO_HUP | G_IO_NVAL))) {
               if (ctx->is_sleeping) {
                  DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Udev monitor FD error (0x%04x) during sleep preparation. Ignoring.", fds[monitor_idx].revents);
                  goto bye;
               }
               DBGTRC(true, DDCA_TRC_NONE, "Udev monitor FD error: 0x%04x. Terminating watch.", fds[monitor_idx].revents);
               SYSLOG2(DDCA_SYSLOG_ERROR, "Udev monitor FD error: 0x%04x. Terminating watch.", fds[monitor_idx].revents);
               if (ctx->watch_cancellable) {
                   g_cancellable_cancel(ctx->watch_cancellable);
               }
               break;
         }
      }
   }
   }

bye:
   DBGTRC_DONE(debug, TRACE_GROUP, "Returning %p", (void*)events);
   return events;
}


void init_dw_udev2(void) {
   g_mutex_init(&udev_monitor_mutex);
   RTTI_ADD_FUNC(dw_udev_watch);
   RTTI_ADD_FUNC(dw_udev_setup_monitor);
   RTTI_ADD_FUNC(dw_udev_stop_monitor);
}
