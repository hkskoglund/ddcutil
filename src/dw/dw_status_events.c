/** @file dw_status_events.c */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

#include <assert.h>
#include <glib.h>
#include <gio/gio.h>
#include <stddef.h>
#include <stdatomic.h>

#include "public/ddcutil_types.h"
#include "public/ddcutil_c_api.h"
#include "public/ddcutil_status_codes.h"

#include "util/debug_util.h"
#include "util/timestamp.h"
#include "util/traced_function_stack.h"

#include "base/core.h"
#include "base/dw_base.h"
#include "base/per_display_data.h"
#include "base/sleep.h"
#include "base/rtti.h"

#include "dw_common.h"
#include "sysfs/sysfs_sys_drm_connector.h"

#include "ddc/ddc_display_ref_reports.h"
#include "ddc/ddc_packet_io.h"

#include "dw_status_events.h"


// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

/** ABI compatibility check.
 * Ensures DDCA_Display_Status_Event size remains unchanged from version 2.1.4.
 */
typedef struct {
   uint64_t                timestamp_nanos;
   DDCA_Display_Event_Type event_type;
   DDCA_IO_Path            io_path;
   char                    connector_name[32];
   DDCA_Display_Ref        dref;
   void * unused[2];
} DDCA_Display_Status_Event_2_1_4;

static_assert(sizeof(DDCA_Display_Status_Event) ==
              sizeof(DDCA_Display_Status_Event_2_1_4), "ABI compatibility");

static_assert(
   offsetof(DDCA_Display_Status_Event, timestamp_nanos) ==
   offsetof(DDCA_Display_Status_Event_2_1_4, timestamp_nanos),
   "ABI offset mismatch");

/** Subsystem lifecycle states. */
typedef enum {
   STATUS_EVENTS_UNINITIALIZED,
   STATUS_EVENTS_RUNNING,
   STATUS_EVENTS_SHUTTING_DOWN,
   STATUS_EVENTS_STOPPED
} Status_Events_State;

//
// Thread that performs callbacks
//

static GThreadPool * callback_pool = NULL;
static GCond         callback_idle_cond;

/**
 * @brief Number of callback tasks currently in the thread pool queue or executing.
 * Access is synchronized via display_detection_callbacks_mutex.
 */
static gint          in_flight_callbacks = 0;

/**
 * @brief Number of status events dropped because the subsystem was inactive or shutting down.
 * Guarded by display_detection_callbacks_mutex.
 */
static _Atomic guint64 dropped_events = 0;

/** List of registered callback functions. */
static GPtrArray*    display_detection_callbacks = NULL;

/** Mutex protecting the callback list and thread pool state. */
static GMutex        display_detection_callbacks_mutex;

/**
 * @brief Current state of the status events subsystem.
 * Guarded by display_detection_callbacks_mutex.
 * Guards access to the thread pool and callback list.
 */
static Status_Events_State subsystem_state = STATUS_EVENTS_UNINITIALIZED;

/** Frees a callback queue entry and marks it as invalid.
 *  @param entry Pointer to the entry to free.
 */
void dw_free_callback_queue_entry(Callback_Queue_Entry * entry) {
   if (entry) {
      assert(memcmp(entry->marker, CALLBACK_QUEUE_ENTRY_MARKER, 4) == 0);
      entry->marker[3] = 'x';
      if (entry->dref) {
         dref_unref(entry->dref);
      }
      g_free(entry);
   }
}

/** Worker function for the callback thread pool.
 *  Executes a single callback for a status event. This decoupling ensures that
 *  slow user callbacks do not block the hardware monitoring state machine.
 *
 *  @param  data      The Callback_Queue_Entry task to process.
 *  @param  user_data Unused.
 */
static void dw_execute_callback_pool_func(gpointer data, gpointer user_data) {
   Callback_Queue_Entry * cqe = (Callback_Queue_Entry *)data;
   (void)user_data;

   if (traced_function_stack_enabled)
      push_traced_function(__func__);

   if (cqe) {
      assert(memcmp(cqe->marker, CALLBACK_QUEUE_ENTRY_MARKER, 4) == 0);

      if (cqe->func) {
         GThread * self = g_thread_self();
         record_active_callback_thread(&dw_ctx, self);

         SYSLOG2(DDCA_SYSLOG_NOTICE, "Invoking callback %p for event %s in thread "PRItid,
                 cqe->func, display_status_event_repr_t(cqe->event), TID());

         GPtrArray* stashed = traced_function_stack_enabled ? stash_current_traced_function_stack() : NULL;
         uint64_t start_ns = cur_monotonic_nanosec();
         cqe->func(cqe->event);
         uint64_t elapsed_ms = NANOS2MILLIS(cur_monotonic_nanosec() - start_ns);

         if (elapsed_ms > 2000) {
            SYSLOG2(DDCA_SYSLOG_WARNING, "Slow callback detected: %p took %" PRIu64 " ms for event %s. "
                    "Sequential event delivery is delayed.",
                    cqe->func, elapsed_ms, display_status_event_repr_t(cqe->event));
         }
         if (stashed) restore_current_traced_function_stack(stashed);

         SYSLOG2(DDCA_SYSLOG_NOTICE, "Callback function %p for event %s complete",
                 cqe->func, display_status_event_repr_t(cqe->event));

         remove_active_callback_thread(&dw_ctx, self);
      }

      dw_free_callback_queue_entry(cqe);
      ddc_close_all_displays_for_current_thread(/*error_if_open=*/ true);
      pdd_io_unlock_all_for_current_thread();
   }

   g_mutex_lock(&display_detection_callbacks_mutex);
   in_flight_callbacks--;
   if (in_flight_callbacks == 0) {
      g_cond_signal(&callback_idle_cond);
      
      // FIX: If the subsystem is asynchronously shutting down, the last 
      // executing thread is responsible for completing the state transition.
      if (subsystem_state == STATUS_EVENTS_SHUTTING_DOWN) {
         subsystem_state = STATUS_EVENTS_UNINITIALIZED;
         SYSLOG2(DDCA_SYSLOG_NOTICE, "Status events subsystem background workers completely drained.");
      }
   }
   g_mutex_unlock(&display_detection_callbacks_mutex);

   if (traced_function_stack_enabled) {
      pop_traced_function(__func__);
   }
}

/** Blocks until the callback queue is empty and no callback functions are executing.
 */
void dw_status_events_wait_idle(void) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   g_mutex_lock(&display_detection_callbacks_mutex);
   if (subsystem_state != STATUS_EVENTS_RUNNING) {
      g_mutex_unlock(&display_detection_callbacks_mutex);
      DBGTRC_DONE(debug, TRACE_GROUP, "Subsystem not initialized");
      return;
   }

   gint64 end_time = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;

   while (in_flight_callbacks > 0) {
      if (!g_cond_wait_until(&callback_idle_cond, &display_detection_callbacks_mutex, end_time)) {
         SYSLOG2(DDCA_SYSLOG_ERROR, "Timed out waiting for callback worker to become idle (%d in-flight)",
                 in_flight_callbacks);
         break;
      }
   }

   g_mutex_unlock(&display_detection_callbacks_mutex);

   DBGTRC_DONE(debug, TRACE_GROUP, "");
}


//
// Display Status Events
//

/** Registers a display status change event callback.
 *  This is the internal implementation of ddca_register_display_status_callback().
 *
 *  @param  func     The callback function to register.
 *  @retval DDCRC_OK Always succeeds (allocation handled internally).
 *
 * The function must be of type DDCA_Display_Detection_Callback_Func.
 * It is not an error if the function is already registered.
 */
DDCA_Status dw_register_display_status_callback(DDCA_Display_Status_Callback_Func func) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "func=%p", func);

   g_mutex_lock(&display_detection_callbacks_mutex);
   if (subsystem_state != STATUS_EVENTS_RUNNING) {
      g_mutex_unlock(&display_detection_callbacks_mutex);
      DBGTRC_RET_DDCRC(debug, TRACE_GROUP, DDCRC_INVALID_OPERATION, "Subsystem not initialized");
      return DDCRC_INVALID_OPERATION;
   }

   generic_register_callback(&display_detection_callbacks, func);
   g_mutex_unlock(&display_detection_callbacks_mutex);

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, DDCRC_OK, "%s","");
   return DDCRC_OK;
}


/** Unregisters a detection event callback function.
 *
 *  @param  func     The function to remove.
 *  @retval DDCRC_OK Function successfully removed.
 *  @retval DDCRC_NOT_FOUND Function was not in the list of registered callbacks.
 *  @retval DDCRC_INVALID_OPERATION Subsystem not initialized.
 */
DDCA_Status dw_unregister_display_status_callback(DDCA_Display_Status_Callback_Func func) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "func=%p", func);

   g_mutex_lock(&display_detection_callbacks_mutex);
   if (subsystem_state != STATUS_EVENTS_RUNNING) {
      g_mutex_unlock(&display_detection_callbacks_mutex);
      DBGTRC_RET_DDCRC(debug, TRACE_GROUP, DDCRC_INVALID_OPERATION, "Subsystem not initialized");
      return DDCRC_INVALID_OPERATION;
   }

   bool found = generic_unregister_callback(display_detection_callbacks, func);
   DDCA_Status result = found ? DDCRC_OK : DDCRC_NOT_FOUND;
   g_mutex_unlock(&display_detection_callbacks_mutex);

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, result, "%s","");
   return result;
}


/** Creates a display status event record.
 *
 *  @param event_type      The type of event (CONNECTED, DISCONNECTED, etc.).
 *  @param connector_name  The DRM connector string (e.g., "DP-1").
 *  @param dref           Internal display reference.
 *  @param io_path        The I2C path for the display.
 *  @return A populated DDCA_Display_Status_Event structure with a fresh timestamp.
 */
DDCA_Display_Status_Event
dw_create_display_status_event(
      DDCA_Display_Event_Type event_type,
      const char * connector_name,
      Display_Ref* dref,
      DDCA_IO_Path            io_path)
{
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "event_type=%d, connector_name=%s, dref=%p=%s, io_path=%s",
         event_type, connector_name, dref, dref_reprx_t(dref), dpath_short_name_t(&io_path) );

   DDCA_Display_Status_Event evt = {
      .timestamp_nanos = elapsed_time_nanosec(),
      .event_type = event_type,
      .dref = dref_to_ddca_dref(dref),
      .io_path = io_path
   };

   bool ddc_working = false;
   if (dref) {
      Display_Ref_Snapshot dref_state;
      dref_snapshot(dref, &dref_state);
      evt.io_path = dref_state.io_path;
      ddc_working = (dref_state.flags & DREF_DDC_COMMUNICATION_WORKING);
      dref_snapshot_clear(&dref_state);
   }

   if (connector_name) {
      gsize copied = g_strlcpy(evt.connector_name, connector_name, sizeof(evt.connector_name));
      if (copied >= sizeof(evt.connector_name)) {
          DBGTRC_NOPREFIX(true, DDCA_TRC_NONE, "Warning: connector_name '%s' truncated to fit buffer", connector_name);
      }
   }

   if (event_type == DDCA_EVENT_DDC_ENABLED)
      ASSERT_WITH_BACKTRACE(ddc_working);

   if ((event_type == DDCA_EVENT_DISPLAY_CONNECTED && ddc_working) || event_type == DDCA_EVENT_DDC_ENABLED)
         evt.flags |= DDCA_DISPLAY_EVENT_DDC_WORKING;

   DBGTRC_RET_STRING(debug, DDCA_TRC_NONE, display_status_event_repr_t(evt), "%s","");
   return evt;
}


/** Dispatches an event to the callback worker thread.
 *  This function wraps the event for every registered callback and pushes
 *  them into the async queue. If the event is a DISCONNECTED event, 
 *  it also handles the cleanup of the Display_Ref.
 *
 *  @param  evt The event to emit.
 */
void dw_emit_display_status_record(
   DW_Context *ctx,
   DDCA_Display_Status_Event evt,
   Display_Ref *dref)
{
   bool debug = false;

   g_mutex_lock(&display_detection_callbacks_mutex);

   if (subsystem_state != STATUS_EVENTS_RUNNING ||
       (ctx->watch_cancellable &&
        g_cancellable_is_cancelled(ctx->watch_cancellable))) {

      atomic_fetch_add(&dropped_events, 1);
      g_mutex_unlock(&display_detection_callbacks_mutex);
      return;
   }

   DBGTRC_STARTING(debug, TRACE_GROUP,
                   "evt=%s",
                   display_status_event_repr_t(evt));

   SYSLOG2(DDCA_SYSLOG_NOTICE,
           "Emitting %s",
           display_status_event_repr_t(evt));

   if (callback_pool && display_detection_callbacks) {

      guint callback_ct = display_detection_callbacks->len;

      if (callback_ct > 0) {

         in_flight_callbacks += callback_ct;

         SYSLOG2(DDCA_SYSLOG_NOTICE,
                 "Queuing %d callback invocations",
                 callback_ct);

         g_mutex_unlock(&display_detection_callbacks_mutex);

         for (guint ndx = 0; ndx < callback_ct; ndx++) {

            Callback_Queue_Entry *cqe =
               g_new0(Callback_Queue_Entry, 1);

            memcpy(cqe->marker,
                   CALLBACK_QUEUE_ENTRY_MARKER, 4);

            cqe->event = evt;
            cqe->func =
               (DDCA_Display_Status_Callback_Func)
               g_ptr_array_index(display_detection_callbacks, ndx);

            cqe->dref = dref;

            if (dref)
               dref_ref(dref);

            GError *error = NULL;

            if (!g_thread_pool_push(callback_pool, cqe, &error)) {

               SYSLOG2(DDCA_SYSLOG_ERROR,
                       "Failed to push task: %s",
                       error ? error->message : "Unknown");

               if (error)
                  g_error_free(error);

               in_flight_callbacks--;

               if (dref)
                  dref_unref(dref);   // FIX: release ref on failure

               dw_free_callback_queue_entry(cqe);

               if (in_flight_callbacks == 0)
                  g_cond_signal(&callback_idle_cond);
            }
         }

         DBGTRC_DONE(debug, TRACE_GROUP,
                     "Queued %u event callback(s)",
                     callback_ct);
         return;
      }
   }

   atomic_fetch_add(&dropped_events, 1);

   DBGTRC_DONE(debug, TRACE_GROUP,
               "Status events subsystem inactive or shutting down. Dropping event.");

   g_mutex_unlock(&display_detection_callbacks_mutex);
}


/** Assembles a #DDCA_Display_Status_Event record and dispatches it
 *  to the worker thread for callback execution.
 *
 *  @param  event_type     Event classification (CONNECTED, etc.).
 *  @param  connector_name Name of the connector.
 *  @param  dref           Display reference (NULL for bus-level events).
 *  @param  io_path        IO path details.
 */
void dw_emit_display_status_event(
      DW_Context * ctx,
      DDCA_Display_Event_Type event_type,
      const char * connector_name,
      Display_Ref* dref,
      DDCA_IO_Path            io_path)
{
   bool debug = false;
   if (dref) {
      Display_Ref_Snapshot dref_state;
      dref_snapshot(dref, &dref_state);
      int dispno = dref_state.dispno;
      bool disconnected = dref_state.disconnected;
      dref_snapshot_clear(&dref_state);

      DBGTRC_STARTING(debug, TRACE_GROUP, "dref=%p->%s, dispno=%d, disconnected=%s, event_type=%d=%s, connector_name=%s",
        dref, dref_reprx_t(dref), dispno, sbool(disconnected),
            event_type, dw_display_event_type_name(event_type), connector_name);
   }
   else {
      DBGTRC_STARTING(debug, TRACE_GROUP, "connector_name=%s, io_path=%s, event_type=%d=%s",
            connector_name,
            dpath_repr_t(&io_path),
            event_type, dw_display_event_type_name(event_type));
   }

   DDCA_Display_Status_Event evt = dw_create_display_status_event(
         event_type,
         connector_name,
         dref,
         io_path);

   dw_emit_display_status_record(ctx, evt, dref);
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}


/** Initializes the status events subsystem.
 *  Allocates the callback queue and starts the worker thread.
 */
void init_dw_status_events(void) {
   static gsize initialised = 0;
   if (g_once_init_enter(&initialised)) {
      g_mutex_init(&display_detection_callbacks_mutex);
      g_cond_init(&callback_idle_cond);
      g_once_init_leave(&initialised, 1);
   }

   g_mutex_lock(&display_detection_callbacks_mutex);
   // Fix: This correctly allows re-initialization once state resets to UNINITIALIZED
   if (subsystem_state != STATUS_EVENTS_UNINITIALIZED) {
      g_mutex_unlock(&display_detection_callbacks_mutex);
      return;
   }

   RTTI_ADD_FUNC(dw_create_display_status_event);
   RTTI_ADD_FUNC(dw_emit_display_status_event);
   RTTI_ADD_FUNC(dw_emit_display_status_record);
   RTTI_ADD_FUNC(dw_register_display_status_callback);
   RTTI_ADD_FUNC(dw_unregister_display_status_callback);
   RTTI_ADD_FUNC(dw_status_events_wait_idle);

   in_flight_callbacks = 0;
   atomic_store(&dropped_events, 0);

   GError *error = NULL;
   callback_pool = g_thread_pool_new(
         dw_execute_callback_pool_func,
         NULL,
         1,     // Limit to 1 thread to ensure sequential processing of hotplug events
         TRUE,  // Exclusive pool for deterministic ordering
         &error);

   if (!callback_pool) {
      SYSLOG2(DDCA_SYSLOG_ERROR, "Failed to create display status callback pool: %s",
              error ? error->message : "Unknown error");
      if (error) g_error_free(error);
      subsystem_state = STATUS_EVENTS_UNINITIALIZED; // Revert to uninitialized on failure
   } else {
      subsystem_state = STATUS_EVENTS_RUNNING;
   }
   g_mutex_unlock(&display_detection_callbacks_mutex);
}

/** Shuts down the status events subsystem.
 *  Signals the worker thread to terminate, waits for it to finish, 
 *  and drains any remaining events from the queue.
 */
void deinit_dw_status_events(bool wait) {
   g_mutex_lock(&display_detection_callbacks_mutex);

   if (subsystem_state != STATUS_EVENTS_RUNNING) {
       g_mutex_unlock(&display_detection_callbacks_mutex);
       return;
   }

   // Transition to shutting down state to block further event submissions.
   subsystem_state = STATUS_EVENTS_SHUTTING_DOWN;
   
   if (display_detection_callbacks) {
      g_ptr_array_free(display_detection_callbacks, TRUE);
      display_detection_callbacks = NULL;
   }

   GThreadPool * pool_to_free = callback_pool;
   callback_pool = NULL;

   // Edge-Case Optimization: If there are no callbacks currently in-flight,
   // we can terminate the state machine immediately right here.
   if (in_flight_callbacks == 0) {
      subsystem_state = STATUS_EVENTS_UNINITIALIZED;
      g_mutex_unlock(&display_detection_callbacks_mutex);
      if (pool_to_free) {
         g_thread_pool_free(pool_to_free, FALSE, wait);
      }
      return;
   }
   g_mutex_unlock(&display_detection_callbacks_mutex);

   // Free the GLib pool structure outside the mutex lock boundary
   if (pool_to_free) {
      g_thread_pool_free(pool_to_free, FALSE, wait);
   }

   // Post-cleanup state resolution
   if (wait) {
      // If the caller waited synchronously, all threads are explicitly done.
      g_mutex_lock(&display_detection_callbacks_mutex);
      guint64 dropped = atomic_exchange(&dropped_events, 0);
      if (dropped > 0) {
         SYSLOG2(DDCA_SYSLOG_NOTICE, "%" G_GUINT64_FORMAT " status events dropped during shutdown",
                 dropped);
      }
      subsystem_state = STATUS_EVENTS_UNINITIALIZED;
      g_mutex_unlock(&display_detection_callbacks_mutex);
   }
   // Note: If wait == false, we leave the mutex alone and do not touch subsystem_state.
   // The final background worker thread will safely reset it via the worker loop updates above.
}