/** @file dw_xevent.c */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include <stdbool.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>

#include "util/report_util.h"
#include <string.h>
#include <assert.h>

#include "base/core.h"
#include "base/rtti.h"
#include "base/sleep.h"

#include "dw_common.h"

#include "dw_xevent.h"

static const DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

static int flush_extra_screen_change_events(Display *dpy, int event_type) {
   XEvent event;
   int extra_flushed = 0;
   while (XCheckTypedEvent(dpy, event_type, &event)) {
      extra_flushed++;
   }
   return extra_flushed;
}

void  dw_dbgrpt_xevent_data(XEvent_Data* evdata, int depth) {
   assert(evdata && memcmp(evdata->marker, XEVENT_DATA_MARKER, 4) == 0);
   rpt_structure_loc("XEvent_Data", evdata, depth);
   int d1 = depth+1;
   rpt_vstring(d1, "dpy:                   %p",  evdata->dpy);
   rpt_vstring(d1, "screen:                %d",  evdata->screen);
   rpt_vstring(d1, "w:                     %jd", (uintmax_t) evdata->w);
   rpt_vstring(d1, "msg_win:               %jd", (uintmax_t) evdata->msg_win);
   rpt_vstring(d1, "rr_error_base:         %d",  evdata->rr_error_base);
   rpt_vstring(d1, "rr_event_base:         %d",  evdata->rr_event_base);
   rpt_vstring(d1, "screen_change_eventno: %d",  evdata->screen_change_eventno);
   rpt_vstring(d1, "termination_atom:      %ld", (unsigned long)evdata->termination_atom);
}


void dw_deinit_xevent_screen_change_notification(XEvent_Data * evdata) {
   // evdata should never be null, but just in case we test it per PR#563
   if (evdata) {
      assert(memcmp(evdata->marker, XEVENT_DATA_MARKER, 4) == 0);
      evdata->marker[3] = 'x';
      if (evdata->dpy && evdata->msg_win)
         XDestroyWindow(evdata->dpy, evdata->msg_win);
      if (evdata->dpy)
         XCloseDisplay(evdata->dpy);
      free(evdata);
   }
}


/** Initialization for using X11 to detect screen changes.
 *
 *  @return pointer to newly allocated XEvent_Data struct,
 *          NULL if initialization fails
 */
XEvent_Data * dw_init_xevent_screen_change_notification() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");

   bool ok = false;
   // check for extension
   XEvent_Data * evdata = calloc(1, sizeof(XEvent_Data));
   memcpy(evdata->marker, XEVENT_DATA_MARKER, 4);
   evdata->dpy = XOpenDisplay(NULL);
   if (!evdata->dpy)
      goto bye;

   evdata->screen = DefaultScreen(evdata->dpy);
   evdata->w = RootWindow(evdata->dpy, evdata->screen);

   bool have_rr = XRRQueryExtension(evdata->dpy, &evdata->rr_event_base, &evdata->rr_error_base);
   if (have_rr) {
      int maj = 0;
      int min = 0;
      XRRQueryVersion(evdata->dpy, &maj, &min);
      int version = (maj << 8) | min;
      if (version < 0x0102)
         have_rr = false;
   }
   if (!have_rr) {
      DBGTRC_NOPREFIX(true, DDCA_TRC_NONE, "XRR Extension unavailable");
      goto bye;
   }

   evdata->screen_change_eventno = evdata->rr_event_base + RRScreenChangeNotify;
   evdata->termination_atom = XInternAtom(evdata->dpy, "TERMINATION_MSG", false);
   if (evdata->termination_atom == None)
      goto bye;

   // Create a private window for internal signaling. 
   // It remains unmapped (invisible) but can still receive ClientMessages.
   evdata->msg_win = XCreateSimpleWindow(evdata->dpy, evdata->w, 0, 0, 1, 1, 0, 0, 0);
   if (evdata->msg_win == None)
      goto bye;

   XRRSelectInput(evdata->dpy, evdata->w, RRScreenChangeNotifyMask);
   ok = true;

bye:
   if (!ok) {
      dw_deinit_xevent_screen_change_notification(evdata);
      evdata = NULL;
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "Returning %p", evdata);
   return evdata;
}


//
// Used for non XIfEvent() mode, i.e. terminate_using_x11_event == false
//

/** Checks for an X11 screen change event in the event queue.
 *  If found, all subsequent identical events currently in the queue are flushed.
 *
 *  This function is used when the watch thread is NOT terminated by a user-created
 *  X11 event.
 *
 *  @param evdata         pointer to XEvent_Data struct
 *  @retval true   At least one screen change event was found
 *  @retval false  No screen change event found
 */
bool dw_detect_xevent_screen_change(XEvent_Data *evdata) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "evdata=%p", evdata);
   assert(evdata && memcmp(evdata->marker, XEVENT_DATA_MARKER, 4) == 0);

   bool found = false;
   int extra_flushed = 0;
   XEvent event;

   found = XCheckTypedEvent(evdata->dpy, evdata->screen_change_eventno, &event);
   if (found) {
      SYSLOG2(DDCA_SYSLOG_NOTICE, "X11 Screen change event detected (screen=%d, window=0x%jx, event_type=%d)",
              evdata->screen, (uintmax_t)evdata->w, evdata->screen_change_eventno);
      if (debug)
         DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Received initial screen change event");
      extra_flushed = flush_extra_screen_change_events(evdata->dpy, evdata->screen_change_eventno);
      if (extra_flushed > 0) {
         SYSLOG2(DDCA_SYSLOG_NOTICE, "Flushed %d additional X11 screen change events", extra_flushed);
         if (debug)
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Flushed %d additional events", extra_flushed);
      }
   }

   DBGTRC_RET_BOOL(debug, TRACE_GROUP, found, "Extra events flushed: %d", extra_flushed);
   return found;
}


//
// Used when checking the event queue using XIfEvent()
//

/** Calls XSendEvent to place a termination message into the
 *  event queue.
 *
 *  @param evdata pointer to XEvent_Data struct
 */
void dw_send_x11_termination_message(XEvent_Data * evdata) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "evdata->dpy=%p", evdata->dpy);
   assert(evdata && memcmp(evdata->marker, XEVENT_DATA_MARKER, 4) == 0);

   Display * dpy = evdata->dpy;
   // Display * dpy = XOpenDisplay(NULL);
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "dpy = %p", dpy);
   Window win = evdata->msg_win;
   XEvent evt = {0};

   evt.xclient.type = ClientMessage;
   evt.xclient.send_event = True;
   evt.xclient.display = evdata->dpy;
   evt.xclient.window = win;
   evt.xclient.message_type = evdata->termination_atom;
   evt.xclient.format = 32;

   // Send the client message
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Calling XSendEvent() ...");
   bool ok = XSendEvent(dpy, win, False,
              NoEventMask,
              (XEvent *)&evt);
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "XSendEvent() returned %s", SBOOL(ok));
   XFlush(dpy);

   if (ok)
      DBGTRC_DONE(debug, TRACE_GROUP, "XSendEvent() succeeded");
   else
      DBGTRC_DONE(debug, TRACE_GROUP, "XSendEvent() failed!");
}


/** Predicate function used by XIfEvent()
 *
 *  @param  dsp   X11 display
 *  @param  evt   XEvent to test
 *  @param  arg   pointer to Watch_Displays_Data
 */
Bool dw_is_ddc_event(Display * dsp, XEvent * evt, XPointer arg) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "dsp=%p, evt=%p, arg=%p", dsp, evt, arg);

   bool result = false;
   XEvent_Data * evdata = (XEvent_Data*) arg;

   if (evt->xany.window == evdata->msg_win &&
       evt->type == ClientMessage &&
       evt->xclient.message_type == evdata->termination_atom
      )
   {
      result = true;
      DBGMSG("detected termination msg");
   }
   else if (evt->type == evdata->screen_change_eventno)
   {
      result = true;
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "detected screen change");
   }
   else {
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Ignoring evt->type == %d", evt->type);
   }

   DBGTRC_RET_BOOL(debug, DDCA_TRC_NONE, result, "");
   return result;
}


/** Blocks until either a XRRScreenChangeEvent or ClientMessageEvent is returned
 *
 * @param   evdata pointer to XEvent_Data
 * @return  true  received ScreenChangeNotify event
 *          false received termination event
 */
bool dw_next_X11_event_of_interest(XEvent_Data * evdata) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP,"evdata=%p", evdata);
   assert(evdata && memcmp(evdata->marker, XEVENT_DATA_MARKER, 4) == 0);

   bool result = false;

   XEvent event_return;

   // Blocks until a matching event is found. XIfEvent flushes the output 
   // buffer automatically before blocking.
   XIfEvent(evdata->dpy, &event_return, dw_is_ddc_event, (XPointer) evdata);
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "XIfEvent returned");

   if (event_return.type == ClientMessage &&
       event_return.xclient.message_type ==  evdata->termination_atom )
   {
      DBGMSG("received termination msg");
      result = false;
   }
   else if (event_return.type == evdata->screen_change_eventno) {
      SYSLOG2(DDCA_SYSLOG_NOTICE, "X11 Screen change event detected (screen=%d, window=0x%jx, event_type=%d)",
              evdata->screen, (uintmax_t)evdata->w, evdata->screen_change_eventno);
      if (debug)
         DBGMSG("received screen changed event");
      result = true;

      int extra_flushed = flush_extra_screen_change_events(evdata->dpy, evdata->screen_change_eventno);
      if (extra_flushed > 0) {
         SYSLOG2(DDCA_SYSLOG_NOTICE, "Flushed %d additional X11 screen change events", extra_flushed);
         if (debug)
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Flushed %d additional events", extra_flushed);
      }
   }

   DBGTRC_RET_BOOL(debug, TRACE_GROUP, result, "");
   return result;
}


void init_dw_xevent() {
   RTTI_ADD_FUNC(dw_detect_xevent_screen_change);
   RTTI_ADD_FUNC(dw_init_xevent_screen_change_notification);
   RTTI_ADD_FUNC(dw_next_X11_event_of_interest);
   RTTI_ADD_FUNC(dw_send_x11_termination_message);
   RTTI_ADD_FUNC(dw_is_ddc_event);
}
