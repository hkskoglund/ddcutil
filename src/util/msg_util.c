#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

/** @file msg_util.c
 *
 *  Creates standardized prefix (time, thread, etc.) for messages,
 *  and maintains a stack of the names of traced functions.
 */

// Copyright (C) 2024-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include <assert.h>
#include <stdbool.h>
#include <glib-2.0/glib.h>
#include <inttypes.h>
#include <stdio.h>
#include <syslog.h>
#include <time.h>

#include "common_inlines.h"
#include "common_printf_formats.h"
#include "glib_util.h"
#include "timestamp.h"
#include "traced_function_stack.h"

#include "msg_util.h"

bool dbgtrc_show_time      =  false;  ///< include elapsed time in debug/trace output
bool dbgtrc_show_wall_time =  false;  ///< include wall time in debug/trace output
bool dbgtrc_show_thread_id =  false;  ///< include thread id in debug/trace output
bool dbgtrc_show_process_id = false;  ///< include process id in debug/trace output
bool dbgtrc_trace_to_syslog_only = false; ///< send trace output only to system log
bool dbgtrc_trace_to_syslog = false;
bool stdout_stderr_redirected = false;

bool __thread msg_decoration_suspended = false;

#define APPEND_FMT(...)                                                \
   do {                                                                \
      if (limit <= 1)                                                  \
         break;                                                        \
                                                                       \
      int len = g_snprintf(p, limit, __VA_ARGS__);                     \
                                                                       \
      if (len < 0)                                                     \
         return buf;                                                   \
                                                                       \
      size_t written = (size_t) len;                                   \
                                                                       \
      if (written >= limit)                                            \
         written = limit - 1;                                          \
                                                                       \
      p     += written;                                                \
      limit -= written;                                                \
   } while (0)


/** Creates a message prefix.  Depending on settings and destination this
 *  prefix may include:
 *  - process id
 *  - thread id
 *  - wall time
 *  - elapsed time since program start
 *  - function name
 *
 *  @param buf          buffer in which to return string
 *  @param bufsz        buffer size
 *  @param dest_syslog  message destination is the system log
 */
char * get_msg_decoration(char * buf, guint bufsz, bool dest_syslog)
{
   if (!buf || bufsz == 0)
      return buf;

   buf[0] = '\0';

   if (msg_decoration_suspended)
      return buf;

   char   *p     = buf;
   size_t  limit = (size_t) bufsz;

   /*
    * Process id
    */
   if (!dest_syslog && dbgtrc_show_process_id)
      APPEND_FMT(PRItid " ", (intmax_t) pid());

   /*
    * Thread id
    */
   if (dest_syslog || dbgtrc_show_thread_id)
      APPEND_FMT(PRItid " ", (intmax_t) tid());

   /*
    * Wall clock time
    */
   if (!dest_syslog && dbgtrc_show_wall_time)
      APPEND_FMT("[%s] ", formatted_wall_time());

   /*
    * Elapsed time
    */
   if (dbgtrc_show_time)
      APPEND_FMT("[%s] ", formatted_elapsed_time_t(6));

   /*
    * Current traced function
    */
   if (traced_function_stack_enabled) {
      char *func = peek_traced_function();

      if (func)
         APPEND_FMT("(%-30.30s) ", func);
   }

   /*
    * Remove trailing space
    */
   if (p > buf && *(p - 1) == ' ')
      *(p - 1) = '\0';

   return buf;
}


/** Returns the wall time as a formatted string.
 *
 *  The string is built in a thread specific private buffer.  The returned
 *  string is valid until the next call of this function in the same thread.
 *
 *  @return formatted wall time
 */
char * formatted_wall_time() {
   static GPrivate  formatted_wall_time_key = G_PRIVATE_INIT(g_free);
   char * time_buf = get_thread_fixed_buffer(&formatted_wall_time_key, 40);

   time_t epoch_seconds = time(NULL);
   struct tm broken_down_time;
   localtime_r(&epoch_seconds, &broken_down_time);

   if (strftime(time_buf, 40, "%b %d %T", &broken_down_time) == 0)
      time_buf[0] = '\0';

   // printf("(%s) |%s|\n", __func__, time_buf);
   return time_buf;
}
