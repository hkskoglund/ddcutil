/** @file dw_status_events.c */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

#include <assert.h>
#include <glib-2.0/glib.h>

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

#include "sysfs/sysfs_sys_drm_connector.h"

#include "ddc/ddc_display_ref_reports.h"
#include "ddc/ddc_packet_io.h"

#include "dw_common.h"

#include "dw_status_events.h"


// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

/** ABI compatibility check.
 *  Ensures DDCA_Display_Status_Event size remains unchanged from version 2.1.4.
 */
typedef struct {
   uint64_t                timestamp_nanos;
   DDCA_Display_Event_Type event_type;
   DDCA_IO_Path            io_path;
   char                    connector_name[32];
   DDCA_Display_Ref        dref;
   void *                  unused[2];
} DDCA_Display_Status_Event_2_1_4;

static_assert(sizeof(DDCA_Display_Status_Event) ==
              sizeof(DDCA_Display_Status_Event_2_1_4), "ABI compatibility");

//
// Thread that performs callbacks
//

static GAsyncQueue * callback_queue = NULL;
static GThread *     callback_worker_thread = NULL;

void dw_free_callback_queue_entry(Callback_Queue_Entry * entry) {
   if (entry) {
      assert(memcmp(entry->marker, CALLBACK_QUEUE_ENTRY_MARKER, 4) == 0);
      entry->marker[3] = 'x';
      // Note: event and func are shallow copied into the entry; evt struct is by-value.
      free(entry);
   }
}

/** Function that runs in a thread to invoke a single user callback function
 *
 *  @param  data  Callback_Displays_Data struct
 *  @return NULL
 */
gpointer dw_execute_callback_func(gpointer data) {
   bool debug = false;
   (void)data;
   DBGTRC_STARTING(debug, TRACE_GROUP, "Callback worker thread started");

   if (traced_function_stack_enabled)
      push_traced_function(__func__);

   while (true) {
      // Use blocking pop to avoid periodic 200ms wakeups while idle.
      // Ensure termination pushes a NULL or sentinel to this queue.
      Callback_Queue_Entry * cqe = g_async_queue_pop(callback_queue);
      
      // Exit loop if sentinel received or global termination signaled
      if (!cqe || terminate_watch_thread) {
         dw_free_callback_queue_entry(cqe);
         break;
      }

      assert(memcmp(cqe->marker, CALLBACK_QUEUE_ENTRY_MARKER, 4) == 0);

      GThread * self = g_thread_self();

      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Executing callback for event %s", display_status_event_repr_t(cqe->event));
      record_active_callback_thread(self);

      char * buf = g_strdup_printf("Invoking callback function %p for event %s in this thread "PRItid,
            cqe->func, display_status_event_repr_t(cqe->event), TID());
      SYSLOG2(DDCA_SYSLOG_NOTICE, "%s", buf);
      free(buf);

      // in case the callback function calls an API function that resets the traced function stack:
      GPtrArray* stashed = NULL;
      if (traced_function_stack_enabled)
         stashed = stash_current_traced_function_stack();

      cqe->func(cqe->event);

      if (stashed)
         restore_current_traced_function_stack(stashed);

      buf = g_strdup_printf("Callback function %p for event %s complete",
            cqe->func, display_status_event_repr_t(cqe->event));
      SYSLOG2(DDCA_SYSLOG_NOTICE, "%s", buf);
      free(buf);
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Event %s callback execution complete", display_status_event_repr_t(cqe->event));

      remove_active_callback_thread(self);

      Display_Ref * dref_to_free = cqe->dref_to_free;
      dw_free_callback_queue_entry(cqe);

      ddc_close_all_displays_for_current_thread(/*error_if_open=*/ true);
      unlock_all_displays_for_current_thread();

      if (dref_to_free) {
         free_display_ref(dref_to_free);
      }
   }

   if (traced_function_stack_enabled) {
      pop_traced_function(__func__);
      free_current_traced_function_stack();
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "Callback worker thread terminating");
   return NULL;   // terminates thread
}


//
// Display Status Events
//

GPtrArray* display_detection_callbacks = NULL;
GMutex     display_detection_callbacks_mutex;

/** Registers a display status change event callback
 *
 *  @param  func      function to register
 *  @retval DDCRC_OK
 *  @retval DDCRC_INVALID_OPERATION ddcutil not built with UDEV support,
 *
 *  The function must be of type DDCA_Display_Detection_Callback_Func.
 *  It is not an error if the function is already registered.
 */
DDCA_Status dw_register_display_status_callback(DDCA_Display_Status_Callback_Func func) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "func=%p", func);

   g_mutex_lock(&display_detection_callbacks_mutex);
   DDCA_Status result = DDCRC_INVALID_OPERATION;
   generic_register_callback(&display_detection_callbacks, func);
   result = DDCRC_OK;
   g_mutex_unlock(&display_detection_callbacks_mutex);

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, result, "");
   return result;
}


/** Unregisters a detection event callback function
 *
 *  @param  function of type DDCA_Display_Detection_Callback_func
 *  @retval DDCRC_OK  normal return
 *  @retval DDCRC_NOT_FOUND function not in list of registered functions
 *  @retval DDCRC_INVALID_OPERATION ddcutil not built with UDEV support,
 *                                  or not all video devices support DRM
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


DDCA_Display_Status_Event
dw_create_display_status_event(
      DDCA_Display_Event_Type event_type,
      const char *            connector_name,
      Display_Ref*            dref,
      DDCA_IO_Path            io_path)
{
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "event_type=%d, connector_name=%s, dref=%p=%s, io_path=%s",
         event_type, connector_name, dref, dref_reprx_t(dref), dpath_short_name_t(&io_path) );
   assert(dref);
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "dref->flags = %s", interpret_dref_flags_t(dref->flags));
   DDCA_Display_Status_Event evt;
   memset(&evt, 0, sizeof(evt));
   evt.timestamp_nanos = elapsed_time_nanosec();
   evt.dref = dref_to_ddca_dref(dref);  // 0 if dref == NULL
   evt.event_type = event_type;
   if (connector_name)
      g_snprintf(evt.connector_name, sizeof(evt.connector_name), "%s", connector_name);
   evt.io_path = (dref) ? dref->io_path : io_path;
   if (event_type == DDCA_EVENT_DDC_ENABLED)
      ASSERT_WITH_BACKTRACE(dref->flags&DREF_DDC_COMMUNICATION_WORKING);
   if ((event_type == DDCA_EVENT_DISPLAY_CONNECTED && (dref->flags&DREF_DDC_COMMUNICATION_WORKING))
      || event_type == DDCA_EVENT_DDC_ENABLED)
         evt.flags |= DDCA_DISPLAY_EVENT_DDC_WORKING;
   // evt.unused[0] = 0;
   // evt.unused[1] = 0;

   DBGTRC_RET_STRING(debug, DDCA_TRC_NONE, display_status_event_repr_t(evt), "");
   return evt;
}


/** Performs the actual work of executing the registered callbacks.
 *
 *  @param  evt
 */
void dw_emit_display_status_record(
      DDCA_Display_Status_Event  evt)
{
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "evt=%s", display_status_event_repr_t(evt));
   SYSLOG2(DDCA_SYSLOG_NOTICE, "Emitting %s",  display_status_event_repr_t(evt));

   Display_Ref * dref = dref_from_published_ddca_dref(evt.dref);
   if (IS_DBGTRC(debug, DDCA_TRC_NONE)) {
      DBGTRC_NOPREFIX(true, DDCA_TRC_NONE, "event->dref -> %s", dref_reprx_t(dref));
   }
   bool is_disconnect = (evt.event_type == DDCA_EVENT_DISPLAY_DISCONNECTED);

   g_mutex_lock(&display_detection_callbacks_mutex);
   int callback_ct = (display_detection_callbacks) ? display_detection_callbacks->len : 0;
   if (callback_ct > 0) {
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Queuing %d callback invocations", callback_ct);
      SYSLOG2(DDCA_SYSLOG_NOTICE, "Queuing %d callback invocations", callback_ct);
      for (int ndx = 0; ndx < callback_ct; ndx++)  {
         Callback_Queue_Entry * cqe = calloc(1, sizeof (Callback_Queue_Entry));
         memcpy(cqe->marker, CALLBACK_QUEUE_ENTRY_MARKER, 4);
         cqe->event = evt;
         cqe->func =  g_ptr_array_index(display_detection_callbacks, ndx);
         
         // If this is a disconnect event, assign the dref to be freed to the last 
         // callback invocation entry. This ensures all callbacks finish before destruction.
         if (is_disconnect && (ndx == callback_ct - 1)) {
            cqe->dref_to_free = dref;
         }

         g_async_queue_push(callback_queue, cqe);
      }
   }
   else if (is_disconnect && dref) {
      free_display_ref(dref);
   }
   g_mutex_unlock(&display_detection_callbacks_mutex);

   SYSLOG2(DDCA_SYSLOG_NOTICE, "Queued %d event callback(s)", callback_ct);
   DBGTRC_DONE(debug, TRACE_GROUP, "Queued %d event callback(s)", callback_ct);
}


GMutex emit_or_queue_mutex;

/** Assembles a #DDCA_Display_Status_Event record and either calls
 *  #ddc_emit_display_status_record to emit it immediately or adds it
 *  to a queue of event records
 *
 *  @param  event_type  e.g. DDCA_EVENT_CONNECTED, DDCA_EVENT_AWAKE
 *  @param  connector_name
 *  @param  dref        display reference, NULL if DDCA_EVENT_BUS_ATTACHED
 *                                              or DDCA_EVENT_BUS_DETACHED
 *  @param  io_path     for DDCA_EVENT_BUS_ATTACHED or DDCA_EVENT_BUS_DETACHED
 *  @param  queue       if non-null, append status event record
 */
void dw_emit_or_queue_display_status_event(
      DDCA_Display_Event_Type event_type,
      const char *            connector_name,
      Display_Ref*            dref,
      DDCA_IO_Path            io_path,
      GArray*                 queue)
{
   bool debug = false;
   if (dref) {
      DBGTRC_STARTING(debug, TRACE_GROUP, "dref=%p->%s, dispno=%d, disconnected=%s, event_type=%d=%s, connector_name=%s",
            dref, dref_reprx_t(dref), dref->dispno, sbool(dref->disconnected),
            event_type, dw_display_event_type_name(event_type), connector_name);
#ifdef NEW
      DBGTRC_STARTING(debug, TRACE_GROUP, "dref=%p->%s, event_type=%d=%s",
            dref, dref_reprx_t(dref),
            event_type, dw_display_event_type_name(event_type));
#endif
   }
   else {
      DBGTRC_STARTING(debug, TRACE_GROUP, "connector_name=%s, io_path=%s, event_type=%d=%s",
            connector_name,
            dpath_repr_t(&io_path),
            event_type, dw_display_event_type_name(event_type));
   }
   // debug_current_traced_function_stack(false);   // ** TEMP **/

   DDCA_Display_Status_Event evt = dw_create_display_status_event(
         event_type,
         connector_name,
         dref,
         io_path);
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "event: %s", display_status_event_repr_t(evt));
   // SYSLOG2(DDCA_SYSLOG_NOTICE, "event: %s", display_status_event_repr(evt));

   g_mutex_lock(&emit_or_queue_mutex);  // or &emit_queue_mutex ???
   if (queue)
      g_array_append_val(queue,evt);   // TODO also need to lock where queue flushed
   else
      dw_emit_display_status_record(evt);
   g_mutex_unlock(&emit_or_queue_mutex);

   DBGTRC_DONE(debug, TRACE_GROUP, "");
   // debug_current_traced_function_stack(false);   // ** TEMP **/
}


void init_dw_status_events() {
   RTTI_ADD_FUNC(dw_create_display_status_event);
   RTTI_ADD_FUNC(dw_emit_or_queue_display_status_event);
   RTTI_ADD_FUNC(dw_emit_display_status_record);
   RTTI_ADD_FUNC(dw_register_display_status_callback);
   RTTI_ADD_FUNC(dw_unregister_display_status_callback);
   RTTI_ADD_FUNC(dw_execute_callback_func);
   g_mutex_init(&display_detection_callbacks_mutex);

   callback_queue = g_async_queue_new();
   callback_worker_thread = g_thread_new(
                               "callback_worker",
                               dw_execute_callback_func,
                               NULL);
}

void deinit_dw_status_events() {
   terminate_watch_thread = true;
   if (callback_queue) {
      // Push NULL to unblock the worker thread from g_async_queue_pop
      g_async_queue_push(callback_queue, NULL);
   }

   if (callback_worker_thread) {
      g_thread_join(callback_worker_thread);
      callback_worker_thread = NULL;
   }

   if (callback_queue) {
      g_async_queue_unref(callback_queue);
      callback_queue = NULL;
   }
}
