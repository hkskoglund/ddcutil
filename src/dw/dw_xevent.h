/** @file dw_xevent.h */

// Copyright (C) 2024-2025 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DW_XEVENT_H_
#define DW_XEVENT_H_

#include <stdbool.h>
#include <X11/Xlib.h>
#include <glib-2.0/glib.h>

/** Forward declaration of the internal context struct. */
typedef struct dw_context_s DW_Context;

#define XEVENT_DATA_MARKER "XEDM"
typedef struct {
   char     marker[4];
   Display* dpy;
   int      screen;
   Window   w;
   Window   msg_win;
   int      rr_event_base;
   int      rr_error_base;
   int      rr_notify_eventno;
   Atom     termination_atom;
} XEvent_Data;

void          dw_dbgrpt_xevent_data(XEvent_Data* evdata, int depth);
void          dw_deinit_xevent_screen_change_notification(XEvent_Data * evdata);
XEvent_Data * dw_init_xevent_screen_change_notification();
GArray *      dw_detect_xevent_screen_change(XEvent_Data * evdata);
bool          dw_next_X11_event_of_interest(DW_Context * ctx, XEvent_Data * evdata);
void          dw_send_x11_termination_message(XEvent_Data * evdata);
bool          dw_xevent_wait(DW_Context * ctx, XEvent_Data * evdata, int timeout_ms);

void          init_dw_xevent();

#endif /* DW_XEVENT_H_ */
