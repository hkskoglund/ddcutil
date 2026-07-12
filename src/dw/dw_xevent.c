/** @file dw_xevent.c */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include <stdbool.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>
#include <poll.h>

#include "util/report_util.h"
#include <string.h>
#include <assert.h>

#include "base/core.h"
#include "base/rtti.h"
#include "base/sleep.h"
#include "base/i2c_bus_base.h"

#include "dw_common.h"

#include "dw_xevent.h"

static const DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_CONN;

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
   rpt_vstring(d1, "rr_notify_eventno:     %d",  evdata->rr_notify_eventno);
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
XEvent_Data * dw_init_xevent_screen_change_notification(void) {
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

   evdata->rr_notify_eventno = evdata->rr_event_base + RRNotify;
   evdata->termination_atom = XInternAtom(evdata->dpy, "TERMINATION_MSG", false);
   if (evdata->termination_atom == None) {
      SYSLOG2(DDCA_SYSLOG_NOTICE, "%s: XInternAtom failed for TERMINATION_MSG", __func__);
      goto bye;
   }

   // Create a private window for internal signaling. 
   // It remains unmapped (invisible) but can still receive ClientMessages.
   evdata->msg_win = XCreateSimpleWindow(evdata->dpy, evdata->w, 0, 0, 1, 1, 0, 0, 0);
   if (evdata->msg_win == None) {
      SYSLOG2(DDCA_SYSLOG_NOTICE, "%s: XCreateSimpleWindow failed", __func__);
      goto bye;
   }

   XRRSelectInput(evdata->dpy, evdata->w, RROutputChangeNotifyMask);
   ok = true;

bye:
   if (!ok) {
      dw_deinit_xevent_screen_change_notification(evdata);
      evdata = NULL;
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "Returning %p", evdata);
   return evdata;
}

/** Checks if a sysfs DRM connector name matches an X11 output name.
 *
 *  @param sysfs_name  Full name from /sys (e.g., "card0-DP-1")
 *  @param x11_name    Short name from Xrandr (e.g., "DP-1")
 *  @retval true       They match
 */
static bool connector_names_match(const char *sysfs_name, const char *x11_name) {
   if (!sysfs_name || !x11_name) return false;
   if (strcmp(sysfs_name, x11_name) == 0) return true;

   // Check if sysfs_name ends with "-" + x11_name (e.g. card0-DP-1 matches DP-1)
   size_t slen = strlen(sysfs_name);
   size_t xlen = strlen(x11_name);
   if (slen > xlen) {
      if (sysfs_name[slen - xlen - 1] == '-' &&
          strcmp(sysfs_name + slen - xlen, x11_name) == 0) {
         return true;
      }
   }
   return false;
}

//
// Used for non XIfEvent() mode, i.e. terminate_using_x11_event == false
//

/** Checks for X11 screen change events in the event queue.
 *  Identifies affected buses by mapping output names to DRM connectors.
 *
 *  @param evdata  pointer to XEvent_Data struct
 *  @return GArray of bus numbers (int) if events found, NULL if no events.
 *          Returns an empty GArray if events were found but no buses identified.
 *          The caller is responsible for freeing the array.
 */
GArray * dw_detect_xevent_screen_change(XEvent_Data *evdata) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "evdata=%p", evdata);
   assert(evdata && memcmp(evdata->marker, XEVENT_DATA_MARKER, 4) == 0);

   GArray * busnos = NULL;
   bool event_found = false;
   int notify_processed = 0;
   XEvent event;
   RROutput first_output = None;
   int first_busno = -1;
   bool multiple_outputs = false;

   // Process all pending modern notify events to capture monitor details.
   while (XCheckTypedEvent(evdata->dpy, evdata->rr_notify_eventno, &event)) {
      event_found = true;
      notify_processed++;
      XRRNotifyEvent *ne = (XRRNotifyEvent *)&event;
      if (ne->subtype == RRNotify_OutputChange) {
         XRROutputChangeNotifyEvent *oe = (XRROutputChangeNotifyEvent *)ne;
         if (first_output == None) {
            first_output = oe->output;

            XRRScreenResources *res = XRRGetScreenResourcesCurrent(evdata->dpy, evdata->w);
            XRROutputInfo *oi = XRRGetOutputInfo(evdata->dpy, res, oe->output);

            const char *conn_status = (oe->connection == RR_Connected) ? "Connected" : "Disconnected";
            SYSLOG2(DDCA_SYSLOG_NOTICE, "X11 Output change detected: %s (status: %s)", oi->name, conn_status);

            g_mutex_lock(&all_i2c_buses_mutex);
            if (all_i2c_buses) {
               for (int i = 0; i < (int)all_i2c_buses->len; i++) {
                  I2C_Bus_Info *bi = g_ptr_array_index(all_i2c_buses, i);
                  if (connector_names_match(bi->drm_connector_name, oi->name)) {
                     first_busno = bi->busno;
                     break;
                  }
               }
            }
            g_mutex_unlock(&all_i2c_buses_mutex);

            XRRFreeOutputInfo(oi);
            XRRFreeScreenResources(res);
         } else if (oe->output != first_output) {
            multiple_outputs = true;
         }
      }
   }

   if (event_found) {
      busnos = g_array_new(FALSE, FALSE, sizeof(int));
      if (first_busno != -1 && !multiple_outputs) {
         g_array_append_val(busnos, first_busno);
      }
   }

   DBGTRC_RET_BOOL(debug, TRACE_GROUP, busnos != NULL, "Identify buses: %u", busnos ? busnos->len : 0);
   return busnos;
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
static Bool dw_is_ddc_event(Display * dsp, XEvent * evt, XPointer arg) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "dsp=%p, evt=%p, arg=%p", dsp, evt, arg);

   bool result = false;
   XEvent_Data * evdata = (XEvent_Data*)(void*) arg;

   if (evt->xany.window == evdata->msg_win &&
       evt->type == ClientMessage &&
       evt->xclient.message_type == evdata->termination_atom
      )
   {
      result = true;
      DBGMSG("detected termination msg");
   }
   else if (evt->type == evdata->rr_notify_eventno)
   {
      result = true;
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "detected RandR notify event");
   }
   else {
      DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Ignoring evt->type == %d", evt->type);
   }

   DBGTRC_RET_BOOL(debug, DDCA_TRC_NONE, result, "");
   return result;
}


/** Blocks until either a XRRScreenChangeEvent or ClientMessageEvent is returned
 *
 * @param   ctx    pointer to DW_Context
 * @param   evdata pointer to XEvent_Data
 * @return  true  received ScreenChangeNotify event
 *          false received termination event
 */
bool dw_next_X11_event_of_interest(DW_Context * ctx, XEvent_Data * evdata) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "ctx=%p, evdata=%p", ctx, evdata);
   assert(evdata && memcmp(evdata->marker, XEVENT_DATA_MARKER, 4) == 0);

   bool result = false;
   XEvent event_return;

   // Use a non-blocking check combined with a cancellable wait to avoid 
   // thread blocking during shutdown.
   while (true) {
      if (XCheckIfEvent(evdata->dpy, &event_return, dw_is_ddc_event, (XPointer) evdata)) {
         break;
      }
      if (!dw_xevent_wait(ctx, evdata, -1)) {
         if (ctx->watch_cancellable && g_cancellable_is_cancelled(ctx->watch_cancellable)) {
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Wait interrupted by cancellation");
            return false;
         }
      }
      // If dw_xevent_wait returned true but XCheckIfEvent failed, it means 
      // there's an event we don't care about. Since this is a private 
      // connection, we can discard it to avoid a busy loop.
      if (XPending(evdata->dpy) > 0) {
         XEvent ignored;
         XNextEvent(evdata->dpy, &ignored);
      }
   }
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "Event of interest found");

   if (event_return.type == ClientMessage &&
       event_return.xclient.message_type ==  evdata->termination_atom )
   {
      DBGMSG("received termination msg");
      result = false;
   }
   else {
      // PRIORITY: Pull and process all modern notify events first
      XEvent event = event_return;
      RROutput first_output = None;

      do {
         if (event.type == evdata->rr_notify_eventno) {
            XRRNotifyEvent *ne = (XRRNotifyEvent *)&event;
            if (ne->subtype == RRNotify_OutputChange) {
               XRROutputChangeNotifyEvent *oe = (XRROutputChangeNotifyEvent *)ne;
               if (first_output == None) {
                  first_output = oe->output;

                  XRRScreenResources *res = XRRGetScreenResourcesCurrent(evdata->dpy, evdata->w);
                  XRROutputInfo *oi = XRRGetOutputInfo(evdata->dpy, res, oe->output);

                  const char *conn = (oe->connection == RR_Connected) ? "Connected" : "Disconnected";
                  SYSLOG2(DDCA_SYSLOG_NOTICE, "X11 Output change event: monitor=%s, output_id=0x%lx, status=%s",
                          oi->name, (unsigned long)oe->output, conn);

                  XRRFreeOutputInfo(oi);
                  XRRFreeScreenResources(res);
                  result = true;
               }
            }
         }
      } while (XCheckTypedEvent(evdata->dpy, evdata->rr_notify_eventno, &event));
   }

   DBGTRC_RET_BOOL(debug, TRACE_GROUP, result, "");
   return result;
}

/** Waits for an X11 event or timeout.
 *
 *  @param evdata pointer to XEvent_Data
 *  @param timeout_ms timeout in milliseconds
 *  @retval true events are available
 *  @retval false timed out
 */
bool dw_xevent_wait(DW_Context * ctx, XEvent_Data * evdata, int timeout_ms) {
   if (XPending(evdata->dpy) > 0)
      return true;

   GPollFD fds[2] = {0};
   int nfds = 0;

   fds[nfds].fd = ConnectionNumber(evdata->dpy);
   fds[nfds].events = G_IO_IN;
   nfds++;

   if (ctx->watch_cancellable && g_cancellable_make_pollfd(ctx->watch_cancellable, &fds[nfds])) {
      nfds++;
   }

   // Use g_poll() which is designed to work with GPollFD and GCancellable
   int rc = g_poll(fds, nfds, timeout_ms);
   return (rc > 0 && (fds[0].revents & G_IO_IN));
}


void init_dw_xevent(void) {
   RTTI_ADD_FUNC(dw_detect_xevent_screen_change);
   RTTI_ADD_FUNC(dw_init_xevent_screen_change_notification);
   RTTI_ADD_FUNC(dw_next_X11_event_of_interest);
   RTTI_ADD_FUNC(dw_send_x11_termination_message);
   RTTI_ADD_FUNC(dw_is_ddc_event);
}
