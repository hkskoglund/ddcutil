/** @file dbus_util.c
 *
 *  dbus related utilities
 */

// Copyright (C) 2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

/** \cond */
#include <assert.h>
#include <gio/gio.h>
#include <stdatomic.h>
#include <errno.h>
#include <glib.h>
#include <glib-object.h>
#include <inttypes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
/** \endcond */

#include "data_structures.h"
#include "debug_util.h"
#include "report_util.h"
#include "string_util.h"
#include "timestamp.h"

#include "dbus_util.h"


static GPtrArray * prepare_for_sleep_callbacks = NULL;
static GMutex      sleep_callback_mutex;

// GDBus state
static GDBusConnection * dbus_conn = NULL;
static guint             sleep_signal_id = 0;
static GMutex            dbus_state_mutex;


void ldbus_register_prepare_for_sleep_callback(PREPARE_FOR_SLEEP_CALLBACK func) {
   g_mutex_lock(&sleep_callback_mutex);
   generic_register_callback(&prepare_for_sleep_callbacks, func);
   g_mutex_unlock(&sleep_callback_mutex);
}


void ldbus_unregister_prepare_for_sleep_callback(PREPARE_FOR_SLEEP_CALLBACK func) {
   g_mutex_lock(&sleep_callback_mutex);
   generic_unregister_callback(prepare_for_sleep_callbacks, func);
   g_mutex_unlock(&sleep_callback_mutex);
}

static void invoke_prepare_for_sleep_callbacks(bool preparing) {
   g_mutex_lock(&sleep_callback_mutex);
   if (prepare_for_sleep_callbacks) {
      for (guint ndx = 0; ndx < prepare_for_sleep_callbacks->len; ndx++) {
         PREPARE_FOR_SLEEP_CALLBACK func =
               g_ptr_array_index(prepare_for_sleep_callbacks, ndx);
         func(preparing);
      }
   }
   g_mutex_unlock(&sleep_callback_mutex);
}

static void dbgrpt_GDBusMessage(GDBusMessage* msg, int depth) {
   int d0 = depth;
   int d1 = depth+1;
   rpt_vstring(d0,"Message type: %d", g_dbus_message_get_message_type(msg));   // SIGNAL, METHOD_CALL, etc
   rpt_vstring(d1,"sender:    %s", g_dbus_message_get_sender(msg));    // org.freedesktop.login1
   rpt_vstring(d1,"interface: %s", g_dbus_message_get_interface(msg)); // org.freedesktop.login1.Manager
   rpt_vstring(d1,"member:    %s", g_dbus_message_get_member(msg));    // PrepareForSleep
   rpt_vstring(d1,"path:      %s", g_dbus_message_get_path(msg));      // /org/freedesktop/login1
}

static _Atomic bool quit_sleep_watch_thread = false;
static _Atomic uint64_t last_prepare_for_sleep_ns = 0;
static _Atomic uint64_t last_resume_from_sleep_ns = 0;


static void ldbus_elapsed_since_resume_from_sleep_mark_start(void) {
   bool debug = false;

   // Setting these to 0 ensures that ddcutil does not enforce an artificial post-resume delay 
   // on program startup, while resetting any state from a previous thread execution.
   last_resume_from_sleep_ns = last_prepare_for_sleep_ns = 0;

   DBGF(debug, "Executed.  set last_resume_from_sleep_ns = last_prepare_for_sleep_ns = 0");
}


/** Returns the number of nanoseconds since the most
 *  recent return from sleep message.
 *
 *  @return number of nanoseconds, UINT64_MAX if
 *          no return from sleep has occurred.
 */
uint64_t ldbus_elapsed_since_resume_from_sleep_ns(void) {
   bool debug = false;

   uint64_t elapsed_ns = UINT64_MAX;
   if (last_resume_from_sleep_ns != 0)
      elapsed_ns = cur_monotonic_nanosec() - last_resume_from_sleep_ns;

   // DBGF(debug, "Initial elapsed_ns = %"PRIu64" , last_resumed_from_sleep_ns=%"PRIu64,
   //       elapsed_ns, last_resume_from_sleep_ns);

   DBGF(debug,
         "last_resume_from_sleep_ns=%"PRIu64", Returning %"PRIu64" ns = %"PRIu64" ms",
         last_resume_from_sleep_ns, elapsed_ns, NANOS2MILLIS(elapsed_ns));
   return elapsed_ns;
}

/** GDBus Signal Callback for PrepareForSleep */
static void
on_prepare_for_sleep(GDBusConnection *connection,
                     const gchar     *sender_name,
                     const gchar     *object_path,
                     const gchar     *interface_name,
                     const gchar     *signal_name,
                     GVariant        *parameters,
                     gpointer         user_data)
{
   (void)connection;
   (void)sender_name;
   (void)object_path;
   (void)interface_name;
   (void)signal_name;
   (void)user_data;
   bool debug = false;
   gboolean preparing;

   g_variant_get(parameters, "(b)", &preparing);
   DBGF(debug, "PrepareForSleep: %s", preparing ? "true (prepare)" : "false (resume)");

   uint64_t mono_ns = cur_monotonic_nanosec();
   if (preparing) {
      last_prepare_for_sleep_ns = mono_ns;
      last_resume_from_sleep_ns = 0;
   }
   else {
      last_resume_from_sleep_ns = mono_ns;
      last_prepare_for_sleep_ns = 0;
   }

   if (debug) {
      char *s = g_strdup_printf("Set %s = %" PRIu64 " millisec", 
                                (preparing) ? "true (prepare)" : "false (resume)",
                                NANOS2MILLIS(mono_ns));
      syslog(LOG_INFO, "%s", s);
      free(s);
   }
   invoke_prepare_for_sleep_callbacks(preparing);
}

bool ldbus_start_sleep_watch_thread(void) {
   bool debug = false;
   DBGF(debug, "Starting");

   g_mutex_lock(&dbus_state_mutex);
   if (dbus_conn) {
      g_mutex_unlock(&dbus_state_mutex);
      return true; // Already started
   }

   GError *error = NULL;
   bool ok = true;

   dbus_conn = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &error);
   if (!dbus_conn) {
      syslog(LOG_ERR, "GDBus error: %s", error->message);
      g_error_free(error);
      ok = false;
      goto bye;
   }

   sleep_signal_id = g_dbus_connection_signal_subscribe(
                        dbus_conn,
                        "org.freedesktop.login1",
                        "org.freedesktop.login1.Manager",
                        "PrepareForSleep",
                        "/org/freedesktop/login1",
                        NULL,
                        G_DBUS_SIGNAL_FLAGS_NONE,
                        on_prepare_for_sleep,
                        NULL, NULL);

   ldbus_elapsed_since_resume_from_sleep_mark_start();
   DBGF(debug, "Subscribed to PrepareForSleep signal (ID: %u)", sleep_signal_id);

bye:
   g_mutex_unlock(&dbus_state_mutex);
   DBGF(debug, "Done.  Returning %s", SBOOL(ok));
   return ok;
}


void ldbus_stop_sleep_watch_thread(bool wait) {
   bool debug = false;
   DBGF(debug, "Starting (wait=%s)...", sbool(wait));

   g_mutex_lock(&dbus_state_mutex);
   if (dbus_conn) {
      if (sleep_signal_id > 0) {
         g_dbus_connection_signal_unsubscribe(dbus_conn, sleep_signal_id);
         sleep_signal_id = 0;
      }
      // Unref the connection. GDBus handles its own worker thread teardown automatically.
      g_object_unref(dbus_conn);
      dbus_conn = NULL;
   }
   g_mutex_unlock(&dbus_state_mutex);

   quit_sleep_watch_thread = true; // Still used by other modules as a flag

   DBGF(debug, "Done");
}
