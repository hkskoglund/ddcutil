/** @file api_base.c
 *
 *  C API base functions.
 */

// Copyright (C) 2015-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

#include <dlfcn.h>     // _GNU_SOURCE for dladdr()
#include <errno.h>
#include <glib-2.0/glib.h>
#include <signal.h>
#include <string.h>
#include <stdatomic.h>
#include <syslog.h>
#include <unistd.h>

#include "public/ddcutil_c_api.h"

#include "util/ddcutil_config_file.h"
#include "util/dbus_util.h"
#include "util/debug_util.h"
#include "util/file_util.h"
#include "util/msg_util.h"
#include "util/regex_util.h"
#include "util/report_util.h"
#include "util/sysfs_filter_functions.h"
#include "util/traced_function_stack.h"
#include "util/xdg_util.h"

#include "base/base_services.h"
#include "base/build_info.h"
#include "base/build_timestamp.h"
#include "base/core_per_thread_settings.h"
#include "base/display_lock.h"
#include "base/core.h"
#include "base/dsa2.h"
#include "base/dw_base.h"
#include "base/parms.h"
#include "base/per_display_data.h"
#include "base/per_thread_data.h"
#include "base/rtti.h"
#include "base/trace_control.h"
#include "base/tuned_sleep.h"

#include "cmdline/cmd_parser.h"
#include "cmdline/parsed_cmd.h"

#include "sysfs/sysfs_base.h"

#include "i2c/i2c_bus_core.h"   // for testing watch_devices
#include "i2c/i2c_execute.h"    // for i2c_set_addr()

#include "ddc/ddc_common_init.h"
#include "ddc/ddc_displays.h"
#include "ddc/ddc_multi_part_io.h"
#include "ddc/ddc_packet_io.h"
#include "ddc/ddc_serialize.h"
#include "ddc/ddc_services.h"
#include "ddc/ddc_try_data.h"
#include "ddc/ddc_vcp.h"

#ifdef WATCH_DISPLAYS
#include "dw/dw_common.h"
#include "dw/dw_main.h"
#include "dw/dw_services.h"
#include "dw/dw_status_events.h"
#endif

#include "libmain/api_base_internal.h"
#include "libmain/api_error_info_internal.h"
#include "libmain/api_services_internal.h"

//
// Forward Declarations
//

void init_api_base();

//
// Globals
//

/** 
 * Current state of the library. 
 * 
 * Invariant: active_calls_mutex must be held when accessing or modifying 
 * this value to ensure atomic state transitions.
 */
Library_State library_state = LIB_STATE_UNINITIALIZED;

static _Atomic bool client_opened_syslog = false;
static _Atomic bool enable_init_msgs = false;
static _Atomic bool trace_output_pushed = false;
static _Atomic(FILE *) flog = NULL;
static _Atomic DDCA_Stats_Type requested_stats = 0;
static _Atomic bool per_display_stats = false;
static _Atomic bool dsa_detail_stats;
static int    active_calls = 0;
static int    max_active_calls = 0;
static GMutex active_calls_mutex;
static GCond  active_calls_cond;

static bool api_init_services_completed = false;
static bool api_init_tracing_completed = false;
#ifdef WATCH_DISPLAYS
static bool api_init_watch_thread_started = false;
#endif


//
// Precondition Failure
//

DDCI_Api_Precondition_Failure_Mode api_failure_mode = DDCI_PRECOND_STDERR_RETURN;

//
// Library Build Information
//

DDCA_Ddcutil_Version_Spec
ddca_ddcutil_version(void) {
   static DDCA_Ddcutil_Version_Spec vspec;
   static gsize vspec_init = 0;

   if (g_once_init_enter(&vspec_init)) {
      vspec = (DDCA_Ddcutil_Version_Spec){255, 255, 255};
      int ct = sscanf(get_base_ddcutil_version(), "%hhu.%hhu.%hhu", 
                      &vspec.major, &vspec.minor, &vspec.micro);
      g_warn_if_fail(ct == 3);
      g_once_init_leave(&vspec_init, 1);
   }
   return vspec;
}


/**  Returns the ddcutil version as a string in the form "major.minor.micro".
 *
 */
const char *
ddca_ddcutil_version_string(void) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   const char * result = get_base_ddcutil_version();
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", result);
   return result;
}


// Returns the full ddcutil version as a string that may be suffixed with an extension
const char *
ddca_ddcutil_extended_version_string(void) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   const char * result = get_full_ddcutil_version();
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", result);
   return result;
}

// Alternative to individual ddca_built_with...() functions.
// conciseness vs documentability
// how to document bits?   should doxygen doc be in header instead?

DDCA_Build_Option_Flags
ddca_build_options(void) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   uint8_t result = 0x00;
#ifdef ENABLE_USB
         result |= DDCA_BUILT_WITH_USB;
#endif
#ifdef FAILSIM_ENABLED
         result |= DDCA_BUILT_WITH_FAILSIM;
#endif
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning 0x%02x", result);
   return result;
}


const char *
ddci_libddcutil_filename(void) {
   static char fullname[PATH_MAX];
   static char * p = NULL;
   static gsize filename_init = 0;
   if (g_once_init_enter(&filename_init)) {
      Dl_info info = {NULL,NULL,NULL,NULL};
      if (dladdr(ddca_build_options, &info) != 0 && info.dli_fname != NULL) {
         p = realpath(info.dli_fname, fullname);
         g_warn_if_fail(p == fullname);
      }
      g_once_init_leave(&filename_init, 1);
   }
   return p;
}


const char *
ddca_libddcutil_filename(void) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   const char * result = ddci_libddcutil_filename();
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", result);
   return result;
}


bool increment_active_api_calls(const char * funcname) {
   bool debug = false;

   bool result = true;
   g_mutex_lock(&active_calls_mutex);
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "funcname=%s, active_calls=%d", funcname, active_calls);
   if (library_state != LIB_STATE_RUNNING)
      result = false;
   else {
      active_calls++;
      max_active_calls = MAX(max_active_calls, active_calls);
   }
   g_mutex_unlock(&active_calls_mutex);

   DBGTRC_DONE(debug, DDCA_TRC_NONE, "funcname=%s, returning %s", funcname, SBOOL(result));
   return result;
}


void decrement_active_api_calls(const char * funcname) {
   bool debug = false;

   bool oops = false;
   g_mutex_lock(&active_calls_mutex);
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "funcname=%s, active_calls=%d", funcname, active_calls);
   if (active_calls > 0) {
      active_calls--;
      if (active_calls == 0)
         g_cond_broadcast(&active_calls_cond);
   }
   else {
      oops = true;
   }
   g_mutex_unlock(&active_calls_mutex);
   if (oops) {
      MSG_W_SYSLOG(DDCA_SYSLOG_ERROR, "Unmatched active call ct in %s", funcname);
   }

   DBGTRC_DONE(debug, DDCA_TRC_NONE, "funcname=%s, oops=%s", funcname, SBOOL(oops));
}


/** Quiesce the API.
 *
 *  When quiesced, API calls that can affect monitor state terminate
 *  immediately with status DDCRC_QUIESCED.
 *
 *  This function waits at most QUEESCE_POLL_MAX_MILLISEC miliseconds
 *  (defined in parms.h) for outstanding API calls to complete.
 *  If calls are still outstanding, an error messages is written to the
 *  system log, but this does not prevent queiescing,
 */
void quiesce_api() {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_API, "");

   SYSLOG2(DDCA_SYSLOG_NOTICE, "Quiescing libddcutil API...");
   bool timeout_occurred = false;
   gint64 start_time = g_get_monotonic_time();
   int final_active_calls = 0; // To capture active_calls safely

   g_mutex_lock(&active_calls_mutex);
   if (library_state != LIB_STATE_RUNNING) {
      g_mutex_unlock(&active_calls_mutex);
      return;
   }
   library_state = LIB_STATE_QUIESCING;

   if (active_calls > 0) {
      gint64 end_time = start_time + (QUIESCE_POLL_MAX_MILLISEC * G_TIME_SPAN_MILLISECOND);
      while (active_calls > 0) {
         if (!g_cond_wait_until(&active_calls_cond, &active_calls_mutex, end_time)) {
            timeout_occurred = true;
            break;
         }
      }
   }
   final_active_calls = active_calls; // Capture value while mutex is held
   g_mutex_unlock(&active_calls_mutex);

   if (timeout_occurred) {
      MSG_W_SYSLOG(DDCA_SYSLOG_ERROR,
            "Error quiescing libddcutil API. %d active API calls outstanding.", final_active_calls);
   }
   else {
      SYSLOG2(DDCA_SYSLOG_NOTICE, "Quiesce libddcutil API complete");
   }

   DBGTRC_DONE(debug, DDCA_TRC_API,
         "Terminating with %d active API calls outstanding. Waited %d millisec",
         final_active_calls, (int)((g_get_monotonic_time() - start_time) / 1000));
}


/** Unquiesce the API.
 */
void unquiesce_api() {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_API, "");

   SYSLOG2(DDCA_SYSLOG_NOTICE, "Unquiescing libddcutil API...");
   g_mutex_lock(&active_calls_mutex);
   if (library_state == LIB_STATE_QUIESCING)
      library_state = LIB_STATE_RUNNING;
   g_mutex_unlock(&active_calls_mutex);

   DBGTRC_DONE(debug, DDCA_TRC_API, "");
}



Error_Info* perform_parse(
      int     new_argc,
      char ** new_argv,
      const char *  combined,
      Parsed_Cmd ** parsed_cmd_loc)
{
   GPtrArray * errmsgs = g_ptr_array_new_with_free_func(g_free);
   bool debug = false;

   Error_Info * result = NULL;
   DBGF(debug, "Calling parse_command(), errmsgs=%p\n", errmsgs);
   *parsed_cmd_loc = parse_command(new_argc, new_argv, MODE_LIBDDCUTIL, errmsgs);
   DBGF(debug, "*parsed_cmd_loc=%p, errmsgs->len=%d", *parsed_cmd_loc, errmsgs->len);
   ASSERT_IFF(*parsed_cmd_loc, errmsgs->len == 0);
   if (!*parsed_cmd_loc) {
      if (test_emit_syslog(DDCA_SYSLOG_ERROR)) {
         syslog(LOG_ERR, "Invalid option string: %s",  combined);
         for (int ndx = 0; ndx < errmsgs->len; ndx++) {
             char * msg =  g_ptr_array_index(errmsgs,ndx);
             syslog(LOG_ERR, "%s", msg);
         }
      }
      result = ERRINFO_NEW(DDCRC_INVALID_CONFIG_FILE, "Invalid option string: %s",  combined);
      for (int ndx = 0; ndx < errmsgs->len; ndx++) {
         char * msg =  g_ptr_array_index(errmsgs, ndx);
         errinfo_add_cause(result, errinfo_new(DDCRC_INVALID_CONFIG_FILE, __func__, msg));
      }
   }
   else {
      if (debug)
         dbgrpt_parsed_cmd(*parsed_cmd_loc, 1);
   }
   g_ptr_array_free(errmsgs, true);
   ASSERT_IFF(*parsed_cmd_loc, !result);
   return result;

}


static inline void emit_parse_info_msg(const char * msg, GPtrArray* infomsgs) {
   if (infomsgs)
      g_ptr_array_add(infomsgs, g_strdup_printf("%s%s", "libddcutil: ", msg));
   SYSLOG2(DDCA_SYSLOG_NOTICE,"%s", msg);
}


//
// Initialization
//
static Error_Info *
get_parsed_libmain_config(const char * libopts_string,
                          bool         disable_config_file,
                          GPtrArray*   infomsgs,
                          Parsed_Cmd** parsed_cmd_loc)
{
   bool debug = false;
   DBGF(debug, "Starting. disable_config_file = %s, libopts_string = %s",
               sbool(disable_config_file), libopts_string);

   char * msg = g_strdup_printf("Options passed from client: %s",
                                (libopts_string) ? libopts_string : "");
   emit_parse_info_msg(msg, infomsgs);
   free(msg);

   Error_Info * result = NULL;
   *parsed_cmd_loc = NULL;

   char ** libopts_tokens = NULL;
   int libopts_token_ct = 0;
   if (libopts_string) {
      libopts_token_ct = tokenize_options_line(libopts_string, &libopts_tokens);
      DBGF(debug, "libopts_token_ct = %d, libopts_tokens=%p:", libopts_token_ct,libopts_tokens);
      if (debug)
         ntsa_show(libopts_tokens);
   }
   Null_Terminated_String_Array cmd_name_array = calloc(2 + libopts_token_ct, sizeof(char*));
   cmd_name_array[0] = strdup("libddcutil");   // so libddcutil not a special case for parser
   int ndx = 0;
   for (; ndx < libopts_token_ct; ndx++)
      cmd_name_array[ndx+1] = g_strdup(libopts_tokens[ndx]);
   cmd_name_array[ndx+1] = NULL;
   ntsa_free(libopts_tokens,true);

   DBGF(debug, "cmd_name_array=%p, cmd_name_array[1]=%p -> %s",
                cmd_name_array, cmd_name_array[0], cmd_name_array[0]);

   char ** new_argv = NULL;
   int     new_argc = 0;
   char *  untokenized_option_string = NULL;

   if (disable_config_file) {
      DBGF(debug, "config file disabled");
      new_argv = ntsa_copy(cmd_name_array, true);
      new_argc = ntsa_length(cmd_name_array);
      ntsa_free(cmd_name_array, true);
   }
   else {
      GPtrArray * errmsgs = g_ptr_array_new_with_free_func(g_free);
      char *  config_fn = NULL;
      DBGF(debug, "Calling apply_config_file()...");
      int apply_config_rc = apply_config_file(
                                    "libddcutil",  // use this section of config file
                                    ntsa_length(cmd_name_array), cmd_name_array,
                                    &new_argc,
                                    &new_argv,
                                    &untokenized_option_string,
                                    &config_fn,
                                    errmsgs);
      ntsa_free(cmd_name_array, true);
      assert(apply_config_rc <= 0);
      ASSERT_IFF(apply_config_rc == 0, errmsgs->len == 0);

      DBGF(debug, "apply_config_file() returned: %d (%s), new_argc=%d, new_argv=%p:",
                  apply_config_rc, psc_desc(apply_config_rc), new_argc, new_argv);

      if (apply_config_rc == -EBADMSG) {
         result = errinfo_new(DDCRC_INVALID_CONFIG_FILE, __func__,
                              "Error(s) processing configuration file: %s", config_fn);
         for (int ndx = 0; ndx < errmsgs->len; ndx++) {
            errinfo_add_cause(result,
                  errinfo_new(DDCRC_INVALID_CONFIG_FILE, __func__, g_ptr_array_index(errmsgs, ndx)));
         }

      }
      else if (apply_config_rc < 0) {
         result = errinfo_new(apply_config_rc, __func__,
                     "Unexpected error reading configuration file: %s", psc_desc(apply_config_rc));
      }
      else {
         assert( new_argc == ntsa_length(new_argv) );
         if (debug)
            ntsa_show(new_argv);

         if (untokenized_option_string && strlen(untokenized_option_string) > 0) {
            char * msg = g_strdup_printf("Using options from %s: %s",
                                         config_fn, untokenized_option_string);
            emit_parse_info_msg(msg, infomsgs);
            free(msg);
         }
      }
      g_ptr_array_free(errmsgs, true);
      free(config_fn);
   }

   if (!result) {   // if no errors
      assert(new_argc >= 1);
      char * combined = strjoin((const char**)(new_argv+1), new_argc, " ");
      char * msg = g_strdup_printf("Applying combined libddcutil options: %s", combined);
      emit_parse_info_msg(msg, infomsgs);
      free(msg);

      result = perform_parse(new_argc, new_argv, combined, parsed_cmd_loc);
      ntsa_free(new_argv, true);
      free(combined);
      free(untokenized_option_string);
   }

   DBGF(debug, "Done.     *parsed_cmd_loc=%p. Returning %s",
              *parsed_cmd_loc, errinfo_summary(result));

   ASSERT_IFF(*parsed_cmd_loc, !result);
   return result;
}

/** Initializes the ddcutil library module.
 *
 *  Called automatically when the shared library is loaded.
 */
void  __attribute__ ((constructor))
_libddcutil_constructor(void) {
   bool debug = false;
   char * s = getenv("DDCUTIL_DEBUG_LIBINIT");
   if (s && strlen(s) > 0)
      debug = true;

   init_api_base();         // registers functions in RTTI table and inits basic mutexes
   DBGF(debug, "libddcutil constructor complete (basic RTTI only).");
}


//
// Profiling
//

void profiling_enable(bool enabled) {
   ptd_api_profiling_enabled = enabled;
}

void profiling_reset() {
   ptd_profile_reset_all_stats();
}

void profile_start_call(const void * func) {
   ptd_profile_function_start(func);
}

void profile_end_call(const void * func) {
   ptd_profile_function_end(func);
}

void profile_report(FILE * dest, bool by_thread) {
   if (dest) {
      rpt_push_output_dest(dest);
   }
   if (by_thread)
      ptd_profile_report_all_threads(0);
   ptd_profile_report_stats_summary(0);
   if (dest) {
      rpt_pop_output_dest();
   }
}


//
// Tracing
//

/** Collects all output that normally goes to the terminal and appends it in
 *  the specified file. The file is created if it does not already exist.
 *
 *  @param  library_trace_file  file in which to store the output.
 *  @param  debug               if true, issue debug messages
 *
 *  If the file name is not fully qualified, it is considered to be a
 *  subdirectory of the user's XDG state file, normally
 *  $HOME/.local/state/libddcutil.
 */
void
init_library_trace_file(const char * library_trace_file, bool debug) {
   DBGF(debug, "library_trace_file = \"%s\"", library_trace_file);
   char * fq_trace_file = (library_trace_file[0] != '/')
          ? xdg_state_home_file("libddcutil", library_trace_file)
          : g_strdup(library_trace_file);

   FILE * temp_flog = NULL;
   fopen_mkdir(fq_trace_file, "a", stderr, &temp_flog);
   atomic_store(&flog, temp_flog);
   if (temp_flog) {
      DBGF(debug, "Writing %s trace output to %s", "libddcutil", fq_trace_file);
      syslog(LOG_NOTICE, "Trace destination: %s", fq_trace_file);
      time_t trace_start_time = time(NULL);
      struct tm tm_buffer;
      char time_s_buffer[26];
      localtime_r(&trace_start_time, &tm_buffer);
      asctime_r(&tm_buffer, time_s_buffer);
      size_t len = strlen(time_s_buffer);
      if (len > 0 && time_s_buffer[len - 1] == '\n')
         time_s_buffer[len - 1] = '\0';
      fprintf(temp_flog, "%s tracing started %s\n", "libddcutil", time_s_buffer);

      set_default_thread_output_settings(temp_flog, temp_flog);
      set_fout(temp_flog);
      set_ferr(temp_flog);

      rpt_set_default_output_dest(temp_flog);    // for future threads
      rpt_push_output_dest(temp_flog);           // for this thread
      atomic_store(&trace_output_pushed, true);
   }
   else {
      fprintf(stderr, "Error opening libddcutil trace file %s: %s\n",
                      fq_trace_file, strerror(errno));
      syslog(LOG_ERR, "Error opening libddcutil trace file %s: %s",
                             fq_trace_file, strerror(errno));
   }
   free(fq_trace_file);
   DBGF(debug, "Done");
}
 
/** Internal implementation of library termination. */
static void
ddci_terminate(bool wait) {
   bool debug = false;

   bool do_closelog = false;
   bool watch_thread_started = false;
   bool services_completed = false;

   g_mutex_lock(&active_calls_mutex);
   Library_State cur_state = library_state;
   bool is_initialized = (cur_state == LIB_STATE_RUNNING || cur_state == LIB_STATE_QUIESCING);
   if (is_initialized) {
      library_state = LIB_STATE_TERMINATED;
   }
   do_closelog = (syslog_level > DDCA_SYSLOG_NEVER && !atomic_load(&client_opened_syslog));
#ifdef WATCH_DISPLAYS
   watch_thread_started = api_init_watch_thread_started;
   api_init_watch_thread_started = false;
#endif
   services_completed = api_init_services_completed;
   api_init_services_completed = false;
   g_mutex_unlock(&active_calls_mutex);

   DBGTRC_STARTING(debug, DDCA_TRC_API, "library_initialized = %s", SBOOL(is_initialized));
   
   // Handle state that may have been partially initialized in ddci_init()
   FILE * local_flog = atomic_exchange(&flog, NULL);
   if (local_flog) {
      if (atomic_exchange(&trace_output_pushed, false)) {
         rpt_pop_output_dest();
      }
      rpt_set_default_output_dest(NULL);
      set_default_thread_output_settings(stdout, stderr);
      set_fout_to_default();
      set_ferr_to_default();
      fclose(local_flog);
   }

#ifdef WATCH_DISPLAYS
   if (watch_thread_started) {
      // Started in ddci_init regardless of full initialization success
      ldbus_stop_sleep_watch_thread(wait);
   }
#endif

   if (is_initialized) {
      if (debug)
         dbgrpt_display_locks(2);

      // Persist state caches
      if (dsa2_is_enabled())
         dsa2_save_persistent_stats();
      if (display_caching_enabled)
         ddc_store_displays_cache();
      if (atomic_load(&requested_stats))
         ddc_report_stats_main(atomic_load(&requested_stats), atomic_load(&per_display_stats), atomic_load(&dsa_detail_stats), false, 0);

#ifdef WATCH_DISPLAYS
      DDCA_Display_Event_Class active_classes;
      if (dw_is_watch_displays_executing())
         dw_stop_watch_displays(&dw_ctx, wait, &active_classes);
      DBGTRC_NOPREFIX(debug, DDCA_TRC_API, "After ddc_stop_watch_displays");
#endif
   }

   if (services_completed) {
#ifdef WATCH_DISPLAYS
      terminate_dw_services(wait);
#endif
      terminate_ddc_services(wait);
      terminate_base_services(wait);
      free_regex_hash_table();
   }

   if (is_initialized) {
      DBGTRC_DONE(debug, DDCA_TRC_API, "Library termination complete (wait=%s)", sbool(wait));
   }

   // Final syslog cleanup
   if (syslog_level > DDCA_SYSLOG_NEVER)
      syslog(LOG_NOTICE, "libddcutil terminating.");
   if (do_closelog)
      closelog();
}


/** Explicitly trigger library termination and cleanup. 
 * 
 *  @param wait if true, wait for background threads to join.
 */
void
ddca_terminate(bool wait) {
   ddci_terminate(wait);
}


/** Cleanup automatically called when the library is unloaded. */
void __attribute__ ((destructor))
_ddca_terminate(void) {
   reset_current_traced_function_stack();

   // Destructor at exit/unload: do not wait for thread join to avoid deadlocks.
   ddci_terminate(false);

   // Frees the traced function stack for the main thread.
   // For created threads, is called at time of thread termination
   free_current_traced_function_stack();  // must come after last DBG... call
}


Error_Info *
set_master_errinfo_from_init_errors(
      GPtrArray * errs) // array of Error_Info *
{
   bool debug = false;
   DBGF(debug, "Starting. errs=%p", errs);
   Error_Info * master_error = NULL;
   if (errs && errs->len > 0) {
      master_error = errinfo_new(DDCRC_BAD_DATA, __func__, "Invalid configuration options");
      for (int ndx = 0; ndx < errs->len; ndx++) {
         Error_Info * cur = g_ptr_array_index(errs, ndx);
         errinfo_add_cause(master_error, cur);
      }
      g_ptr_array_free(errs, false);
   }
   DBGF(debug, "Done.  Returning %p", master_error);
   return master_error;
}


DDCA_Status
set_ddca_error_detail_from_init_errors(
      GPtrArray * errs) // array of Error_Info *
{
   bool debug = false;
   DDCA_Status ddcrc = 0;
   if (errs && errs->len > 0) {
      Error_Info * master_error = errinfo_new(DDCRC_BAD_DATA, __func__, "Invalid configuration options");
      ddcrc = DDCRC_BAD_DATA;
      for (int ndx = 0; ndx < errs->len; ndx++) {
         Error_Info * cur = g_ptr_array_index(errs, ndx);
         errinfo_add_cause(master_error, cur);
      }
      DDCA_Error_Detail * public_error_detail = error_info_to_ddca_detail(master_error);
      errinfo_free_with_report(master_error, debug, __func__);
      save_thread_error_detail(public_error_detail);
   }
   return ddcrc;
}


DDCA_Syslog_Level ddca_syslog_level_from_name(const char * name) {
   return syslog_level_name_to_value(name);
}


void report_parse_errors0(const Error_Info * erec, int depth, int max_depth) {
   char * edesc = psc_text(erec->status_code);

   if (depth == 0)  {
      rpt_vstring(depth, "%s: %s", edesc, erec->detail);
   }
   else {
      rpt_vstring(depth, "%s", erec->detail);
   }
   if (depth < max_depth) {
      if (erec->cause_ct > 0) {
         for (int ndx = 0; ndx < erec->cause_ct; ndx++) {
            const Error_Info * cur = erec->causes[ndx];
            report_parse_errors0(cur, depth+1, max_depth);
         }
      }
   }
}


void report_parse_errors(const Error_Info * erec) {
   if (erec) {
      rpt_push_output_dest(ferr());
      report_parse_errors0(erec, 0, 3);
      rpt_pop_output_dest();
   }
}


DDCA_Status
ddci_init(const char *      libopts,
          DDCA_Syslog_Level syslog_level_arg,
          DDCA_Init_Options opts,
          char***           infomsg_loc)
{
   // Ensure services are initialized exactly once upon first actual use.
   static gsize services_init_once = 0;
   if (g_once_init_enter(&services_init_once)) {
      detect_stdout_stderr_redirection();

      char * s_env = getenv("DDCUTIL_DEBUG_LIBINIT");
      bool libinit_debug = (s_env && strlen(s_env) > 0);

      DBGF(libinit_debug, "Initializing services. library built %s at %s", BUILD_DATE, BUILD_TIME);
      
      // Use raw syslog here because library context not yet fully set up
      syslog(LOG_NOTICE, "Initializing libddcutil services. library built %s at %s. stdout_stderr_redirected=%s",
                         BUILD_DATE, BUILD_TIME, sbool(stdout_stderr_redirected));

      init_base_services();    // tracing modules
      init_ddc_services();     // i2c, usb, ddc, vcp
      init_api_services();     // API internal modules

      g_mutex_lock(&active_calls_mutex);
      api_init_services_completed = true;
      g_mutex_unlock(&active_calls_mutex);
      DBGF(libinit_debug, "Service initialization complete.");
      g_once_init_leave(&services_init_once, 1);
   }

   bool debug = false;
   char * s_env = getenv("DDCUTIL_DEBUG_LIBINIT");
   if (s_env && strlen(s_env) > 0)
      debug = true;

   if (infomsg_loc)
      *infomsg_loc = NULL;

   execution_mode = MODE_LIBDDCUTIL;  // global in core.c
   Parsed_Cmd * parsed_cmd = NULL;
   Error_Info * master_error = NULL;
   DDCA_Status ddcrc = 0;
   atomic_store(&enable_init_msgs, opts & DDCA_INIT_OPTIONS_ENABLE_INIT_MSGS);
   DBGF(debug, "enable_init_msgs=%s", SBOOL(atomic_load(&enable_init_msgs)));

   g_mutex_lock(&active_calls_mutex);
   Library_State cur_state = library_state;

   char * s1 = g_strdup_printf("Starting. library built %s at %s, library_initialized=%s, libopts=|%s|",
         BUILD_DATE, BUILD_TIME,
         sbool(cur_state == LIB_STATE_RUNNING || cur_state == LIB_STATE_QUIESCING),
         libopts);
   if (debug)
      DBG("%s", s1);
   else
      syslog(LOG_NOTICE, "%s", s1);
   free(s1);

   if (cur_state == LIB_STATE_INITIALIZING || cur_state == LIB_STATE_RUNNING || cur_state == LIB_STATE_QUIESCING) {
      master_error = ERRINFO_NEW(DDCRC_INVALID_OPERATION, "libddcutil already initialized");
      g_mutex_unlock(&active_calls_mutex);
      syslog(LOG_ERR, "libddcutil already initialized");
      goto bye;
   }
   atomic_store(&client_opened_syslog, opts & DDCA_INIT_OPTIONS_CLIENT_OPENED_SYSLOG);
   library_state = LIB_STATE_INITIALIZING;
   g_mutex_unlock(&active_calls_mutex);
   
   DBGF(debug, "client_opened_syslog=%s, enable_syslog=%s",
         sbool(client_opened_syslog), sbool(enable_syslog));
   if (syslog_level_arg == DDCA_SYSLOG_NOT_SET)
      syslog_level_arg = DEFAULT_LIBDDCUTIL_SYSLOG_LEVEL;
   enable_syslog = (syslog_level_arg == DDCA_SYSLOG_NEVER) ? false : true;  // global in core.c
   DBGF(debug, "enable_syslog=%s", sbool(enable_syslog));

   if (enable_syslog) {
      if (!atomic_load(&client_opened_syslog)) {
         openlog("libddcutil",       // prepended to every log message
                 LOG_CONS | LOG_PID, // write to system console if error sending to system logger
                                     // include caller's process id
                 LOG_USER);          // generic user program, syslogger can use to determine how to handle
      }
      // special handling for start and termination msgs
      // always output if syslog is opened
      syslog(LOG_NOTICE, "Initializing libddcutil.  ddcutil version: %s, shared library: %s",
                   get_full_ddcutil_version(), ddci_libddcutil_filename());
      syslog(LOG_NOTICE, "                          library built %s at %s. stdout_stderr_redirected=%s",
                         BUILD_DATE, BUILD_TIME, sbool(stdout_stderr_redirected));
      syslog_level = syslog_level_arg;  // global in trace_control.h

      if (stdout_stderr_redirected) {
         // use tracing output for syslog for these functions:
         add_traced_function("ddca_get_non_table_vcp_value");
         add_traced_function("ddci_set_non_table_vcp_value_verify");
         add_traced_function("dw_start_watch_displays");
         add_traced_function("dw_stop_watch_displays");
         add_traced_function("dw_emit_display_status_record");
      }
   }

   DBGF(debug, "syslog_level_arg = %s, syslog_level=%s, enable_syslog=%s",
               syslog_level_name(syslog_level_arg), syslog_level_name(syslog_level), sbool(enable_syslog));

   GPtrArray* infomsgs = g_ptr_array_new_with_free_func(g_free);

   if ((opts & DDCA_INIT_OPTIONS_DISABLE_CONFIG_FILE) && !libopts) {
      parsed_cmd = new_parsed_cmd();
   }
   else {
      master_error = get_parsed_libmain_config(
                        libopts,
                        opts & DDCA_INIT_OPTIONS_DISABLE_CONFIG_FILE,
                        infomsgs,
                        &parsed_cmd);
      ASSERT_IFF(master_error, !parsed_cmd);

      if (infomsgs->len > 0) {
         DBGF(debug, "emit infomsgs starting. enable_init_msgs=%s, stdout_stderr_redirected=%s, infomsgs->len=%d",
               sbool(atomic_load(&enable_init_msgs)), sbool(stdout_stderr_redirected), infomsgs->len);
         for (int ndx = 0; ndx < infomsgs->len; ndx++) {
            if (atomic_load(&enable_init_msgs) && !stdout_stderr_redirected)
               fprintf(fout(), "%s\n", (char*) g_ptr_array_index(infomsgs, ndx));
         }
         DBGF(debug, "emit infomsgs done");

         if (infomsg_loc) {
            *infomsg_loc = g_ptr_array_to_ntsa(infomsgs, /*duplicate=*/true);
         }
      }
   }
   g_ptr_array_free(infomsgs, true);
   DBGF(debug, "parsing complete");

   if (!master_error) {
      if (parsed_cmd->trace_destination) {
         DBGF(debug, "Setting library trace file: %s", parsed_cmd->trace_destination);
         init_library_trace_file(parsed_cmd->trace_destination, debug);
      }
      master_error = init_tracing(parsed_cmd);
      if (!master_error) {
         g_mutex_lock(&active_calls_mutex);
         api_init_tracing_completed = true;
         g_mutex_unlock(&active_calls_mutex);
         DBGF(debug, "init_tracing succeeded");
      }
      else {
         DBGF(debug, "init_tracing failed");
      }
   }

   if (!master_error) {
      DBGF(true, "Calling ldbus_start_sleep_watch_thread...");
      if (ldbus_start_sleep_watch_thread()) {
#ifdef WATCH_DISPLAYS
         g_mutex_lock(&active_calls_mutex);
         api_init_watch_thread_started = true;
         g_mutex_unlock(&active_calls_mutex);
#endif
      } else {
         DBGF(true, "ldbus_start_sleep_watch_thread() failed");
      }
   }

   if (!master_error) {
      requested_stats = parsed_cmd->stats_types;
      ptd_api_profiling_enabled = parsed_cmd->flags & CMD_FLAG_PROFILE_API;
      per_display_stats = parsed_cmd->flags & CMD_FLAG_VERBOSE_STATS;
      dsa_detail_stats = parsed_cmd->flags & CMD_FLAG_INTERNAL_STATS;
      Error_Info * submaster_status = submaster_initializer(parsed_cmd);
      if (submaster_status) {
         master_error = ERRINFO_NEW(DDCRC_UNINITIALIZED, "Initialization failed");
         errinfo_add_cause(master_error, submaster_status);
      }
   }

   assert(master_error || parsed_cmd);  // avoid null-dereference warning

   if (master_error) {
      syslog(LOG_CRIT, "Library initialization failed: %s", psc_desc(master_error->status_code));
      for (int ndx = 0; ndx < master_error->cause_ct; ndx++) {
         syslog(LOG_CRIT, "%s", master_error->causes[ndx]->detail);
      }

      if (atomic_load(&enable_init_msgs)) {
         DBGF(debug, "Calling report_parse_errors()");
         report_parse_errors(master_error);
      }
      goto bye;
   }

   if (library_disabled) {
      DBGF(debug, "libddcutil disabled");
      master_error = ERRINFO_NEW(DDCRC_INVALID_OPERATION, "libddcutil disabled");
      syslog(LOG_ERR, "libddcutil disabled");
      goto bye;
   }

   if (!enable_ddci_init_check_dev_i2c_devices_rw) {
      syslog(LOG_DEBUG, "Suppressing call to i2c_all_relevant_i2c_buses_rw()");
   }
   else {
      master_error = i2c_all_relevant_i2c_buses_rw();
      if (master_error) {
         goto bye;
      }
   }

   DBGF(debug, "performing display detection ...");

   ddc_ensure_displays_detected();  // calls i2c_detect_buses() if necessary
#ifdef WATCH_DISPLAYS
   dw_sync_bus_state_machine_with_current_displays(&dw_ctx);
#endif

   g_mutex_lock(&active_calls_mutex);
   library_state = LIB_STATE_RUNNING;
   g_mutex_unlock(&active_calls_mutex);

   syslog(LOG_NOTICE, "Library initialization complete.");

bye:
   if (parsed_cmd)
      free_parsed_cmd(parsed_cmd);
   if (master_error) {
      SIMPLE_SYSLOG(LOG_ERR, "Returning %s", psc_name(master_error->status_code));
      errinfo_report_to_syslog(LOG_ERR, master_error, 2);
      ddcrc = master_error->status_code;
      DDCA_Error_Detail * public_error_detail = error_info_to_ddca_detail(master_error);
      save_thread_error_detail(public_error_detail);
      errinfo_free(master_error);

      g_mutex_lock(&active_calls_mutex);
      if (library_state == LIB_STATE_INITIALIZING) {
         if (library_disabled)
            library_state = LIB_STATE_DISABLED;
         else {
            library_state = LIB_STATE_FAILED;
         }
      }
      g_mutex_unlock(&active_calls_mutex);

      // If we failed after partial initialization, clean up.
      if (ddcrc != DDCRC_INVALID_OPERATION) {
         ddci_terminate(false);
      }
   }
   else {
      SIMPLE_SYSLOG(LOG_NOTICE, "Done.  Returning 0");
   }
   DBGF(debug, "Done.    Returning: %s", psc_desc(ddcrc));
   return ddcrc;
}


DDCA_Status
ddca_init(const char *      libopts,
          DDCA_Syslog_Level syslog_level_arg,
          DDCA_Init_Options opts)
{
   return ddci_init(libopts, syslog_level_arg, opts, NULL);
}


DDCA_Status
ddca_init2(const char *     libopts,
          DDCA_Syslog_Level syslog_level_arg,
          DDCA_Init_Options opts,
          char***           infomsg_loc
          )
{
   return ddci_init(libopts, syslog_level_arg, opts, infomsg_loc);
}


DDCA_Status
ddca_start_watch_displays(DDCA_Display_Event_Class enabled_classes) {
   bool debug = false;
   API_PROLOGX(debug, RESPECT_QUIESCE, "enabled_classes=0x%02x=%s",
                      enabled_classes, dw_event_classes_repr_t(enabled_classes));

   SYSLOG2(DDCA_SYSLOG_NOTICE, "Starting ddca_start_watch_displays()");

#ifdef WATCH_DISPLAYS
   DBGTRC_NOPREFIX(debug, DDCA_TRC_API, "all_video_adapters_implement_drm=%s",
         sbool(all_video_adapters_implement_drm));

	   if (enabled_classes&DDCA_EVENT_CLASS_DPMS) {
  	   MSG_W_SYSLOG(DDCA_SYSLOG_WARNING, "Watching for DPMS state changes unimplemented");
        enabled_classes &=~DDCA_EVENT_CLASS_DPMS;
     }

   DDCA_Error_Detail * edet = NULL;
#ifdef ENABLE_UDEV
   if (!all_video_adapters_implement_drm) {
      edet = new_ddca_error_detail(DDCRC_INVALID_OPERATION,
               "Display hotplug detection requires DRM enabled video drivers");
   }
   else if (enabled_classes == DDCA_EVENT_CLASS_NONE) {
      edet = new_ddca_error_detail(DDCRC_ARG, "No event class specified");
   }
   else if (enabled_classes&DDCA_EVENT_CLASS_DPMS) {
      edet = new_ddca_error_detail(DDCRC_UNIMPLEMENTED, "Watching for DPMS state changes unimplemented");
   }
   else if (enabled_classes != DDCA_EVENT_CLASS_DISPLAY_CONNECTION) {
      edet = new_ddca_error_detail (DDCRC_ARG, "Invalid event class specified");
   }
   else {
      Error_Info * erec = dw_start_watch_displays(&dw_ctx, enabled_classes);
      edet = error_info_to_ddca_detail(erec);
      ERRINFO_FREE(erec);
   }
#else
   edet = new_ddca_error_detail(DDCRC_INVALID_OPERATION, "Display change detection requires UDEV");
#endif

   DDCA_Status ddcrc = 0;
   if (edet) {
      ddcrc = edet->status_code;
      save_thread_error_detail(edet);
   }
#else
   DDCA_Status ddcrc = DDCRC_UNIMPLEMENTED;
#endif

   SYSLOG2(DDCA_SYSLOG_NOTICE,  "Done     ddca_start_watch_displays returning %s - %s", psc_name(ddcrc), psc_desc(ddcrc));

   API_EPILOG_RET_DDCRC(debug, RESPECT_QUIESCE, ddcrc, "");
}


DDCA_Status
ddca_stop_watch_displays(bool wait) {
   SYSLOG2(DDCA_SYSLOG_NOTICE, "Starting ddca_stop_watch_displays()");
   bool debug = false;
   API_PROLOGX(debug, NORESPECT_QUIESCE, "wait=%s", SBOOL(wait));
#ifdef WATCH_DISPLAYS
   DDCA_Display_Event_Class active_classes;
   DDCA_Status ddcrc = dw_stop_watch_displays(&dw_ctx, wait, &active_classes);
#else
   DDCA_Status ddcrc = DDCRC_UNIMPLEMENTED;
#endif
   SYSLOG2(DDCA_SYSLOG_NOTICE,  "Done     ddca_stop_watch_displays returning %s - %s", psc_name(ddcrc), psc_desc(ddcrc));
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, ddcrc, "");
}


DDCA_Status
ddca_get_active_watch_classes(DDCA_Display_Event_Class * classes_loc) {
   bool debug = false;
   API_PROLOGX(debug, NORESPECT_QUIESCE, "Starting classes_loc=%p", classes_loc);
   DDCA_Status ddcrc = 0;
#ifdef WATCH_DISPLAYS
   if (!classes_loc) {
      ddcrc = DDCRC_ARG;
      save_thread_error_detail(new_ddca_error_detail(DDCRC_ARG, "NULL pointer for classes_loc"));
   }
   else {
      ddcrc = dw_get_active_watch_classes(&dw_ctx, classes_loc);
   }
#else
   ddcrc = DDCRC_UNIMPLEMENTED;
#endif
   char * s = (classes_loc)
                 ? g_strdup_printf("*classes_loc=0x%02x=%s",
                     *classes_loc, (*classes_loc) ? dw_event_classes_repr_t(*classes_loc):"NULL" )
                 : g_strdup("");

   API_EPILOG_BEFORE_RETURN(debug, NORESPECT_QUIESCE, ddcrc, "%s", s);
   free(s);
   return ddcrc;
}

DDCA_Status
ddca_get_display_watch_settings(DDCA_DW_Settings * settings_buffer) {
   bool debug = false;
   API_PROLOGX(debug, NORESPECT_QUIESCE, "Starting");

#ifdef WATCH_DISPLAYS
   DDCA_Status ddcrc = DDCRC_OK;
   if (!settings_buffer) {
      ddcrc = DDCRC_ARG;
      save_thread_error_detail(new_ddca_error_detail(DDCRC_ARG, "NULL pointer for settings_buffer"));
   }
   else {
      dw_get_display_watch_settings(&dw_ctx, settings_buffer);
   }
#else
   DDCA_Status ddcrc = DDCRC_UNIMPLEMENTED;
#endif

   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, ddcrc, "Done");
}


DDCA_Status
ddca_set_display_watch_settings(const DDCA_DW_Settings * settings_buffer) {
   bool debug = false;
   API_PROLOGX(debug, NORESPECT_QUIESCE, "Starting");

#ifdef WATCH_DISPLAYS
   DDCA_Status ddcrc = DDCRC_OK;
   if (!settings_buffer) {
      ddcrc = DDCRC_ARG;
      save_thread_error_detail(new_ddca_error_detail(DDCRC_ARG, "NULL pointer for settings_buffer"));
   }
   else {
      ddcrc = dw_set_display_watch_settings(&dw_ctx,settings_buffer);
   }
#else
   DDCA_Status ddcrc = DDCRC_UNIMPLEMENTED;
#endif
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, ddcrc, "Done");
}


//
// Error Detail
//

DDCA_Error_Detail *
ddca_get_error_detail() {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");

   DDCA_Error_Detail * result = dup_error_detail(get_thread_error_detail());

   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning: %p", result);
   return result;
}


void
ddca_free_error_detail(DDCA_Error_Detail * ddca_erec) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "erec=%p", ddca_erec);
   free_error_detail(ddca_erec);
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "");
}


void
ddca_report_error_detail(const DDCA_Error_Detail * ddca_erec, int depth) {
   report_error_detail(ddca_erec, depth);
}

//
// Status Code Management
//

const char *
ddca_rc_name(DDCA_Status status_code) {
   const char * result = NULL;
   Status_Code_Info * code_info = find_status_code_info(status_code);
   if (code_info)
      result = code_info->name;
   return result;
}


const char *
ddca_rc_desc(DDCA_Status status_code) {
   const char * result = "unknown status code";
   Status_Code_Info * code_info = find_status_code_info(status_code);
   if (code_info)
      result = code_info->description;
   return result;
}


//
// Output redirection
//

// Redirects output that normally would go to STDOUT
void
ddca_set_fout(FILE * fout) {
   set_fout(fout);
}


void
ddca_set_fout_to_default(void) {
   set_fout_to_default();
}


// Redirects output that normally would go to STDERR
void
ddca_set_ferr(FILE * ferr) {
   set_ferr(ferr);
}


void
ddca_set_ferr_to_default(void) {
   set_ferr_to_default();
}


//
// Output capture - convenience functions
//

void
ddca_start_capture(DDCA_Capture_Option_Flags flags) {
   bool debug = false;
   DBGF(debug, "flags=0x%02x", flags);
   start_capture(flags);
}


char *
ddca_end_capture(void) {
   bool debug = false;

   char * result = end_capture();

   DBGF(debug, "Returning %p", result);
   return result;
}



//
// Message Control
//

DDCA_Output_Level
ddca_get_output_level(void) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   DDCA_Output_Level result = get_output_level();
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %d", result);
   return result;
}


DDCA_Output_Level
ddca_set_output_level(DDCA_Output_Level newval) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "newval=%d", newval);
   DDCA_Output_Level old = set_output_level(newval);
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %d", old);
   return old;
}


const char *
ddca_output_level_name(DDCA_Output_Level val) {
   return output_level_name(val);
}


//
// Global Settings
//

bool
ddca_enable_verify(bool onoff) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "onoff=%s", sbool(onoff));
   bool result = ddc_set_verify_setvcp(onoff);
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", sbool(result));
   return result;
}

bool
ddca_is_verify_enabled(void) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   bool result = ddc_get_verify_setvcp();
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", sbool(result));
   return result;
}


// for display on current thread
double
ddca_set_sleep_multiplier(double multiplier)
{
   bool debug = false;
   API_PROLOG(debug, NORESPECT_QUIESCE, "Setting multiplier = %6.3f", multiplier);

   double old_value = -1.0;
   if (multiplier >= 0.0 && multiplier <= 10.0) {
      Per_Thread_Data * ptd = ptd_get_per_thread_data();
      if (ptd->cur_dh) {
         Per_Display_Data * pdd = ptd->cur_dh->dref->pdd;
         old_value = pdd->user_sleep_multiplier;
         pdd_reset_multiplier(pdd, multiplier);
      }
   }

   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning: %6.3f", old_value);
   return old_value;
}

double
ddca_get_sleep_multiplier()
{
   bool debug = false;
   API_PROLOG(debug, NORESPECT_QUIESCE, "");

   Per_Thread_Data * ptd = ptd_get_per_thread_data();
   double result =  -1.0f;
   if (ptd->cur_dh) {
      Per_Display_Data * pdd = ptd->cur_dh->dref->pdd;
      result = pdd->user_sleep_multiplier;
   }

   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %6.3f", result);
   return result;
}


//
// Statistics
//

// TODO: Add functions to access ddcutil's runtime error statistics

void
ddca_reset_stats(void) {
   // DBGMSG("Executing");
   g_mutex_lock(&active_calls_mutex);

   ddc_reset_stats_main();
   max_active_calls = 0;

   g_mutex_unlock(&active_calls_mutex);
}

// TODO: Functions that return stats in data structures
void
ddca_show_stats(
      DDCA_Stats_Type stats_types,
      bool            per_display_stats,
      int             depth)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "stats_types=0x%02x, per_display_stats=%s",
         stats_types, SBOOL(per_display_stats) );
   if (stats_types) {
      ddc_report_stats_main( stats_types, per_display_stats, per_display_stats, false, depth);
      rpt_nl();
   }

   g_mutex_lock(&active_calls_mutex);
   int current_max = max_active_calls;
   g_mutex_unlock(&active_calls_mutex);
   rpt_vstring(0, "Max concurrent API calls: %d", current_max);

   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "");
}

void
ddca_report_locks(
      int             depth)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "depth=%d", depth);
   dbgrpt_display_locks(depth);
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "");
}


void init_api_base() {
   g_mutex_init(&active_calls_mutex);
   g_cond_init(&active_calls_cond);
   RTTI_ADD_FUNC(ddci_init);
   RTTI_ADD_FUNC(_ddca_terminate);
   RTTI_ADD_FUNC(ddca_terminate);
   RTTI_ADD_FUNC(ddca_start_watch_displays);
   RTTI_ADD_FUNC(ddca_stop_watch_displays);
   RTTI_ADD_FUNC(ddca_get_active_watch_classes);
   RTTI_ADD_FUNC(ddca_start_capture);
   RTTI_ADD_FUNC(ddca_end_capture);
   RTTI_ADD_FUNC(quiesce_api);
   RTTI_ADD_FUNC(unquiesce_api);
   RTTI_ADD_FUNC(increment_active_api_calls);
   RTTI_ADD_FUNC(decrement_active_api_calls);
}
