/** @file dw_status_events.h */

// Copyright (C) 2024-2025 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DW_STATUS_EVENTS_H_
#define DW_STATUS_EVENTS_H_

#include <glib.h>
#include <gio/gio.h>

#include "public/ddcutil_types.h"

#include "base/displays.h"

/** Forward declaration of the internal context struct. */
typedef struct dw_context_s DW_Context;

#define CALLBACK_QUEUE_ENTRY_MARKER "CQEM"
typedef struct {
   char                              marker[4];
   DDCA_Display_Status_Callback_Func func;
   DDCA_Display_Status_Event         event;
   Display_Ref *                     dref;
} Callback_Queue_Entry;

gpointer dw_execute_callback_func(gpointer data);

void dw_status_events_wait_idle();

void dw_free_callback_queue_entry(Callback_Queue_Entry * entry);

// Display Status Events
DDCA_Status  dw_register_display_status_callback(DDCA_Display_Status_Callback_Func func);
DDCA_Status  dw_unregister_display_status_callback(DDCA_Display_Status_Callback_Func func);
DDCA_Display_Status_Event
             dw_create_display_status_event(DDCA_Display_Event_Type event_type,
                                             const char *            connector_name,
                                             Display_Ref*            dref,
                                             DDCA_IO_Path            io_path);
void         dw_emit_display_status_record(DW_Context * ctx, DDCA_Display_Status_Event  evt, Display_Ref * dref);
void         dw_emit_display_status_event(DW_Context * ctx, DDCA_Display_Event_Type event_type,
                                              const char *            connector_name,
                                              Display_Ref*            dref,
                                              DDCA_IO_Path            io_path);
void init_dw_status_events();
void deinit_dw_status_events(bool wait);

#endif /* DW_STATUS_EVENTS_H_ */
