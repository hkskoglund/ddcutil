/** @file dw_status_events.c */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

#include <assert.h>
#include <glib.h>
#include <gio/gio.h>

#include "public/ddcutil_types.h"
#include "public/ddcutil_c_api.h"
#include "public/ddcutil_status_codes.h"

#include "util/debug_util.h"
#include "util/timestamp.h"
#include "util/traced_function_stack.h"

#include "base/core.h"
#include "base/dw_base.h"
#include "base/sleep.h"
#include "base/rtti.h"

#include "dw_common.h"
#include "sysfs/sysfs_sys_drm_connector.h"

#include "ddc/ddc_display_ref_reports.h"
#include "ddc/ddc_packet_io.h"

#include "dw_status_events.h"


// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

/**
 * Sentinel object used to signal thread termination.
 * Using a unique non-NULL pointer avoids ambiguity with g_async_queue_try_pop()
 * which returns NULL when the queue is empty.
 */
static Callback_Queue_Entry SENTINEL_TERMINATE_OBJ = { .marker = "TERM" };
#define SENTINEL_TERMINATE (&SENTINEL_TERMINATE_OBJ)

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

//
// Thread that performs callbacks
//

static GAsyncQueue * callback_queue = NULL;
static GThread * callback_worker_thread = NULL;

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
      free(entry);
   }
}

/** Main loop for the callback worker thread.
 *  Consumes events from the async queue and executes registered callbacks.
 *  This thread ensures that slow user-provided callbacks do not block 
 *  the hardware detection threads.
 *
 *  @param  data  Unused (required by GThreadFunc signature).
 *  @return NULL  When the termination sentinel is received.
 */
gpointer dw_execute_callback_func(gpointer data) {
   bool debug = false;
   (void)data;
   DBGTRC_STARTING(debug, TRACE_GROUP, "Callback worker thread started");

   if (traced_function_stack_enabled)
      push_traced_function(__func__);

   while (true) {
      // Use blocking pop to avoid periodic 200ms wakeups while idle.
      Callback_Queue_Entry * cqe = g_async_queue_pop(callback_queue);
      
      // Exit loop gracefully ONLY if sentinel received 
      if (cqe == SENTINEL_TERMINATE) {
         break;
      }

      assert(memcmp(cqe->marker, CALLBACK_QUEUE_ENTRY_MARKER, 4) == 0);

      // Execute callback only if it exists (protects against pure cleanup entries).
      // Note: We avoid checking the global dw_watch_cancellable here because its lifetime 
      // is bound to the watch thread, whereas this worker thread persists until library shutdown. 
      // Accessing it without synchronization is unsafe during watch restart/shutdown.
      if (cqe->func) {
         GThread * self = g_thread_self();

         DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Executing callback for event %s", display_status_event_repr_t(cqe->event));
         record_active_callback_thread(&dw_ctx, self);

         SYSLOG2(DDCA_SYSLOG_NOTICE, "Invoking callback function %p for event %s in thread "PRItid,
                 cqe->func, display_status_event_repr_t(cqe->event), TID());

         GPtrArray* stashed = traced_function_stack_enabled ? stash_current_traced_function_stack() : NULL;
         
         cqe->func(cqe->event);
         
         if (stashed)
            restore_current_traced_function_stack(stashed);

         SYSLOG2(DDCA_SYSLOG_NOTICE, "Callback function %p for event %s complete",
                 cqe->func, display_status_event_repr_t(cqe->event));
         DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Event %s callback execution complete", display_status_event_repr_t(cqe->event));

         remove_active_callback_thread(&dw_ctx, self);
      }

      dw_free_callback_queue_entry(cqe);
      ddc_close_all_displays_for_current_thread(/*error_if_open=*/ true);
      unlock_all_displays_for_current_thread();
   }

   if (traced_function_stack_enabled) {
      pop_traced_function(__func__);
      free_current_traced_function_stack();
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "Callback worker thread terminating");
   return NULL;   // terminates thread
}

/** Blocks until the callback queue is empty and no callback functions are executing.
 *  The producer (watch thread) must be stopped before calling this to ensure 
 *  a stable idle state.
 */
void dw_status_events_wait_idle() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   int wait_ms = 0;
   const int timeout_ms = 10000; // 10 seconds timeout safety

   while (wait_ms < timeout_ms) {
      bool queue_empty = !callback_queue || g_async_queue_length(callback_queue) <= 0;
      bool threads_idle = active_callback_thread_ct(&dw_ctx) == 0;

      if (queue_empty && threads_idle)
         break;

      g_usleep(100 * 1000); // 100ms
      wait_ms += 100;
   }

   if (wait_ms >= timeout_ms) {
      SYSLOG2(DDCA_SYSLOG_ERROR, "Timed out waiting for callback worker to become idle (%d pending, %d active)",
              callback_queue ? g_async_queue_length(callback_queue) : 0,
              active_callback_thread_ct(&dw_ctx));
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "Waited %d ms", wait_ms);
}


//
// Display Status Events
//

GPtrArray* display_detection_callbacks = NULL;
GMutex     display_detection_callbacks_mutex;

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
   generic_register_callback(&display_detection_callbacks, func);
   g_mutex_unlock(&display_detection_callbacks_mutex);

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, DDCRC_OK, "");
   return DDCRC_OK;
}


/** Unregisters a detection event callback function.
 *
 *  @param  func     The function to remove.
 *  @retval DDCRC_OK Function successfully removed.
 *  @retval DDCRC_NOT_FOUND Function was not in the list of registered callbacks.
 *  @retval DDCRC_INVALID_OPERATION DRM drivers are not available.
 */
DDCA_Status dw_unregister_display_status_callback(DDCA_Display_Status_Callback_Func func) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "func=%p", func);

   g_mutex_lock(&display_detection_callbacks_mutex);
   DDCA_Status result = DDCRC_INVALID_OPERATION;
   if (check_all_video_adapters_implement_drm()) {
      result = generic_unregister_callback(display_detection_callbacks, func);
   }
   g_mutex_unlock(&display_detection_callbacks_mutex);

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, result, "");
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
      .io_path = dref ? dref->io_path : io_path
   };

   if (connector_name) {
      gsize copied = g_strlcpy(evt.connector_name, connector_name, sizeof(evt.connector_name));
      if (copied >= sizeof(evt.connector_name)) {
          DBGTRC_NOPREFIX(true, DDCA_TRC_NONE, "Warning: connector_name '%s' truncated to fit buffer", connector_name);
      }
   }

   bool ddc_working = dref && (dref->flags & DREF_DDC_COMMUNICATION_WORKING);
   if (event_type == DDCA_EVENT_DDC_ENABLED)
      ASSERT_WITH_BACKTRACE(ddc_working);

   if ((event_type == DDCA_EVENT_DISPLAY_CONNECTED && ddc_working) || event_type == DDCA_EVENT_DDC_ENABLED)
         evt.flags |= DDCA_DISPLAY_EVENT_DDC_WORKING;

   DBGTRC_RET_STRING(debug, DDCA_TRC_NONE, display_status_event_repr_t(evt), "");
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
      DW_Context * ctx,
      DDCA_Display_Status_Event  evt,
      Display_Ref * dref)
{
   bool debug = false;
   if (ctx->watch_cancellable && g_cancellable_is_cancelled(ctx->watch_cancellable)) {
      // Note: we do NOT unref dref here as the caller retains ownership.
      return;
   }

   DBGTRC_STARTING(debug, TRACE_GROUP, "evt=%s", display_status_event_repr_t(evt));
   SYSLOG2(DDCA_SYSLOG_NOTICE, "Emitting %s",  display_status_event_repr_t(evt));

   g_mutex_lock(&display_detection_callbacks_mutex);
   if (callback_queue && display_detection_callbacks) {
      guint callback_ct = display_detection_callbacks->len;
      if (callback_ct > 0) {
         SYSLOG2(DDCA_SYSLOG_NOTICE, "Queuing %d callback invocations", callback_ct);
         for (guint ndx = 0; ndx < callback_ct; ndx++)  {
            Callback_Queue_Entry * cqe = calloc(1, sizeof (Callback_Queue_Entry));
            memcpy(cqe->marker, CALLBACK_QUEUE_ENTRY_MARKER, 4);
            cqe->event = evt;
            cqe->func = (DDCA_Display_Status_Callback_Func) g_ptr_array_index(display_detection_callbacks, ndx);
            cqe->dref = dref;
            dref_ref(dref); // Each entry holds its own reference
            g_async_queue_push(callback_queue, cqe);
         }
      }
      DBGTRC_DONE(debug, TRACE_GROUP, "Queued %u event callback(s)", callback_ct);
   } else {
      DBGTRC_DONE(debug, TRACE_GROUP, "Status events subsystem inactive or shutting down. Dropping event.");
   }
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
      DBGTRC_STARTING(debug, TRACE_GROUP, "dref=%p->%s, dispno=%d, disconnected=%s, event_type=%d=%s, connector_name=%s",
            dref, dref_reprx_t(dref), dref->dispno, sbool(dref->disconnected),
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
void init_dw_status_events() {
   RTTI_ADD_FUNC(dw_create_display_status_event);
   RTTI_ADD_FUNC(dw_emit_display_status_event);
   RTTI_ADD_FUNC(dw_emit_display_status_record);
   RTTI_ADD_FUNC(dw_register_display_status_callback);
   RTTI_ADD_FUNC(dw_unregister_display_status_callback);
   RTTI_ADD_FUNC(dw_execute_callback_func);
   RTTI_ADD_FUNC(dw_status_events_wait_idle);
   g_mutex_init(&display_detection_callbacks_mutex);

   callback_queue = g_async_queue_new();
   callback_worker_thread = g_thread_new(
                               "callback_worker",
                               dw_execute_callback_func,
                               NULL);
}

/** Shuts down the status events subsystem.
 *  Signals the worker thread to terminate, waits for it to finish, 
 *  and drains any remaining events from the queue.
 */
void deinit_dw_status_events(bool wait) {
   g_mutex_lock(&display_detection_callbacks_mutex);
   // Clear callbacks to prevent further queuing attempts while we drain
   if (display_detection_callbacks) {
      g_ptr_array_free(display_detection_callbacks, TRUE);
      display_detection_callbacks = NULL;
   }

   if (callback_queue) {
      g_async_queue_push(callback_queue, SENTINEL_TERMINATE);
   }
   g_mutex_unlock(&display_detection_callbacks_mutex);

   if (callback_worker_thread && wait) {
      g_thread_join(callback_worker_thread);
      callback_worker_thread = NULL;
   }
   else if (callback_worker_thread) {
      g_thread_unref(callback_worker_thread);
      callback_worker_thread = NULL;
   }

   // During shutdown (wait=false), we avoid unreffing shared resources 
   // like the callback_queue as the worker thread may still be draining it.
   if (callback_queue && wait) {
      Callback_Queue_Entry *cqe;
      while ((cqe = g_async_queue_try_pop(callback_queue)) != NULL) {
         if (cqe == SENTINEL_TERMINATE) {
            continue;
         }
         dw_free_callback_queue_entry(cqe);
      }
      g_async_queue_unref(callback_queue);
      callback_queue = NULL;
   }
   
   // Clean up system resources bound to mutexes
   g_mutex_clear(&display_detection_callbacks_mutex);
}