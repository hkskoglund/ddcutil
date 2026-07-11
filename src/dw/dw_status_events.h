/** @file dw_status_events.h */

// Copyright (C) 2024-2025 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DW_STATUS_EVENTS_H_
#define DW_STATUS_EVENTS_H_

#include <glib.h>
#include <gio/gio.h>

#include "public/ddcutil_types.h"
#include "base/displays.h"

G_BEGIN_DECLS

/** Forward declaration of the internal context struct. */
typedef struct dw_context_s DW_Context;

#define CALLBACK_QUEUE_ENTRY_MARKER "CQEM"
typedef struct {
   char                              marker[4];
   DDCA_Display_Status_Callback_Func func;
   DDCA_Display_Status_Event         event;
   Display_Ref *                     dref;
} Callback_Queue_Entry;

/**
 * @brief Blocks until the callback queue is empty and no callback functions are executing.
 */
void dw_status_events_wait_idle(void);

/**
 * @brief Frees a callback queue entry and releases its display reference.
 * @param entry The entry to free.
 */
void dw_free_callback_queue_entry(Callback_Queue_Entry * entry);

// Display Status Events

/** @brief Registers a callback for display status change events. 
 * 
 *  @note Callbacks are executed sequentially in a dedicated background thread. 
 *        Handlers must return promptly; a slow handler will delay delivery of 
 *        subsequent events to all registered callbacks.
 */
DDCA_Status  dw_register_display_status_callback(DDCA_Display_Status_Callback_Func func);

/** @brief Unregisters a previously registered display status callback. */
DDCA_Status  dw_unregister_display_status_callback(DDCA_Display_Status_Callback_Func func);

/** @brief Creates a new display status event object with a monotonic timestamp. */
DDCA_Display_Status_Event
             dw_create_display_status_event(DDCA_Display_Event_Type event_type,
                                             const char *            connector_name,
                                             Display_Ref*            dref,
                                             DDCA_IO_Path            io_path);

/** @brief Dispatches an existing event record to the callback worker pool. */
void         dw_emit_display_status_record(DW_Context * ctx, DDCA_Display_Status_Event  evt, Display_Ref * dref);

/** @brief Assembles and dispatches a display status event. */
void         dw_emit_display_status_event(DW_Context * ctx, DDCA_Display_Event_Type event_type,
                                              const char *            connector_name,
                                              Display_Ref*            dref,
                                              DDCA_IO_Path            io_path);

/** @brief Initializes the status events subsystem and thread pool. */
void init_dw_status_events(void);

/** @brief Shuts down the status events subsystem. */
void deinit_dw_status_events(bool wait);

G_END_DECLS

#endif /* DW_STATUS_EVENTS_H_ */
