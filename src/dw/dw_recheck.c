/** @file dw_recheck.c
 *
 *  Process the queue of display references added in
 *  the main loop for which DDC communication was not
 *  immediately detected as enabled.
 */

// Copyright (C) 2025-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include <glib-2.0/glib.h>
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>

#include "public/ddcutil_types.h"

#include "util/timestamp.h"
#include "util/traced_function_stack.h"

#include "base/core.h"
#include "base/displays.h"
#include "base/rtti.h"
#include "base/sleep.h"

#include "ddc/ddc_displays.h"
#include "ddc/ddc_initial_checks.h"

#include "dw_common.h"
#include "dw_dref.h"
#include "dw_status_events.h"
#include "dw_poll.h"   //  or process_event_mutex, todo: move

#include "dw_recheck.h"

static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;


#ifdef UNUSED
static int simple_ipow(int base, int exponent) {
   assert(exponent >= 0);
   int result = 1;
   for (int i = 0; i < exponent; i++) {
      result = result * base;
   }
   return result;
}
#endif


static void emit_recheck_debug_msg(
      bool debug,
      DDCA_Syslog_Level syslog_level,
      const char * format, ...)
{
   va_list args;
   va_start(args, format);
   char buffer[200];
   vsnprintf(buffer, 200, format, args);
   va_end(args);

   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "%s", buffer);
   SYSLOG2(syslog_level, "%s", buffer);
}

void dw_free_recheck_queue_entry(Recheck_Queue_Entry * entry) {
    if (entry) {
      assert(memcmp(entry->marker, RECHECK_QUEUE_ENTRY_MARKER, 4) == 0);
      entry->marker[3] = 'x';
      free(entry);
   }
}


GAsyncQueue *  recheck_queue = NULL;
// GMutex *  recheck_queue_mutex = NULL;


static GAsyncQueue *
init_recheck_queue() {
   recheck_queue = g_async_queue_new();
   return recheck_queue;
}


/** Adds a display reference to the recheck queue
 *
 *  @param dref display reference
 */
void dw_put_recheck_queue(Display_Ref* dref) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_CONN, "dref=%s", dref_reprx_t(dref));

   Recheck_Queue_Entry * entry = calloc(1, sizeof(Recheck_Queue_Entry));
   if (!entry) {
      SYSLOG2(DDCA_SYSLOG_ERROR, "Failed to allocate recheck queue entry for dref=%s", dref_reprx_t(dref));
      return;
   }

   memcpy(entry->marker, RECHECK_QUEUE_ENTRY_MARKER, 4);
   entry->busno = dref->io_path.path.i2c_busno;
   const char * connector_name = dref->drm_connector ? dref->drm_connector : "(null)";
   g_strlcpy(entry->drm_connector_name, connector_name, sizeof(entry->drm_connector_name));
   entry->initial_ts_nanos = cur_monotonic_nanosec();

   // g_mutex_lock(recheck_queue_mutex);
   g_async_queue_push(recheck_queue, entry);
   // g_mutex_unlock(recheck_queue_mutex);

   DBGTRC_DONE(debug, DDCA_TRC_CONN, "");
}


#ifdef NO
typedef struct {
   GArray *    deferred_event_queue;
   GMutex *    deferred_event_queue_mutex;
} Recheck_Displays_Data;
#endif

STATIC Error_Info *
dw_recheck_dref(Display_Ref * dref) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "dref=%s", dref_reprx_t(dref));
   Error_Info * err = NULL;

   DDCA_Status ddcrc = dref_lock(dref);
   if (ddcrc != 0) {
      err = ERRINFO_NEW(ddcrc, "dref_lock() failed for %s", dref_reprx_t(dref));
      SYSLOG2(DDCA_SYSLOG_ERROR, "dref_lock() failed for %s", dref_reprx_t(dref));
   }
   else {
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Obtained lock on %s:", dref_reprx_t(dref));
      dref->flags &= ~(DREF_DDC_COMMUNICATION_WORKING | DREF_DDC_COMMUNICATION_CHECKED | DREF_DDC_BUSY);
      err = ddc_initial_checks_by_dref(dref, false);
      dref_unlock(dref);
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Released lock on %s:", dref_reprx_t(dref));
   }

   DBGTRC_RET_ERRINFO(debug, DDCA_TRC_NONE, err, "");
   return err;
}


/** Function that executes in the recheck thread to check if DDC
 *  communication has become enabled for newly added display refs for which
 *  DDC communication was not initially detected as working.
 *
 *  @param   data  pointer to a #Recheck_Displays_Data struct
 *
 *  Items needing retry are put back on the queue. Checks are rate-limited by a 
 *  fixed sleep interval. The thread terminates when the watch thread stops.
 */
gpointer dw_recheck_displays_func(gpointer data) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "data=%p", data);
   Recheck_Displays_Data*  rdd = (Recheck_Displays_Data *) data;

   const int sleep_interval_millis = 1000;
   const int max_sleep_time_millis = 5000;

   while (!terminate_watch_thread) {
      // Use the recheck interval as a timeout when waiting for work. 
      // This ensures responsiveness while allowing periodic termination checks.
      Recheck_Queue_Entry* rqe = g_async_queue_timeout_pop(recheck_queue, MILLIS2MICROS(sleep_interval_millis));
      if (rqe) assert(memcmp(rqe->marker, RECHECK_QUEUE_ENTRY_MARKER, 4) == 0);

      if (!rqe || terminate_watch_thread) {
         if (terminate_watch_thread) {
            DBGTRC_NOPREFIX(debug, TRACE_GROUP, "terminating recheck thread execution");
         }
         continue;
      }

      uint64_t cur_time_nanos = cur_monotonic_nanosec();

      // check if max recheck time has elapsed
      // This check is done before acquiring master_dw_mutex to avoid holding the lock unnecessarily.
      // The dref lookup will happen after the lock is acquired.
      if (cur_time_nanos > rqe->initial_ts_nanos + MILLIS2NANOS(max_sleep_time_millis)) {
         emit_recheck_debug_msg(debug, DDCA_SYSLOG_NOTICE,
               "ddc did not become enabled for bus %d (%s) after %d milliseconds",
                rqe->busno, rqe->drm_connector_name, max_sleep_time_millis);

         // Acquire master_dw_mutex to safely access global display state
         g_mutex_lock(&master_dw_mutex);
         Display_Ref * dref = GET_DREF_BY_BUSNO(rqe->busno, /*ignore_invalid=*/false);
         if (dref && !dref->disconnected) {
            // Notify client of connection, now that rechecking is finished
            // Only emit if the display is still connected and valid
            g_mutex_lock(&process_event_mutex);
            dw_emit_or_queue_display_status_event(
                     DDCA_EVENT_DISPLAY_CONNECTED,
                     dref->drm_connector,
                     dref,
                     dref->io_path,
                     NULL);
            g_mutex_unlock(&process_event_mutex);
         }
         dw_free_recheck_queue_entry(rqe);
         g_mutex_unlock(&master_dw_mutex);
         continue;
      }

      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Locking master_dw_mutex, thread_id = %d", TID());
      g_mutex_lock(&master_dw_mutex);

      bool retry = false;
      Display_Ref * dref = GET_DREF_BY_BUSNO(rqe->busno, /*ignore_invalid=*/false);

      // If the Display_Ref is no longer found or is disconnected, it means
      // dw_redetect_displays() has run and removed it, or it was explicitly disconnected.
      // In this case, we discard the recheck entry.
      // Validate that the DREF still matches the connector name we started with
      if (!dref || dref->disconnected || !streq(dref->drm_connector, rqe->drm_connector_name)) {
         emit_recheck_debug_msg(debug, DDCA_SYSLOG_NOTICE,
               "Discarding recheck for bus %d (%s): Display_Ref no longer valid or disconnected.",
               rqe->busno, rqe->drm_connector_name);
         dw_free_recheck_queue_entry(rqe);
         g_mutex_unlock(&master_dw_mutex);
         continue;
      }

      bool free_rqe = true;
      // DBGMSG("   rechecking %s", dref_repr_t(dref));
      Error_Info * err = dw_recheck_dref(dref);    // <===
      DBGTRC_NOPREFIX(false, DDCA_TRC_NONE, "after dw_recheck_dref(), dref->flags=%s",
            interpret_dref_flags_t(dref->flags));
      // dbgrpt_display_ref(dref,false,2);
      if (!err && (dref->flags & DREF_DDC_COMMUNICATION_WORKING)) {
         emit_recheck_debug_msg(debug, DDCA_SYSLOG_NOTICE,
             "ddc became enabled for bus %d (%s) after %ld milliseconds",
              rqe->busno, rqe->drm_connector_name, NANOS2MILLIS(cur_monotonic_nanosec() - rqe->initial_ts_nanos));
         
         // Note: dref->flags DREF_DDC_COMMUNICATION_WORKING is already set by ddc_initial_checks_by_dref
         // called inside dw_recheck_dref(). 
         dref->dispno = ++dispno_max;
         
         DBGTRC_NOPREFIX(false, DDCA_TRC_NONE, "locking process_event_mutex");
         g_mutex_lock(&process_event_mutex);
         dw_emit_or_queue_display_status_event(
                  DDCA_EVENT_DISPLAY_CONNECTED,
                  dref->drm_connector,
                  dref,
                  dref->io_path,
                  NULL);
         dw_emit_or_queue_display_status_event(
               DDCA_EVENT_DDC_ENABLED,
               dref->drm_connector,
               dref,
               dref->io_path,
               NULL);
         g_mutex_unlock(&process_event_mutex);
         DBGTRC_NOPREFIX(false, DDCA_TRC_NONE, "unlocked process_event_mutex");
      }
      else if (!err) {
         // Initial checks completed, but DDC is not working (e.g. laptop display). 
         // Stop rechecking.
         emit_recheck_debug_msg(debug, DDCA_SYSLOG_NOTICE,
             "ddc check completed for bus %d (%s), but communication not working (e.g. laptop). Stopping recheck.",
              rqe->busno, rqe->drm_connector_name);
         // Notify client of connection, now that rechecking is finished
         g_mutex_lock(&process_event_mutex);
         dw_emit_or_queue_display_status_event(
                  DDCA_EVENT_DISPLAY_CONNECTED,
                  dref->drm_connector,
                  dref,
                  dref->io_path,
                  NULL);
         g_mutex_unlock(&process_event_mutex);
      }
      else {
         if (err->status_code == DDCRC_DISCONNECTED) {
            emit_recheck_debug_msg(debug, DDCA_SYSLOG_NOTICE,
                "Display bus %d (%s) no longer detected after %"PRIu64" milliseconds",
                rqe->busno, rqe->drm_connector_name,
                NANOS2MILLIS(cur_time_nanos - rqe->initial_ts_nanos));

            I2C_Bus_Info * businfo = i2c_find_bus_info_by_busno(rqe->busno);
            Display_Ref * removed_dref = dw_remove_display_by_businfo(businfo);
            if (removed_dref) {
               dw_emit_or_queue_display_status_event(
                     DDCA_EVENT_DISPLAY_DISCONNECTED,
                     removed_dref->drm_connector,
                     removed_dref,
                     removed_dref->io_path,
                     NULL);
            }
         }
         else {
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
                   "ddc still not enabled for bus %d (%s) after %d milliseconds, retrying ...",
                   rqe->busno, rqe->drm_connector_name, sleep_interval_millis);
            retry = true;
         }
         ERRINFO_FREE_WITH_REPORT(err, IS_DBGTRC(debug, DDCA_TRC_NONE) ||  is_report_ddc_errors_enabled() );
      }

      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Unlocking master_dw_mutex, thread_id = %d", TID());
      g_mutex_unlock(&master_dw_mutex);

      if (retry) {
         // Rate limit retries by sleeping before putting back on the queue.
         // Must be done outside master_dw_mutex to avoid blocking the watch thread.
         SLEEP_MILLIS_WITH_SYSLOG(sleep_interval_millis, "Wait before retry");
         g_async_queue_push(recheck_queue, rqe);
         free_rqe = false;
      }

      if (free_rqe) {
         dw_free_recheck_queue_entry(rqe);
      }
   }

   if (terminate_watch_thread) {
      char * s = "recheck thread terminating because watch thread terminated";
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "%s", s);
      SYSLOG2(DDCA_SYSLOG_NOTICE, "%s", s);

      // free what's left on the queue
      Recheck_Queue_Entry * rqe_to_flush;
      while ((rqe_to_flush = g_async_queue_try_pop(recheck_queue)) != NULL) {
         emit_recheck_debug_msg(debug, DDCA_SYSLOG_NOTICE,
               "Flushing recheck queue entry for bus %d (%s) during termination",
                  rqe_to_flush->busno, rqe_to_flush->drm_connector_name);
         dw_free_recheck_queue_entry(rqe_to_flush);
      }
   }

   dw_free_recheck_displays_data(rdd);
   DBGTRC_DONE(debug, TRACE_GROUP, "terminating recheck thread");
   free_current_traced_function_stack();
   g_thread_exit(NULL);
   return NULL;     // no effect, but avoids compiler error
}


void init_dw_recheck() {
   RTTI_ADD_FUNC(dw_recheck_dref);
   RTTI_ADD_FUNC(dw_recheck_displays_func);
   init_recheck_queue();
}
