/** @file cmd_parser_goption.c
 *
 *  Parse the command line using the glib goption functions.
 */

// Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

#include <assert.h>
#include <glib.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util/coredefs.h"
#include "util/debug_util.h"
#include "util/error_info.h"
#include "util/string_util.h"
#include "util/report_util.h"

#include "base/build_info.h"
#include "base/build_timestamp.h"
#include "base/core.h"
#include "base/displays.h"
#include "base/parms.h"
#include "base/trace_control.h"

#include "cmdline/cmd_parser_aux.h"
#include "cmdline/cmd_parser.h"
#include "cmdline/parsed_cmd.h"

static char *            usbwork               = NULL;
static DDCA_Output_Level output_level          = DDCA_OL_NORMAL;
static DDCA_Stats_Type   stats_work            = DDCA_STATS_NONE;
static Cache_Types       discarded_caches_work = NO_CACHES;
static bool              verbose_stats         = false;
static bool              internal_stats        = false;
static Bit_Set_32        ignored_hiddev_work   = 0;
static Bit_Set_256       ignored_busnos_work   = {{0}};
static bool              parser_debug          = false;

typedef struct {
   gint  dispwork;
   gint  buswork;
   gint  hidwork;
   char *mfg_id_work;
   char *modelwork;
   char *snwork;
   char *mccs;
   char *maxtry;
   char *syslog;
   char *sleep_mult;
   char *min_dyn_sleep;
   char *i2c_src_addr;
   char *watch_mode;
   char *fl1;
   char *fl2;
   char *failsim_fn;
   char *edidwork;
   char *i_works[16];
   gboolean f_flags[32];
   gboolean verify_set;
   gboolean noverify_set;
   gboolean force;
   gboolean parse_only;
   gboolean hidden_help;
   gboolean version;
   gboolean rw_only;
   gboolean ro_only;
   gboolean wo_only;
   gboolean async;
   gboolean reduce_sleeps;
   gboolean timeout_i2c;
   gboolean enable_cd;
   gboolean enable_cc;
   gboolean enable_dsa2;
   gboolean enable_udf;
   gboolean enable_usb;
   gboolean enable_flock;
   gboolean enable_tfs;
   gboolean try_get_edid_sysfs;
   gboolean ddc_flag;
   gboolean force_slave_flag;
   gboolean show_unsupported_flag;
   gboolean timestamp_trace_flag;
   gboolean wall_timestamp_trace_flag;
   gboolean thread_id_trace_flag;
   gboolean process_id_trace_flag;
   gboolean report_freed_excp_flag;
   gboolean notable_flag;
   gboolean deferred_sleep_flag;
   gboolean show_settings_flag;
   gboolean i2c_io_fileio_flag;
   gboolean i2c_io_ioctl_flag;
   gboolean debug_parse_flag;
   gboolean x52_no_fifo_flag;
   gboolean edp_always_laptop_flag;
   gboolean traced_function_stack_errors_fatal_flag;
   gboolean quick_flag;
   gboolean mock_data_flag;
   gboolean profile_api_flag;
   gboolean null_msg_for_unsupported_flag;
   gboolean enable_heuristic_unsupported_flag;
   gboolean trace_to_syslog_flag;
   gboolean trace_to_syslog_only_flag;
   gboolean stats_to_syslog_only_flag;
   gboolean disable_api_flag;
   gboolean discard_cached_capabilities_flag;
   gboolean discard_dsa_cache_flag;
   gboolean skip_ddc_checks_flag;
   gboolean allow_unrecognized_feature_flag;
   gboolean disable_config_flag;
   gboolean enable_watch_displays;
   gint edid_read_size_work;
   gint poll_watch_loop_millis_work;
   gint xevent_watch_loop_millis_work;
   gchar** ignored_vid_pid;
} Parser_Work_Context;

static const uint64_t I_FLAG2_MASKS[16] = {
   CMD_FLAG2_I1_SET,  CMD_FLAG2_I2_SET,  CMD_FLAG2_I3_SET,  CMD_FLAG2_I4_SET,
   CMD_FLAG2_I5_SET,  CMD_FLAG2_I6_SET,  CMD_FLAG2_I7_SET,  CMD_FLAG2_I8_SET,
   CMD_FLAG2_I9_SET,  CMD_FLAG2_I10_SET, CMD_FLAG2_I11_SET, CMD_FLAG2_I12_SET,
   CMD_FLAG2_I13_SET, CMD_FLAG2_I14_SET, CMD_FLAG2_I15_SET, CMD_FLAG2_I16_SET
};

static const uint64_t F_FLAG2_MASKS[32] = {
   CMD_FLAG2_F1,  CMD_FLAG2_F2,  CMD_FLAG2_F3,  CMD_FLAG2_F4,
   CMD_FLAG2_F5,  CMD_FLAG2_F6,  CMD_FLAG2_F7,  CMD_FLAG2_F8,
   CMD_FLAG2_F9,  CMD_FLAG2_F10, CMD_FLAG2_F11, CMD_FLAG2_F12,
   CMD_FLAG2_F13, CMD_FLAG2_F14, CMD_FLAG2_F15, CMD_FLAG2_F16,
   CMD_FLAG2_F17, CMD_FLAG2_F18, CMD_FLAG2_F19, CMD_FLAG2_F20,
   CMD_FLAG2_F21, CMD_FLAG2_F22, CMD_FLAG2_F23, CMD_FLAG2_F24,
   CMD_FLAG2_F25, CMD_FLAG2_F26, CMD_FLAG2_F27, CMD_FLAG2_F28,
   CMD_FLAG2_F29, CMD_FLAG2_F30, CMD_FLAG2_F31, CMD_FLAG2_F32
};

/* ==========================================================================
 * GLib Callbacks
 * ========================================================================== */

static gboolean output_arg_func(const gchar* name, const gchar* val, gpointer data, GError** err) {
   (void)data;
   DBGMSF(parser_debug, "option_name=|%s|, value=|%s|", name, val);
   if (streq(name, "-v") || streq(name, "--verbose")) output_level = DDCA_OL_VERBOSE;
   else if (streq(name, "-t") || streq(name, "--terse") || streq(name, "--brief")) output_level = DDCA_OL_TERSE;
   else if (streq(name, "--vv") || streq(name, "--very-verbose")) output_level = DDCA_OL_VV;
   else {
      PROGRAM_LOGIC_ERROR("Unexpected option_name: %s", name);
      g_set_error(err, G_OPTION_ERROR, G_OPTION_ERROR_FAILED, "PROGRAM LOGIC ERROR: Unexpected option_name: %s", name);
      return FALSE;
   }
   return TRUE;
}

static gboolean stats_arg_func(const gchar* name, const gchar* val, gpointer data, GError** err) {
   (void)data;
   DBGMSF(parser_debug, "option_name=|%s|, value=|%s|", name, val);
   if (streq(name, "--vstats")) verbose_stats = true;
   else if (streq(name, "--istats")) { verbose_stats = true; internal_stats = true; }

   if (!val) { stats_work = DDCA_STATS_ALL; return TRUE; }

   char *v2 = strdup_uc(val);
   bool ok = true;
   if (streq(v2, "ALL")) stats_work |= DDCA_STATS_ALL;
   else if (streq(v2, "TRY") || is_abbrev(v2, "TRIES", 3)) stats_work |= DDCA_STATS_TRIES;
   else if (is_abbrev(v2, "CALLS", 3)) stats_work |= DDCA_STATS_CALLS;
   else if (streq(v2, "ERRS") || is_abbrev(v2, "ERRORS", 3)) stats_work |= DDCA_STATS_ERRORS;
   else if (is_abbrev(v2, "ELAPSED", 3) || is_abbrev(v2, "TIME", 3)) stats_work |= DDCA_STATS_ELAPSED;
   else if (streq(v2, "API")) stats_work |= DDCA_STATS_API;
   else ok = false;

   free(v2);
   if (!ok) g_set_error(err, G_OPTION_ERROR, G_OPTION_ERROR_FAILED, "invalid stats type: %s", val);
   return ok;
}

static gboolean discard_cache_arg_func(const gchar* name, const gchar* val, gpointer data, GError** err) {
   (void)data;
   DBGMSF(parser_debug, "option_name=|%s|, value=|%s|", name, val);
   if (!val) { discarded_caches_work = ALL_CACHES; return TRUE; }

   char *v2 = strdup_uc(val);
   bool ok = true;
   if (streq(v2, "ALL")) discarded_caches_work |= ALL_CACHES;
   else if (is_abbrev(v2, "CAPABILITIES", 3)) discarded_caches_work |= CAPABILITIES_CACHE;
   else if (streq(v2, "DSA") || is_abbrev(v2, "SLEEP", 3)) discarded_caches_work |= DSA2_CACHE;
   else ok = false;

   free(v2);
   if (!ok) g_set_error(err, G_OPTION_ERROR, G_OPTION_ERROR_FAILED, "invalid cache type: %s", val);
   return ok;
}

static gboolean ignored_busno_arg_func(const gchar* name, const gchar* val, gpointer data, GError** err) {
   (void)data;
   DBGMSF(parser_debug, "option_name=|%s|, value=|%s|", name, val);
   int ival;
   if (!str_to_int(val, &ival, 10) || ival < 0 || ival >= BIT_SET_256_MAX) {
      g_set_error(err, G_OPTION_ERROR, G_OPTION_ERROR_FAILED, "Invalid i2c bus number: %s", val);
      return FALSE;
   }
   ignored_busnos_work = bs256_insert(ignored_busnos_work, ival);
   return TRUE;
}

#ifdef ENABLE_USB
static gboolean ignored_hiddev_arg_func(const gchar* name, const gchar* val, gpointer data, GError** err) {
   (void)data;
   DBGMSF(parser_debug, "option_name=|%s|, value=|%s|", name, val);
   int ival;
   if (!str_to_int(val, &ival, 10) || ival < 0 || ival >= BIT_SET_32_MAX) {
      g_set_error(err, G_OPTION_ERROR, G_OPTION_ERROR_FAILED, "Invalid hiddev bus number: %s", val);
      return FALSE;
   }
   ignored_hiddev_work = bs32_insert(ignored_hiddev_work, ival);
   return TRUE;
}
#endif

__attribute__((format(printf, 3, 4)))
static void emit_parser_error(GPtrArray* errmsgs, const char * func, const char * msg, ...) {
   DBGF(parser_debug, "errmsgs=%p, func=%s, msg=%s", errmsgs, func, msg);
   va_list args;
   va_start(args, msg);
   char * buffer = g_strdup_vprintf(msg, args);
   va_end(args);

   if (strlen(buffer) > 1 && buffer[strlen(buffer)-1] == '\n')
      buffer[strlen(buffer)-1] = '\0';

   if (errmsgs) {
      DBGF(parser_debug, "Adding error msg %s", buffer);
      g_ptr_array_add(errmsgs, g_strdup(buffer));
   } else {
      emit_terminal_error("%s", buffer);
   }
   free(buffer);
}

#define EMIT_PARSER_ERROR(errmsgs, msg, ...) \
   emit_parser_error(errmsgs, __func__, msg, ##__VA_ARGS__)

/* ==========================================================================
 * Lower-Level Argument Parsing Helper Functions
 * ========================================================================== */

static bool parse_int_work(char * sval, int * result_loc, GPtrArray * errmsgs) {
   DBGMSF(parser_debug, "sval: %s", sval);
   bool ok = true;
   if (sval) {
      ok = str_to_int(sval, result_loc, 0);
      if (!ok) EMIT_PARSER_ERROR(errmsgs, "Invalid integer or hex number: %s", sval);
   }
   DBGMSF(parser_debug, "Done. Returning: %s. result_loc -> %d (0x%08x)", sbool(ok), *result_loc, *result_loc);
   return ok;
}

static bool parse_sleep_multiplier(const char* sval, float * result_loc, GPtrArray* errmsgs) {
   if (!sval) return false;
   DBGMSF(parser_debug, "sval = |%s|", sval);
   float multiplier = 0.0f;
   if (str_to_float(sval, &multiplier) && multiplier >= 0.0f && multiplier < 100.0f) {
      *result_loc = multiplier;
      return true;
   }
   EMIT_PARSER_ERROR(errmsgs, "Invalid sleep-multiplier: %s", sval);
   return false;
}

static bool parse_maxtrywork(char * maxtrywork, Parsed_Cmd * parsed_cmd, GPtrArray* errmsgs) {
   DBGMSF(parser_debug, "retrywork, argument = |%s|", maxtrywork);
   Null_Terminated_String_Array pieces = strsplit(maxtrywork, ",");
   int ntsal = ntsa_length(pieces);
   DBGMSF(parser_debug, "ntsal=%d", ntsal);

   if (ntsal != 3) {
      EMIT_PARSER_ERROR(errmsgs, "Option --maxtries requires 3 values");
      ntsa_free(pieces, true);
      return false;
   }

   bool parsing_ok = true;
   char trimmed_piece[10];
   for (int ndx = 0; pieces[ndx] != NULL; ndx++) {
      char * token = strtrim_r(pieces[ndx], trimmed_piece, 10);
      if (strlen(token) > 0 && !streq(token, ".")) {
         int ival;
         if (sscanf(token, "%d", &ival) != 1 || ival < 0 || ival > MAX_MAX_TRIES) {
            EMIT_PARSER_ERROR(errmsgs, "Invalid --maxtries value: %s", token);
            parsing_ok = false;
         } else {
            parsed_cmd->max_tries[ndx] = ival;
         }
      }
   }
   ntsa_free(pieces, true);
   return parsing_ok;
}

static bool parse_edid_bytes(char *edidwork, Parsed_Cmd *parsed_cmd, GPtrArray *errmsgs) {
   int edid_charct = 256;
   if (str_starts_with(edidwork, "...")) {
      edidwork += 3;
      edid_charct = strlen(edidwork);
      if (edid_charct == 0 || edid_charct % 2 != 0) {
         EMIT_PARSER_ERROR(errmsgs, "EDID hex string with ... prefix must have even number of characters");
         return false;
      }
   } else if (strlen(edidwork) != 256) {
      EMIT_PARSER_ERROR(errmsgs, "EDID hex string not 256 characters");
      return false;
   }

   Byte * pba = NULL;
   int bytect = hhs_to_byte_array(edidwork, &pba);
   if (bytect == 0 || bytect > 128) {
      EMIT_PARSER_ERROR(errmsgs, "Invalid EDID hex string");
      free(pba);
      return false;
   }

   parsed_cmd->dsel->edidbytes = malloc(128);
   memcpy(parsed_cmd->dsel->edidbytes, pba, 128);
   parsed_cmd->dsel->edidbytect = bytect;
   free(pba);
   return true;
}

static bool parse_display_identifier(
      Parsed_Cmd *  parsed_cmd,
      GPtrArray *   errmsgs,
      int           dispwork,
      int           buswork,
      int           hidwork,
      char *        usbwork_arg,
      char *        edidwork,
      char *        mfg_id_work,
      char *        modelwork,
      char *        snwork)
{
   bool parsing_ok = true;
   parsed_cmd->dsel = dsel_new();

   if (usbwork_arg) {
#ifdef ENABLE_USB
      DBGMSF(parser_debug, "usbwork = |%s|", usbwork_arg);
      int busnum, devicenum;
      if (!parse_dot_separated_arg(usbwork_arg, &busnum, &devicenum) &&
          !parse_colon_separated_arg(usbwork_arg, &busnum, &devicenum)) {
         EMIT_PARSER_ERROR(errmsgs, "Invalid USB argument: %s", usbwork_arg);
         parsing_ok = false;
      } else {
         parsed_cmd->dsel->usb_bus = busnum;
         parsed_cmd->dsel->usb_device = devicenum;
      }
#else
      EMIT_PARSER_ERROR(errmsgs, "ddcutil not built with support for USB connected monitors. --usb option invalid.");
      parsing_ok = false;
#endif
   }

   if (buswork >= 0)  parsed_cmd->dsel->busno = buswork;
   if (dispwork >= 0) parsed_cmd->dsel->dispno = dispwork;

   if (hidwork >= 0) {
#ifdef ENABLE_USB
      parsed_cmd->dsel->hiddev_devno = hidwork;
#else
      EMIT_PARSER_ERROR(errmsgs, "ddcutil not built with support for USB connected monitors. --hid option invalid.");
      parsing_ok = false;
#endif
   }

   if (edidwork && !parse_edid_bytes(edidwork, parsed_cmd, errmsgs))
      parsing_ok = false;

   if (mfg_id_work) parsed_cmd->dsel->mfg_id = strdup(mfg_id_work);
   if (modelwork)  parsed_cmd->dsel->model_name = strdup(modelwork);
   if (snwork)     parsed_cmd->dsel->serial_ascii = strdup(snwork);

   return parsing_ok;
}

static bool parse_mccswork(char * mccswork, Parsed_Cmd * parsed_cmd, GPtrArray * errmsgs) {
   if (!mccswork) return false;
   DBGMSF(parser_debug, "mccswork = |%s|", mccswork);
   DDCA_MCCS_Version_Spec vspec = parse_vspec(mccswork);
   if (!vcp_version_eq(vspec, DDCA_VSPEC_UNKNOWN) && vcp_version_is_valid(vspec, false)) {
      parsed_cmd->mccs_vspec = vspec;
      return true;
   }
   EMIT_PARSER_ERROR(errmsgs, "Invalid MCCS spec: %s", mccswork);
   EMIT_PARSER_ERROR(errmsgs, "Valid MCCS versions are: %s", valid_vcp_versions);
   return false;
}

static bool parse_watch_mode(const char * sval, Parsed_Cmd* parsed_cmd, GPtrArray* errmsgs) {
   if (!sval) {
      EMIT_PARSER_ERROR(errmsgs, "--watch-mode argument missing");
      return false;
   }
   DBGMSF(parser_debug, "sval=|%s|", sval);
   char * v2 = strdup_uc(sval);
   bool ok = true;

   if (is_abbrev(v2, "POLL", 3))      parsed_cmd->watch_mode = Watch_Mode_Poll;
#ifdef USE_X11
   else if (is_abbrev(v2, "XEVENT", 3)) parsed_cmd->watch_mode = Watch_Mode_Xevent;
#endif
   else if (is_abbrev(v2, "UDEV", 3))  parsed_cmd->watch_mode = Watch_Mode_Udev;
   else if (is_abbrev(v2, "DYNAMIC", 3)) parsed_cmd->watch_mode = Watch_Mode_Dynamic;
   else {
      EMIT_PARSER_ERROR(errmsgs, "Invalid watch-mode: %s", sval);
      ok = false;
   }
   free(v2);
   return ok;
}

static bool parse_trace_classes(gchar** trace_classes, Parsed_Cmd* parsed_cmd, GPtrArray* errmsgs) {
   if (!trace_classes) return true;
   bool parsing_ok = true;
   DDCA_Trace_Group traceClasses = 0x00;

   for (int ndx = 0; trace_classes[ndx] != NULL; ndx++) {
      char * token = trace_classes[ndx];
      strupper(token);
      if (streq(token, "ALL") || streq(token, "*")) {
         traceClasses = DDCA_TRC_ALL;
      } else {
         DDCA_Trace_Group tg = trace_class_name_to_value(token);
         if (tg) traceClasses |= tg;
         else {
            EMIT_PARSER_ERROR(errmsgs, "Invalid trace group: %s", token);
            parsing_ok = false;
         }
      }
   }
   parsed_cmd->traced_groups = traceClasses;
   return parsing_ok;
}

bool parse_syslog_level(const char * sval, DDCA_Syslog_Level * result_loc, GPtrArray * errmsgs) {
   assert(sval && result_loc);
   DBGF(parser_debug, "sval=|%s|", sval);

   *result_loc = syslog_level_name_to_value(sval);
   if (*result_loc == DDCA_SYSLOG_NOT_SET) {
      EMIT_PARSER_ERROR(errmsgs, "Invalid syslog level: %s", sval);
      EMIT_PARSER_ERROR(errmsgs, "Valid values are %s", valid_syslog_levels_string);
      return false;
   }
   DBGF(parser_debug, "Returning true, *result_loc = %d", *result_loc);
   return true;
}

static bool parse_setvcp_args(Parsed_Cmd * parsed_cmd, GPtrArray* errmsgs) {
   int argpos = 0;
   while (argpos < parsed_cmd->argct) {
      Parsed_Setvcp_Args psv;
      if (!any_one_byte_hex_string_to_byte_in_buf(parsed_cmd->args[argpos++], &psv.feature_code)) {
         EMIT_PARSER_ERROR(errmsgs, "Invalid feature code: %s", parsed_cmd->args[argpos - 1]);
         return false;
      }
      if (argpos >= parsed_cmd->argct) {
         EMIT_PARSER_ERROR(errmsgs, "Missing feature value");
         return false;
      }
      psv.feature_value_type = VALUE_TYPE_ABSOLUTE;
      if (streq(parsed_cmd->args[argpos], "+") || streq(parsed_cmd->args[argpos], "-")) {
         psv.feature_value_type = streq(parsed_cmd->args[argpos++], "+") ? VALUE_TYPE_RELATIVE_PLUS : VALUE_TYPE_RELATIVE_MINUS;
         if (argpos >= parsed_cmd->argct) {
            EMIT_PARSER_ERROR(errmsgs, "Missing feature value");
            return false;
         }
      }
      psv.feature_value = g_strdup(parsed_cmd->args[argpos++]);
      g_array_append_val(parsed_cmd->setvcp_values, psv);
   }
   return true;
}

static bool parse_discard_args(Parsed_Cmd * parsed_cmd, GPtrArray* errmsgs) {
   assert(parsed_cmd->argct == 1 || parsed_cmd->argct == 2);
   strupper(parsed_cmd->args[0]);
   if (parsed_cmd->argct == 2)
      strupper(parsed_cmd->args[1]);

   bool parsing_ok = true;
   if (parsed_cmd->argct == 1) {
      if (is_abbrev(parsed_cmd->args[0], "CACHES", 5)) parsed_cmd->discarded_cache_types = ALL_CACHES;
      else parsing_ok = false;
   } else {
      if (!is_abbrev(parsed_cmd->args[1], "CACHES", 5)) parsing_ok = false;
      else {
         if (is_abbrev(parsed_cmd->args[0], "CAPABILITIES", 3))      parsed_cmd->discarded_cache_types = CAPABILITIES_CACHE;
         else if (is_abbrev(parsed_cmd->args[0], "DSA", 3))          parsed_cmd->discarded_cache_types = DSA2_CACHE;
         else if (is_abbrev(parsed_cmd->args[0], "ALL", 3))          parsed_cmd->discarded_cache_types = ALL_CACHES;
         else parsing_ok = false;
      }
   }

   if (!parsing_ok) {
      char * s = g_strdup_printf("%s %s", parsed_cmd->args[0], (parsed_cmd->argct > 1) ? parsed_cmd->args[1] : "");
      EMIT_PARSER_ERROR(errmsgs, "Unrecognized DISCARD argument(s): %s", s);
      g_free(s);
   }
   return parsing_ok;
}

static void report_ddcutil_build_info(void) {
   printf("Built %s at %s\n", BUILD_DATE, BUILD_TIME);
#ifdef ENABLE_USB
   printf("Built with support for displays using USB for MCCS communication.\n");
#else
   printf("Built without support for displays using USB for MCCS communication.\n");
#endif
#ifdef ENABLE_FAILSIM
   printf("Built with function failure simulation.\n");
#else
   printf("Built without function failure simulation.\n");
#endif
#ifdef USE_LIBDRM
   printf("Built with libdrm services.\n");
#else
   printf("Built without libdrm services.\n");
#endif
   puts("");
}

/* ==========================================================================
 * Static Option Tables & Parser Context
 * ========================================================================== */

static GOptionContext *
create_parser_context(GOptionGroup *all_options, bool preparse_verbose, bool preparse_terse)
{
   GOptionContext *context = g_option_context_new("- DDC query and manipulation");
   g_option_context_set_main_group(context, all_options);

   char *help_summary = NULL;
   if (preparse_verbose) {
      char *cmd_args_help = assemble_command_argument_help();
      const char *pieces[] = {commands_list_help, "\n", cmd_args_help};
      help_summary = strjoin(pieces, 3, NULL);
      free(cmd_args_help);
   } else {
      help_summary = g_strdup(commands_list_help);
   }

   char *help_description = NULL;
   if (preparse_verbose) {
      const char *pieces[] = {
         monitor_selection_option_help,
         tracing_multiple_call_option_help, "\n",
         trcfunc_multiple_call_option_help, "\n",
         trcfile_multiple_call_option_help, "\n",
         stats_multiple_call_option_help, "\n",
         maxtries_option_help,
         NULL
      };
      help_description = strjoin(pieces, -1, NULL);
   } else if (!preparse_terse) {
      help_description = g_strdup("For detailed help, use option \"--verbose\"\n"
                                  "To see all options, use option \"--hh\"");
   }

   g_option_context_set_summary(context, help_summary);
   free(help_summary);

   g_option_context_set_description(context, help_description);
   free(help_description);

   g_option_context_set_help_enabled(context, true);
   return context;
}

static bool
apply_generic_debug_flags(Parsed_Cmd *parsed_cmd, Parser_Work_Context *ctx, GPtrArray *errmsgs)
{
   bool ok = true;
   int *i_targets[16] = {
      &parsed_cmd->i1,  &parsed_cmd->i2,  &parsed_cmd->i3,  &parsed_cmd->i4,
      &parsed_cmd->i5,  &parsed_cmd->i6,  &parsed_cmd->i7,  &parsed_cmd->i8,
      &parsed_cmd->i9,  &parsed_cmd->i10, &parsed_cmd->i11, &parsed_cmd->i12,
      &parsed_cmd->i13, &parsed_cmd->i14, &parsed_cmd->i15, &parsed_cmd->i16
   };

   for (int i = 0; i < 16; i++) {
      if (ctx->i_works[i]) {
         bool p_ok = parse_int_work(ctx->i_works[i], i_targets[i], errmsgs);
         if (p_ok) parsed_cmd->flags2 |= I_FLAG2_MASKS[i];
         ok &= p_ok;
         free(ctx->i_works[i]);
         ctx->i_works[i] = NULL;
      }
   }

   for (int i = 0; i < 32; i++) {
      if (ctx->f_flags[i]) parsed_cmd->flags2 |= F_FLAG2_MASKS[i];
   }

   return ok;
}

/* ==========================================================================
 * Low-CCN Subcommand Validators
 * ========================================================================== */

static bool validate_subcommand_lookup(Parsed_Cmd *parsed_cmd, char **cmd_and_args, Cmd_Desc **out_cmdInfo, GPtrArray *errmsgs) {
   char *cmd = cmd_and_args[0];
   Cmd_Desc *cmdInfo = find_command(cmd);
   if (cmdInfo == NULL) {
      EMIT_PARSER_ERROR(errmsgs, "Unrecognized ddcutil command: %s", cmd);
      return false;
   }
   *out_cmdInfo = cmdInfo;
   parsed_cmd->cmd_id = cmdInfo->cmd_id;
   return true;
}

static bool validate_subcommand_arguments_count(Parsed_Cmd *parsed_cmd, char **cmd_and_args, Cmd_Desc *cmdInfo, GPtrArray *errmsgs) {
   int min_arg_ct = cmdInfo->min_arg_ct;
   int max_arg_ct = cmdInfo->max_arg_ct;
   int argctr = 1;

   while (cmd_and_args[argctr] != NULL) {
      if (argctr > max_arg_ct) {
         EMIT_PARSER_ERROR(errmsgs, "Too many arguments");
         return false;
      }
      parsed_cmd->args[argctr - 1] = g_strdup(cmd_and_args[argctr]);
      argctr++;
   }
   parsed_cmd->argct = argctr - 1;

   if (argctr <= min_arg_ct) {
      EMIT_PARSER_ERROR(errmsgs, "Missing argument(s)");
      return false;
   }
   return true;
}

static bool validate_subcommand_semantics(Parsed_Cmd *parsed_cmd, Cmd_Desc *cmdInfo, GPtrArray *errmsgs) {
   bool parsing_ok = true;
   if ((parsed_cmd->cmd_id == CMDID_VCPINFO || parsed_cmd->cmd_id == CMDID_GETVCP) &&
       !(parsed_cmd->fref = parse_feature_ids_or_subset(parsed_cmd->cmd_id, parsed_cmd->args, parsed_cmd->argct))) {
      char *feature_str = strjoin((const char **)parsed_cmd->args, parsed_cmd->argct, " ");
      EMIT_PARSER_ERROR(errmsgs, "Invalid feature code(s) or subset: %s", feature_str);
      free(feature_str);
      parsing_ok = false;
   }

   if (parsed_cmd->cmd_id == CMDID_VCPINFO)
      parsed_cmd->flags &= ~CMD_FLAG_NOTABLE;

   if (parsed_cmd->cmd_id == CMDID_DISCARD_CACHE && !parse_discard_args(parsed_cmd, errmsgs))
      parsing_ok = false;

   if (parsed_cmd->cmd_id == CMDID_GETVCP && (parsed_cmd->flags & CMD_FLAG_WO_ONLY)) {
      fprintf(stdout, "Ignoring option --wo-only\n");
      parsed_cmd->flags &= ~CMD_FLAG_WO_ONLY;
   }

   if (parsed_cmd->cmd_id == CMDID_SETVCP && !parse_setvcp_args(parsed_cmd, errmsgs))
      parsing_ok = false;

   if (!dsel_is_empty(parsed_cmd->dsel) && !(cmdInfo->supported_options & Option_Explicit_Display)) {
      EMIT_PARSER_ERROR(errmsgs, "%s does not support explicit display option\n", cmdInfo->cmd_name);
      parsing_ok = false;
   }
   return parsing_ok;
}

static bool validate_subcommand_args(Parsed_Cmd *parsed_cmd, char **cmd_and_args, GPtrArray *errmsgs) {
   Cmd_Desc *cmdInfo = NULL;
   if (!validate_subcommand_lookup(parsed_cmd, cmd_and_args, &cmdInfo, errmsgs)) return false;
   if (!validate_subcommand_arguments_count(parsed_cmd, cmd_and_args, cmdInfo, errmsgs)) return false;
   return validate_subcommand_semantics(parsed_cmd, cmdInfo, errmsgs);
}

static void unhide_options(GOptionEntry * options) {
   for (GOptionEntry * cur = options; cur->long_name; cur++) {
      cur->flags &= ~G_OPTION_FLAG_HIDDEN;
   }
}

/* ==========================================================================
 * Low-CCN Option Validators
 * ========================================================================== */

static void assign_cmd_flags(Parsed_Cmd *parsed_cmd, Parser_Work_Context *ctx) {
   bool verify_flag = ctx->verify_set ? true : (ctx->noverify_set ? false : DEFAULT_SETVCP_VERIFY);

#define SET_CMDFLAG(_bit, _flag) do { if (_flag) parsed_cmd->flags |= _bit; } while(0)
#define SET_CLR_CMDFLAG(_bit, _flag) do { if (_flag) parsed_cmd->flags |= _bit; else parsed_cmd->flags &= ~_bit; } while(0)

   SET_CMDFLAG(CMD_FLAG_VERBOSE_STATS,     verbose_stats);
   SET_CMDFLAG(CMD_FLAG_INTERNAL_STATS,    internal_stats);
   SET_CMDFLAG(CMD_FLAG_DDCDATA,           ctx->ddc_flag);
   SET_CMDFLAG(CMD_FLAG_FORCE_SLAVE_ADDR,  ctx->force_slave_flag);
   SET_CMDFLAG(CMD_FLAG_TIMESTAMP_TRACE,   ctx->timestamp_trace_flag);
   SET_CMDFLAG(CMD_FLAG_WALLTIME_TRACE,    ctx->wall_timestamp_trace_flag);
   SET_CMDFLAG(CMD_FLAG_THREAD_ID_TRACE,   ctx->thread_id_trace_flag);
   SET_CMDFLAG(CMD_FLAG_PROCESS_ID_TRACE,  ctx->process_id_trace_flag);
   SET_CMDFLAG(CMD_FLAG_VERIFY,            verify_flag);
   SET_CMDFLAG(CMD_FLAG_REPORT_FREED_EXCP, ctx->report_freed_excp_flag);
   SET_CMDFLAG(CMD_FLAG_NOTABLE,           ctx->notable_flag);
   SET_CMDFLAG(CMD_FLAG_SHOW_UNSUPPORTED,  ctx->show_unsupported_flag);
   SET_CMDFLAG(CMD_FLAG_RW_ONLY,           ctx->rw_only);
   SET_CMDFLAG(CMD_FLAG_RO_ONLY,           ctx->ro_only);
   SET_CMDFLAG(CMD_FLAG_WO_ONLY,           ctx->wo_only);
   SET_CMDFLAG(CMD_FLAG_FORCE_UNRECOGNIZED_VCP_CODE, ctx->allow_unrecognized_feature_flag);
   SET_CLR_CMDFLAG(CMD_FLAG_ENABLE_UDF,    ctx->enable_udf);
#ifdef ENABLE_USB
   SET_CMDFLAG(CMD_FLAG_ENABLE_USB,        ctx->enable_usb);
#endif
   SET_CMDFLAG(CMD_FLAG_EDP_ALWAYS_LAPTOP, ctx->edp_always_laptop_flag);
   SET_CMDFLAG(CMD_FLAG_DSA2,              ctx->enable_dsa2);
   SET_CMDFLAG(CMD_FLAG_DEFER_SLEEPS,      ctx->deferred_sleep_flag);
#ifdef WATCH_DISPLAYS
   SET_CMDFLAG(CMD_FLAG_WATCH_DISPLAY_EVENTS, ctx->enable_watch_displays);
#endif
   SET_CMDFLAG(CMD_FLAG_DISABLE_API,       ctx->disable_api_flag);
   SET_CMDFLAG(CMD_FLAG_X52_NO_FIFO,       ctx->x52_no_fifo_flag);
   SET_CMDFLAG(CMD_FLAG_SHOW_SETTINGS,     ctx->show_settings_flag);
   SET_CMDFLAG(CMD_FLAG_I2C_IO_FILEIO,     ctx->i2c_io_fileio_flag);
   SET_CMDFLAG(CMD_FLAG_I2C_IO_IOCTL,      ctx->i2c_io_ioctl_flag);
   SET_CMDFLAG(CMD_FLAG_QUICK,             ctx->quick_flag);
   SET_CMDFLAG(CMD_FLAG_MOCK,              ctx->mock_data_flag);
   SET_CMDFLAG(CMD_FLAG_PROFILE_API,       ctx->profile_api_flag);
   SET_CMDFLAG(CMD_FLAG_TRACE_TO_SYSLOG_ONLY, ctx->trace_to_syslog_only_flag);
   SET_CMDFLAG(CMD_FLAG_TRACE_TO_SYSLOG,   ctx->trace_to_syslog_flag);
   SET_CMDFLAG(CMD_FLAG_STATS_TO_SYSLOG,   ctx->stats_to_syslog_only_flag);
   SET_CMDFLAG(CMD_FLAG_NULL_MSG_INDICATES_UNSUPPORTED_FEATURE, ctx->null_msg_for_unsupported_flag);
   SET_CMDFLAG(CMD_FLAG_HEURISTIC_UNSUPPORTED_FEATURES, ctx->enable_heuristic_unsupported_flag);
   SET_CMDFLAG(CMD_FLAG_SKIP_DDC_CHECKS,   ctx->skip_ddc_checks_flag);
   SET_CMDFLAG(CMD_FLAG_FLOCK,             ctx->enable_flock);
   SET_CMDFLAG(CMD_FLAG_ENABLE_TRACED_FUNCTION_STACK, ctx->enable_tfs);
   SET_CMDFLAG(CMD_FLAG_TRACED_FUNCTION_STACK_ERRORS_FATAL, ctx->traced_function_stack_errors_fatal_flag);

   SET_CLR_CMDFLAG(CMD_FLAG_TRY_GET_EDID_FROM_SYSFS,    ctx->try_get_edid_sysfs);
   SET_CLR_CMDFLAG(CMD_FLAG_ENABLE_CACHED_CAPABILITIES, ctx->enable_cc);
   SET_CLR_CMDFLAG(CMD_FLAG_ENABLE_CACHED_DISPLAYS,     ctx->enable_cd);

#undef SET_CMDFLAG
#undef SET_CLR_CMDFLAG
}

static void validate_deprecated_options(Parser_Work_Context *ctx, GPtrArray *errmsgs) {
   if (ctx->reduce_sleeps) EMIT_PARSER_ERROR(errmsgs, "Deprecated option ignored: --enable-sleep-less, --disable-sleep-less, etc.");
   if (ctx->timeout_i2c)    EMIT_PARSER_ERROR(errmsgs, "Deprecated option ignored: --timeout-i2c-io");
   if (ctx->force) {
      EMIT_PARSER_ERROR(errmsgs, "Deprecated option --force: Use --permit-unknown-feature");
      ctx->allow_unrecognized_feature_flag = ctx->force;
   }
   if (ctx->enable_cd) EMIT_PARSER_ERROR(errmsgs, "Warning: Experimental display information caching enabled");
   if (ctx->async) {
      EMIT_PARSER_ERROR(errmsgs, "Deprecated option ignored: --async.");
      EMIT_PARSER_ERROR(errmsgs, "Use --i2c-bus-checks-async-min (experimental) or --ddc-checks-async-min");
   }
}

static bool validate_mutually_exclusive_options(Parser_Work_Context *ctx, GPtrArray *errmsgs) {
   bool ok = true;
   int rwo_flag_ct = (ctx->rw_only ? 1 : 0) + (ctx->ro_only ? 1 : 0) + (ctx->wo_only ? 1 : 0);
   if (rwo_flag_ct > 1) {
      EMIT_PARSER_ERROR(errmsgs, "Options -rw-only, --ro-only, --wo-only are mutually exclusive");
      ok = false;
   }

   if (ctx->verify_set && ctx->noverify_set) {
      EMIT_PARSER_ERROR(errmsgs, "Both --verify and --noverify specified");
      ok = false;
   }
   return ok;
}

static bool validate_libddcutil_exclusive_options(Parsed_Cmd *parsed_cmd, Parser_Work_Context *ctx, Execution_Mode parser_mode, GPtrArray *errmsgs) {
   bool ok = true;
   if (parser_mode == MODE_LIBDDCUTIL) return ok;

   if (parsed_cmd->traced_api_calls)  { EMIT_PARSER_ERROR(errmsgs, "libddcutil only option: --trcapi"); ok = false; }
   if (ctx->profile_api_flag)          { EMIT_PARSER_ERROR(errmsgs, "libddcutil only option: --profile-api"); ok = false; }
   if (parsed_cmd->trace_destination) { EMIT_PARSER_ERROR(errmsgs, "libddcutil only option: --libddcutil-trace-file"); ok = false; }
#ifdef WATCH_DISPLAYS
   if (!ctx->enable_watch_displays)    { EMIT_PARSER_ERROR(errmsgs, "libddcutil only option: --disable-watch-displays"); ok = false; }
#endif
   if (ctx->disable_api_flag)          { EMIT_PARSER_ERROR(errmsgs, "libddcutil only option: --disable-api"); ok = false; }

   return ok;
}

static bool validate_parsed_options(Parsed_Cmd *parsed_cmd, Parser_Work_Context *ctx, Execution_Mode parser_mode, GPtrArray *errmsgs) {
   validate_deprecated_options(ctx, errmsgs);

   bool ok = validate_mutually_exclusive_options(ctx, errmsgs);

   if (parsed_cmd->backtraced_functions && !ctx->enable_tfs) {
      EMIT_PARSER_ERROR(errmsgs, "Option --trcback forces --enable-traced-function-stack");
      ctx->enable_tfs = true;
   }

   ok &= validate_libddcutil_exclusive_options(parsed_cmd, ctx, parser_mode, errmsgs);
   return ok;
}

/* ==========================================================================
 * Low-CCN Parameter Processors
 * ========================================================================== */

static bool process_numeric_and_string_parms(Parsed_Cmd *parsed_cmd, Parser_Work_Context *ctx, DDCA_Syslog_Level *parsed_syslog_level, GPtrArray *errmsgs) {
   bool ok = true;
   if (ctx->maxtry) { ok &= parse_maxtrywork(ctx->maxtry, parsed_cmd, errmsgs); FREE(ctx->maxtry); }
   if (ctx->mccs)   { ok &= parse_mccswork(ctx->mccs, parsed_cmd, errmsgs); FREE(ctx->mccs); }

   if (ctx->syslog) {
      DDCA_Syslog_Level level;
      if (parse_syslog_level(ctx->syslog, &level, errmsgs)) *parsed_syslog_level = level;
      else ok = false;
      FREE(ctx->syslog);
   }

   if (ctx->i2c_src_addr) {
      int ival;
      if (parse_int_work(ctx->i2c_src_addr, &ival, errmsgs) && ival >= 0 && ival <= 255) {
         parsed_cmd->flags |= CMD_FLAG_EXPLICIT_I2C_SOURCE_ADDR;
         parsed_cmd->explicit_i2c_source_addr = (uint8_t)ival;
      } else {
         if (ctx->i2c_src_addr) EMIT_PARSER_ERROR(errmsgs, "Source address must be a single byte value");
         ok = false;
      }
      FREE(ctx->i2c_src_addr);
   }

   if (ctx->sleep_mult) {
      float multiplier = 0.0f;
      if (parse_sleep_multiplier(ctx->sleep_mult, &multiplier, errmsgs)) {
         parsed_cmd->sleep_multiplier = multiplier;
         parsed_cmd->flags |= CMD_FLAG_EXPLICIT_SLEEP_MULTIPLIER;
      } else ok = false;
      FREE(ctx->sleep_mult);
   }

   if (ctx->min_dyn_sleep) {
      ok &= parse_sleep_multiplier(ctx->min_dyn_sleep, &parsed_cmd->min_dynamic_multiplier, errmsgs);
      FREE(ctx->min_dyn_sleep);
   }
   return ok;
}

static bool process_cache_and_failsim_parms(Parser_Work_Context *ctx, Parsed_Cmd *parsed_cmd, GPtrArray *errmsgs) {
   bool ok = true;
   if (discarded_caches_work) {
      parsed_cmd->discarded_cache_types = discarded_caches_work;
      parsed_cmd->flags |= CMD_FLAG_DISCARD_CACHES;
   }
   if (ctx->discard_cached_capabilities_flag) {
      parsed_cmd->discarded_cache_types |= CAPABILITIES_CACHE;
      parsed_cmd->flags |= CMD_FLAG_DISCARD_CACHES;
   }
   if (ctx->discard_dsa_cache_flag) {
      parsed_cmd->discarded_cache_types |= DSA2_CACHE;
      parsed_cmd->flags |= CMD_FLAG_DISCARD_CACHES;
   }

   if (ctx->failsim_fn) {
#ifdef ENABLE_FAILSIM
      parsed_cmd->flags |= CMD_FLAG_ENABLE_FAILSIM;
      parsed_cmd->failsim_control_fn = ctx->failsim_fn;
#else
      EMIT_PARSER_ERROR(errmsgs, "ddcutil not built with failure simulation support. --failsim option invalid.");
      ok = false;
#endif
   }
   return ok;
}

static bool process_float_and_usb_parms(Parser_Work_Context *ctx, Parsed_Cmd *parsed_cmd, GPtrArray *errmsgs) {
   bool ok = true;
   if (ctx->fl1) {
      bool fl_ok = str_to_float(ctx->fl1, &parsed_cmd->fl1);
      if (fl_ok) parsed_cmd->flags2 |= CMD_FLAG2_FL1_SET;
      else EMIT_PARSER_ERROR(errmsgs, "Invalid floating point number: %s", ctx->fl1);
      ok &= fl_ok;
      FREE(ctx->fl1);
   }

   if (ctx->fl2) {
      bool fl_ok = str_to_float(ctx->fl2, &parsed_cmd->fl2);
      if (fl_ok) parsed_cmd->flags2 |= CMD_FLAG2_FL2_SET;
      else EMIT_PARSER_ERROR(errmsgs, "Invalid floating point number: %s", ctx->fl2);
      ok &= fl_ok;
      FREE(ctx->fl2);
   }

#ifdef ENABLE_USB
   if (ctx->ignored_vid_pid) {
      int ndx = 0;
      for (char * cur = ctx->ignored_vid_pid[ndx]; cur && ndx < 10; cur = ctx->ignored_vid_pid[++ndx]) {
         uint16_t vid, pid;
         if (!parse_colon_separated_vid_pid(cur, &vid, &pid)) {
            EMIT_PARSER_ERROR(errmsgs, "Invalid vid:pid value: %s", cur);
            ok = false;
         } else if (parsed_cmd->ignored_usb_vid_pid_ct < IGNORED_VID_PID_MAX) {
            parsed_cmd->ignored_usb_vid_pids[parsed_cmd->ignored_usb_vid_pid_ct++] = (vid << 16) | pid;
         } else {
            EMIT_PARSER_ERROR(errmsgs, "Too many ignore-usb-vid-pid values");
            ok = false;
         }
      }
      ntsa_free(ctx->ignored_vid_pid, true);
   }
#endif
   return ok;
}

static bool process_parsed_values(Parsed_Cmd *parsed_cmd, Parser_Work_Context *ctx, DDCA_Syslog_Level *parsed_syslog_level, GPtrArray *errmsgs) {
   bool ok = process_cache_and_failsim_parms(ctx, parsed_cmd, errmsgs);

   ok &= parse_display_identifier(parsed_cmd, errmsgs, ctx->dispwork, ctx->buswork, ctx->hidwork, usbwork, ctx->edidwork, ctx->mfg_id_work, ctx->modelwork, ctx->snwork);
   FREE(usbwork); FREE(ctx->edidwork); FREE(ctx->mfg_id_work); FREE(ctx->modelwork); FREE(ctx->snwork);

   ok &= process_numeric_and_string_parms(parsed_cmd, ctx, parsed_syslog_level, errmsgs);
   ok &= process_float_and_usb_parms(ctx, parsed_cmd, errmsgs);

   if (ctx->watch_mode) {
      ok &= parse_watch_mode(ctx->watch_mode, parsed_cmd, errmsgs);
      FREE(ctx->watch_mode);
   } else {
      parsed_cmd->watch_mode = DEFAULT_WATCH_MODE;
   }

   if (ctx->edid_read_size_work != -1 && ctx->edid_read_size_work != 128 && ctx->edid_read_size_work != 0 && ctx->edid_read_size_work != 256) {
      EMIT_PARSER_ERROR(errmsgs, "Invalid EDID read size: %d", ctx->edid_read_size_work);
      ok = false;
   } else {
      parsed_cmd->edid_read_size = ctx->edid_read_size_work;
   }

   return ok;
}

/* ==========================================================================
 * Static GOption Entry Definitions & Context Builders
 * ========================================================================== */

static GOptionEntry preparser_options[] = {
   {"hh", '\0', 0, G_OPTION_ARG_NONE, NULL, "Show hidden options", NULL},
   {.long_name = NULL},
};

static GOptionEntry initial_options[] = {
   {"verbose", 'v', G_OPTION_FLAG_NO_ARG, G_OPTION_ARG_CALLBACK, output_arg_func, "Show extended detail", NULL},
   {"terse",   't', G_OPTION_FLAG_NO_ARG, G_OPTION_ARG_CALLBACK, output_arg_func, "Show brief detail", NULL},
   {"brief",  '\0', G_OPTION_FLAG_NO_ARG, G_OPTION_ARG_CALLBACK, output_arg_func, "Show brief detail", NULL},
   {"vv",     '\0', G_OPTION_FLAG_NO_ARG | G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_CALLBACK, output_arg_func, "Show extra verbose detail", NULL},
   {"very-verbose", '\0', G_OPTION_FLAG_NO_ARG | G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_CALLBACK, output_arg_func, "Show extra verbose detail", NULL},
   {"settings",'\0', 0, G_OPTION_ARG_NONE, NULL, "Show current settings", NULL},
   {"version", 'V', 0, G_OPTION_ARG_NONE, NULL, "Show ddcutil version", NULL},
   {"noconfig",'\0', 0, G_OPTION_ARG_NONE, NULL, "Do not process configuration file", NULL},
   {.long_name = NULL},
};

static GOptionEntry ddcutil_only_options[] = {
   {"display", 'd',  0, G_OPTION_ARG_INT,    NULL, "Display number", "number"},
   {"dis",    '\0',  0, G_OPTION_ARG_INT,    NULL, "Display number", "number"},
   {"bus",     'b',  0, G_OPTION_ARG_INT,    NULL, "I2C bus number", "busnum"},
   {"hiddev", '\0',  0, G_OPTION_ARG_INT,    NULL, "hiddev device number", "number"},
   {"usb",     'u',  0, G_OPTION_ARG_STRING, &usbwork, "USB bus and device numbers", "busnum.devicenum"},
   {"mfg",     'g',  0, G_OPTION_ARG_STRING, NULL, "Monitor manufacturer code", "mfg_id"},
   {"model",   'l',  0, G_OPTION_ARG_STRING, NULL, "Monitor model", "model name"},
   {"sn",      'n',  0, G_OPTION_ARG_STRING, NULL, "Monitor serial number", "serial number"},
   {"edid",    'e',  0, G_OPTION_ARG_STRING, NULL, "Monitor EDID", "256 char hex string"},
   {"show-unsupported", 'U', 0, G_OPTION_ARG_NONE, NULL, "Report unsupported features", NULL},
   {"notable", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Exclude table type feature codes", NULL},
   {"no-table",'\0', 0, G_OPTION_ARG_NONE, NULL, "Exclude table type feature codes", NULL},
   {"show-table",'\0', G_OPTION_FLAG_REVERSE, G_OPTION_ARG_NONE, NULL, "Report table type feature codes", NULL},
   {"rw",      '\0', 0, G_OPTION_ARG_NONE, NULL, "Include only RW features", NULL},
   {"ro",      '\0', 0, G_OPTION_ARG_NONE, NULL, "Include only RO features", NULL},
   {"wo",      '\0', 0, G_OPTION_ARG_NONE, NULL, "Include only WO features", NULL},
   {NULL, '\0', 0, 0, NULL, NULL, NULL},
};

static GOptionEntry common_options[] = {
   {"ddc",     '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Report DDC protocol and data errors", NULL},
   {"ddcdata", '\0', 0, G_OPTION_ARG_NONE, NULL, "Report DDC protocol and data errors", NULL},
   {"stats",   's', G_OPTION_FLAG_OPTIONAL_ARG, G_OPTION_ARG_CALLBACK, stats_arg_func, "Show performance statistics", "stats type"},
   {"vstats",  '\0', G_OPTION_FLAG_OPTIONAL_ARG, G_OPTION_ARG_CALLBACK, stats_arg_func, "Show detailed performance statistics", "stats type"},
   {"istats",  '\0', G_OPTION_FLAG_OPTIONAL_ARG, G_OPTION_ARG_CALLBACK, stats_arg_func, "Show detailed and internal performance statistics", "stats type"},
   {"profile-api",'\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Profile API calls", NULL},
   {"syslog",  '\0', 0, G_OPTION_ARG_STRING, NULL, "System log level", NULL},
   {"enable-capabilities-cache", '\0', 0, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"disable-capabilities-cache", '\0', G_OPTION_FLAG_REVERSE, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"enable-displays-cache", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"disable-displays-cache", '\0', G_OPTION_FLAG_REVERSE|G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"sleep-multiplier", '\0', 0, G_OPTION_ARG_STRING, NULL, "Multiplication factor for DDC sleeps", "number"},
   {"enable-dynamic-sleep", '\0', 0, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"disable-dynamic-sleep", '\0', G_OPTION_FLAG_REVERSE, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"min-dynamic-multiplier", '\0', 0, G_OPTION_ARG_STRING, NULL, "Lowest allowed dynamic sleep multiplier", "number"},
   {"async",   '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Enable asynchronous display detection (deprecated)", NULL},
   {"i2c-bus-checks-async-min",'\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_INT, NULL, NULL, NULL},
   {"ddc-checks-async-min",    '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_INT, NULL, NULL, NULL},
   {"skip-ddc-checks",'\0', 0, G_OPTION_ARG_NONE, NULL, "Skip initial DDC checks", NULL},
   {"lazy-sleep",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Delay sleeps if possible", NULL},
   {"less-sleep" , '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Deprecated", NULL},
   {"discard-cache", '\0', G_OPTION_FLAG_OPTIONAL_ARG, G_OPTION_ARG_CALLBACK, discard_cache_arg_func, "Discard performance caches", "cache type"},
   {"discard-capabilities-cache", '\0', 0, G_OPTION_ARG_NONE, NULL, "Discard capabilities cache", NULL},
   {"discard-dynamic-sleep-cache", '\0', 0, G_OPTION_ARG_NONE, NULL, "Discard dynamic sleep cache", NULL},
   {"maxtries",         '\0', 0, G_OPTION_ARG_STRING, NULL, "Max try adjustment", "comma separated list"},
   {"verify",           '\0', 0, G_OPTION_ARG_NONE,   NULL, "Verify setvcp value", NULL},
   {"noverify",         '\0', 0, G_OPTION_ARG_NONE,   NULL, "Do not verify setvcp value", NULL},
   {"mccs",             '\0', 0, G_OPTION_ARG_STRING, NULL, "Tailor feature handling to MCCS version", "major.minor"},
   {"enable-udf",       '\0', 0, G_OPTION_ARG_NONE,   NULL, NULL, NULL},
   {"disable-udf",      '\0', G_OPTION_FLAG_REVERSE,  G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"enable-heuristic-unsupported", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"disable-heuristic-unsupported", '\0', G_OPTION_FLAG_REVERSE|G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"enable-flock",     '\0', 0, G_OPTION_ARG_NONE,   NULL, NULL, NULL},
   {"disable-flock",    '\0', G_OPTION_FLAG_REVERSE,  G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"enable-try-get-edid-from-sysfs", '\0', 0, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"disable-try-get-edid-from-sysfs", '\0', G_OPTION_FLAG_REVERSE, G_OPTION_ARG_NONE, NULL, NULL, NULL},
#ifdef WATCH_DISPLAYS
   {"disable-watch-displays", '\0', G_OPTION_FLAG_REVERSE, G_OPTION_ARG_NONE, NULL, "Do not watch for display change events", NULL},
   {"watch-mode", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "How to watch for display changes", NULL},
#ifdef USE_X11
   {"xevent-watch-loop-millisec", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_INT, NULL, "Loop delay for mode XEVENT", "milliseconds"},
#endif
   {"poll-watch-loop-millisec", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_INT, NULL, "Loop delay for mode POLL", "milliseconds"},
#endif
   {"disable-api", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Completely disable API", NULL},
#ifdef ENABLE_USB
   {"enable-usb",  '\0', G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"disable-usb", '\0', G_OPTION_FLAG_REVERSE, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"edp-ambiguous", '\0', G_OPTION_FLAG_HIDDEN | G_OPTION_FLAG_REVERSE, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"ignore-usb-vid-pid", '\0', 0, G_OPTION_ARG_STRING_ARRAY, NULL, "USB device to ignore", "vid:pid"},
   {"ignore-hiddev", '\0', 0, G_OPTION_ARG_CALLBACK, ignored_hiddev_arg_func, "USB device to ignore", "hiddev number"},
#endif
   {"ignore-bus",    '\0', 0, G_OPTION_ARG_CALLBACK, ignored_busno_arg_func, "I2C bus to ignore", "bus number"},
   {"disable-ddc",   '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING_ARRAY, NULL, "Disable DDC for monitor", "monitor model id"},
   {"ignore-mmid",   '\0', 0, G_OPTION_ARG_STRING_ARRAY, NULL, "Disable DDC for monitor", "monitor model id"},
   {"force-slave-address", '\0', 0, G_OPTION_ARG_NONE, NULL, "Force I2C slave address", NULL},
   {"use-file-io",   '\0', 0, G_OPTION_ARG_NONE, NULL, "Use i2c-dev write()/read() calls by default", NULL},
   {"use-ioctl-io",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Use i2c-dev ioctl() calls by default", NULL},
   {"x52-no-fifo",   '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Feature x52 does not have a FIFO queue", NULL},
   {"edid-read-size",'\0', 0, G_OPTION_ARG_INT, NULL, "Number of EDID bytes to read", "128,256"},
   {"i2c-source-addr",'\0', 0, G_OPTION_ARG_STRING, NULL, "Alternative I2C source address", "source address"},
   {"force",   'f',  G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Deprecated", NULL},
   {"permit-unknown-feature", '\0', 0, G_OPTION_ARG_NONE, NULL, "setvcp of unrecognized feature ok", NULL},
   {"timeout-i2c-io",'\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Deprecated", NULL},
   {.long_name = NULL},
};

static GOptionEntry debug_options[] = {
   {"excp",       '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Report freed exceptions", NULL},
   {"trace",      '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING_ARRAY, NULL, "Trace classes", "trace class name"},
   {"trcapi",     '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING_ARRAY, NULL, "Trace API call", "function name"},
   {"trcfunc",    '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING_ARRAY, NULL, "Trace functions", "function name"},
   {"trcfrom",    '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING_ARRAY, NULL, "Trace call stack from function", "function name"},
   {"trcback",    '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING_ARRAY, NULL, "Report caller stack of function", "function name"},
   {"trcfile",    '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING_ARRAY, NULL, "Trace files", "file name"},
   {"enable-traced-function-stack", '\0', G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"disable-traced-function-stack",'\0', G_OPTION_FLAG_REVERSE, G_OPTION_ARG_NONE, NULL, NULL, NULL},
   {"timestamp",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Prepend trace msgs with elapsed time", NULL},
   {"wall-timestamp", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Prepend trace msgs with wall time", NULL},
   {"thread-id",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Prepend trace msgs with thread id", NULL},
   {"process-id", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Prepend trace msgs with process id", NULL},
   {"trace-to-syslog-only",'\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Direct trace output only to syslog", NULL},
   {"trace-to-syslog",'\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Direct trace output to syslog", NULL},
   {"libddcutil-trace-file",'\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "libddcutil trace file", "file name"},
   {"stats-to-syslog",'\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Direct stats to syslog", NULL},
   {"debug-parse",'\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Report parsed command", NULL},
   {"parse-only", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Terminate after parsing", NULL},
   {"failsim",    '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_FILENAME, NULL, "Enable simulation", "control file name"},
   {"quickenv",   '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Skip long running tests", NULL},
   {"enable-mock-data", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Enable mock feature values", NULL},
   {"force-null-msg-for-unsupported", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, "Simulate Null Msg indicates unsupported feature", NULL},
   {"i1",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 1",  NULL},
   {"i2",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 2",  NULL},
   {"i3",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 3",  NULL},
   {"i4",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 4",  NULL},
   {"i5",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 5",  NULL},
   {"i6",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 6",  NULL},
   {"i7",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 7",  NULL},
   {"i8",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 8",  NULL},
   {"i9",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 9",  NULL},
   {"i10", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 10", NULL},
   {"i11", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 11", NULL},
   {"i12", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 12", NULL},
   {"i13", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 13", NULL},
   {"i14", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 14", NULL},
   {"i15", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 15", NULL},
   {"i16", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special integer 16", NULL},
   {"fl1", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special float 1", NULL},
   {"fl2", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special float 2", NULL},
   {"f1",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 1",    NULL},
   {"f2",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 2",    NULL},
   {"f3",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 3",    NULL},
   {"f4",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 4",    NULL},
   {"f5",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 5",    NULL},
   {"f6",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 6",    NULL},
   {"f7",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 7",    NULL},
   {"f8",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 8",    NULL},
   {"f9",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 9",    NULL},
   {"f10", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 10",   NULL},
   {"f11", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 11",   NULL},
   {"f12", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 12",   NULL},
   {"f13", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 13",   NULL},
   {"f14", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 14",   NULL},
   {"f15", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 15",   NULL},
   {"f16", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 16",   NULL},
   {"f17", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 17",   NULL},
   {"f18", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 18",   NULL},
   {"f19", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 19",   NULL},
   {"f20", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 20",   NULL},
   {"f21", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 21",   NULL},
   {"f22", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 22",   NULL},
   {"f23", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 23",   NULL},
   {"f24", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 24",   NULL},
   {"f25", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 25",   NULL},
   {"f26", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 26",   NULL},
   {"f27", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 27",   NULL},
   {"f28", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 28",   NULL},
   {"f29", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 29",   NULL},
   {"f30", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 30",   NULL},
   {"f31", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 31",   NULL},
   {"f32", '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE,   NULL, "Special flag 32",   NULL},
   {"s1",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special string 1",  "string"},
   {"s2",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special string 2",  "string"},
   {"s3",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special string 3",  "string"},
   {"s4",  '\0', G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, "Special string 4",  "string"},
   {.long_name = NULL}
};

static void bind_option_pointers(Parser_Work_Context *ctx, Parsed_Cmd *parsed_cmd) {
   preparser_options[0].arg_data = &ctx->hidden_help;

   initial_options[5].arg_data = &ctx->show_settings_flag;
   initial_options[6].arg_data = &ctx->version;
   initial_options[7].arg_data = &ctx->disable_config_flag;

   ddcutil_only_options[0].arg_data = &ctx->dispwork;
   ddcutil_only_options[1].arg_data = &ctx->dispwork;
   ddcutil_only_options[2].arg_data = &ctx->buswork;
   ddcutil_only_options[3].arg_data = &ctx->hidwork;
   ddcutil_only_options[5].arg_data = &ctx->mfg_id_work;
   ddcutil_only_options[6].arg_data = &ctx->modelwork;
   ddcutil_only_options[7].arg_data = &ctx->snwork;
   ddcutil_only_options[8].arg_data = &ctx->edidwork;
   ddcutil_only_options[9].arg_data = &ctx->show_unsupported_flag;
   ddcutil_only_options[10].arg_data = &ctx->notable_flag;
   ddcutil_only_options[11].arg_data = &ctx->notable_flag;
   ddcutil_only_options[12].arg_data = &ctx->notable_flag;
   ddcutil_only_options[13].arg_data = &ctx->rw_only;
   ddcutil_only_options[14].arg_data = &ctx->ro_only;
   ddcutil_only_options[15].arg_data = &ctx->wo_only;

   common_options[0].arg_data = &ctx->ddc_flag;
   common_options[1].arg_data = &ctx->ddc_flag;
   common_options[5].arg_data = &ctx->profile_api_flag;
   common_options[6].arg_data        = &ctx->syslog;
   common_options[6].arg_description = valid_syslog_levels_string;
   common_options[7].arg_data = &ctx->enable_cc;
   common_options[8].arg_data = &ctx->enable_cc;
   common_options[9].arg_data = &ctx->enable_cd;
   common_options[10].arg_data = &ctx->enable_cd;
   common_options[11].arg_data = &ctx->sleep_mult;
   common_options[12].arg_data = &ctx->enable_dsa2;
   common_options[13].arg_data = &ctx->enable_dsa2;
   common_options[14].arg_data = &ctx->min_dyn_sleep;
   common_options[15].arg_data = &ctx->async;
   common_options[16].arg_data = &parsed_cmd->i2c_bus_check_async_min;
   common_options[17].arg_data = &parsed_cmd->ddc_check_async_min;
   common_options[18].arg_data = &ctx->skip_ddc_checks_flag;
   common_options[19].arg_data = &ctx->deferred_sleep_flag;
   common_options[20].arg_data = &ctx->reduce_sleeps;
   common_options[23].arg_data = &ctx->discard_cached_capabilities_flag;
   common_options[24].arg_data = &ctx->discard_dsa_cache_flag;
   common_options[25].arg_data = &ctx->maxtry;
   common_options[26].arg_data = &ctx->verify_set;
   common_options[27].arg_data = &ctx->noverify_set;
   common_options[28].arg_data = &ctx->mccs;
   common_options[29].arg_data = &ctx->enable_udf;
   common_options[30].arg_data = &ctx->enable_udf;
   common_options[31].arg_data = &ctx->enable_heuristic_unsupported_flag;
   common_options[32].arg_data = &ctx->enable_heuristic_unsupported_flag;
   common_options[33].arg_data = &ctx->enable_flock;
   common_options[34].arg_data = &ctx->enable_flock;
   common_options[35].arg_data = &ctx->try_get_edid_sysfs;
   common_options[36].arg_data = &ctx->try_get_edid_sysfs;
#ifdef WATCH_DISPLAYS
   common_options[37].arg_data = &ctx->enable_watch_displays;
   common_options[38].arg_data = &ctx->watch_mode;
#ifdef USE_X11
   common_options[39].arg_data = &ctx->xevent_watch_loop_millis_work;
   common_options[40].arg_data = &ctx->poll_watch_loop_millis_work;
#else
   common_options[39].arg_data = &ctx->poll_watch_loop_millis_work;
#endif
#endif
   common_options[40 + 1].arg_data = &ctx->disable_api_flag;
#ifdef ENABLE_USB
   common_options[42].arg_data = &ctx->enable_usb;
   common_options[43].arg_data = &ctx->enable_usb;
   common_options[44].arg_data = &ctx->edp_always_laptop_flag;
   common_options[45].arg_data = &ctx->ignored_vid_pid;
#endif
   common_options[47].arg_data = &parsed_cmd->ddc_disabled;
   common_options[48].arg_data = &parsed_cmd->ddc_disabled;
   common_options[49].arg_data = &ctx->force_slave_flag;
   common_options[50].arg_data = &ctx->i2c_io_fileio_flag;
   common_options[51].arg_data = &ctx->i2c_io_ioctl_flag;
   common_options[52].arg_data = &ctx->x52_no_fifo_flag;
   common_options[53].arg_data = &ctx->edid_read_size_work;
   common_options[54].arg_data = &ctx->i2c_src_addr;
   common_options[55].arg_data = &ctx->force;
   common_options[56].arg_data = &ctx->allow_unrecognized_feature_flag;
   common_options[57].arg_data = &ctx->timeout_i2c;

   debug_options[0].arg_data  = &ctx->report_freed_excp_flag;
   debug_options[2].arg_data  = &parsed_cmd->traced_api_calls;
   debug_options[3].arg_data  = &parsed_cmd->traced_functions;
   debug_options[4].arg_data  = &parsed_cmd->traced_calls;
   debug_options[5].arg_data  = &parsed_cmd->backtraced_functions;
   debug_options[6].arg_data  = &parsed_cmd->traced_files;
   debug_options[7].arg_data  = &ctx->enable_tfs;
   debug_options[8].arg_data  = &ctx->enable_tfs;
   debug_options[9].arg_data  = &ctx->timestamp_trace_flag;
   debug_options[10].arg_data = &ctx->wall_timestamp_trace_flag;
   debug_options[11].arg_data = &ctx->thread_id_trace_flag;
   debug_options[12].arg_data = &ctx->process_id_trace_flag;
   debug_options[13].arg_data = &ctx->trace_to_syslog_only_flag;
   debug_options[14].arg_data = &ctx->trace_to_syslog_flag;
   debug_options[15].arg_data = &parsed_cmd->trace_destination;
   debug_options[16].arg_data = &ctx->stats_to_syslog_only_flag;
   debug_options[17].arg_data = &ctx->debug_parse_flag;
   debug_options[18].arg_data = &ctx->parse_only;
   debug_options[19].arg_data = &ctx->failsim_fn;
   debug_options[20].arg_data = &ctx->quick_flag;
   debug_options[21].arg_data = &ctx->mock_data_flag;
   debug_options[22].arg_data = &ctx->null_msg_for_unsupported_flag;

   for (int i = 0; i < 16; i++) debug_options[23 + i].arg_data = &ctx->i_works[i];
   debug_options[39].arg_data = &ctx->fl1;
   debug_options[40].arg_data = &ctx->fl2;
   for (int i = 0; i < 32; i++) debug_options[41 + i].arg_data = &ctx->f_flags[i];

   debug_options[73].arg_data = &parsed_cmd->s1;
   debug_options[74].arg_data = &parsed_cmd->s2;
   debug_options[75].arg_data = &parsed_cmd->s3;
   debug_options[76].arg_data = &parsed_cmd->s4;
}

static void handle_version_flag(Parser_Work_Context *ctx, int rest_ct) {
   if (!ctx->version) return;
   const char * version = get_full_ddcutil_version();
   const char * prefix = (output_level > DDCA_OL_TERSE) ? "ddcutil " : "";
   printf("%s%s\n", prefix, version);
   if (output_level >= DDCA_OL_VERBOSE)
      report_ddcutil_build_info();
   if (rest_ct == 0) {
      if (output_level > DDCA_OL_TERSE) {
         puts("Copyright (C) 2015-2026 Sanford Rockowitz");
         puts("License GPLv2: GNU GPL version 2 or later <http://gnu.org/licenses/gpl.html>");
         puts("This is free software: you are free to change and redistribute it.");
         puts("There is NO WARRANTY, to the extent permitted by law.");
      }
      exit(0);
   }
}

static bool validate_watch_loops(Parser_Work_Context *ctx, GPtrArray *errmsgs) {
   bool ok = true;
#ifdef WATCH_DISPLAYS
#ifdef USE_X11
   if (ctx->xevent_watch_loop_millis_work <= 0) {
      EMIT_PARSER_ERROR(errmsgs, "--xevent-watch-loop-millisec not a positive number: %d", ctx->xevent_watch_loop_millis_work);
      ok = false;
   } else {
      ctx->xevent_watch_loop_millis_work = (uint16_t) ctx->xevent_watch_loop_millis_work;
   }
#endif

   if (ctx->poll_watch_loop_millis_work <= 0) {
      EMIT_PARSER_ERROR(errmsgs, "--poll-watch-loop-millisec not a positive number: %d", ctx->poll_watch_loop_millis_work);
      ok = false;
   } else {
      ctx->poll_watch_loop_millis_work = (uint16_t) ctx->poll_watch_loop_millis_work;
   }
#else
   (void)ctx; (void)errmsgs;
#endif
   return ok;
}

static Parser_Work_Context init_parser_work_context(void) {
   Parser_Work_Context ctx = {
      .dispwork = -1, .buswork = -1, .hidwork = -1, .notable_flag = true,
      .enable_udf = DEFAULT_ENABLE_UDF, .enable_dsa2 = DEFAULT_ENABLE_DSA2,
      .enable_tfs = DEFAULT_ENABLE_TRACED_FUNCTION_STACK, .enable_cc = DEFAULT_ENABLE_CACHED_CAPABILITIES,
      .enable_cd = DEFAULT_ENABLE_CACHED_DISPLAYS, .enable_flock = DEFAULT_ENABLE_FLOCK,
      .edp_always_laptop_flag = true, .enable_heuristic_unsupported_flag = true,
      .try_get_edid_sysfs = DEFAULT_TRY_GET_EDID_FROM_SYSFS, .edid_read_size_work = -1,
      .poll_watch_loop_millis_work = DEFAULT_POLL_WATCH_LOOP_MILLISEC
   };

#ifdef WATCH_DISPLAYS
   ctx.enable_watch_displays = true;
#ifdef USE_X11
   ctx.xevent_watch_loop_millis_work = DEFAULT_XEVENT_WATCH_LOOP_MILLISEC;
#endif
#endif

#ifdef ENABLE_USB
   ctx.enable_usb = DEFAULT_ENABLE_USB;
#endif
   return ctx;
}

static GOptionContext * build_goption_context(Execution_Mode parser_mode, GOptionEntry *final_options, bool *out_preparse_verbose, bool *out_preparse_terse, Null_Terminated_String_Array temp_argv, Parser_Work_Context *ctx) {
   int hh_ndx = ntsa_find(temp_argv, "--hh");
   if (hh_ndx >= 0) {
      ctx->hidden_help = true;
      free(temp_argv[hh_ndx]);
      temp_argv[hh_ndx] = g_strdup("-h");
   }

   if (ctx->hidden_help) {
      unhide_options(initial_options);
      unhide_options(ddcutil_only_options);
      unhide_options(common_options);
      unhide_options(debug_options);
   }

   *out_preparse_verbose = ntsa_find(temp_argv, "--verbose") >= 0 || ntsa_find(temp_argv, "-v") >= 0;
   *out_preparse_terse   = ntsa_find(temp_argv, "--terse") >= 0 || ntsa_find(temp_argv, "-t") >= 0 || ntsa_find(temp_argv, "--brief") >= 0;

   GOptionGroup *all_options = g_option_group_new("all", "All options", "Help", NULL, NULL);
   g_option_group_add_entries(all_options, initial_options);
   if (parser_mode == MODE_DDCUTIL) {
      g_option_group_add_entries(all_options, ddcutil_only_options);
   }
   g_option_group_add_entries(all_options, common_options);
   g_option_group_add_entries(all_options, preparser_options);
   g_option_group_add_entries(all_options, debug_options);
   g_option_group_add_entries(all_options, final_options);

   return create_parser_context(all_options, *out_preparse_verbose, *out_preparse_terse);
}

static bool validate_subcommand_presence(Execution_Mode parser_mode, int rest_ct, char **cmd_and_args, bool parsing_ok, GPtrArray *errmsgs) {
   if (parser_mode == MODE_LIBDDCUTIL && rest_ct > 0) {
      EMIT_PARSER_ERROR(errmsgs, "Unrecognized: %s", cmd_and_args[0]);
      return false;
   }
   if (parsing_ok && parser_mode == MODE_DDCUTIL && rest_ct == 0) {
      EMIT_PARSER_ERROR(errmsgs, "No command specified");
      return false;
   }
   return true;
}

/* ==========================================================================
 * Primary Parsing Function
 * ========================================================================== */

Parsed_Cmd *
parse_command(
      int         argc,
      char *      argv[],
      Execution_Mode parser_mode,
      GPtrArray * errmsgs)
{
   (void)argc;

   char * s = getenv("DDCUTIL_DEBUG_PARSE");
   parser_debug = (s && strlen(s) > 0);

   DBGF(parser_debug, "Starting. parser_mode = %d", parser_mode);

#ifndef NDEBUG
   init_cmd_parser_base();
#endif

   Parsed_Cmd *parsed_cmd = new_parsed_cmd();
   parsed_cmd->parser_mode = parser_mode;
   parsed_cmd->raw_command = g_strjoinv(" ", argv);

   Parser_Work_Context ctx = init_parser_work_context();

   gchar **cmd_and_args = NULL;
   gchar **trace_classes = NULL;
   DDCA_Syslog_Level parsed_syslog_level = (parser_mode == MODE_DDCUTIL) ? DEFAULT_DDCUTIL_SYSLOG_LEVEL
                                                                           : DEFAULT_LIBDDCUTIL_SYSLOG_LEVEL;

   bind_option_pointers(&ctx, parsed_cmd);
   debug_options[1].arg_data = &trace_classes;

   GOptionEntry final_options[] = {
      {G_OPTION_REMAINING, '\0', 0, G_OPTION_ARG_STRING_ARRAY, &cmd_and_args, "ARGUMENTS description", "command [arguments...]"},
      {.long_name = NULL}
   };

   Null_Terminated_String_Array temp_argv = ntsa_copy(argv, true);
   bool preparse_verbose = false, preparse_terse = false;
   GOptionContext *context = build_goption_context(parser_mode, final_options, &preparse_verbose, &preparse_terse, temp_argv, &ctx);

   GError *error = NULL;
   bool parsing_ok = g_option_context_parse_strv(context, &temp_argv, &error);
   if (!parsing_ok) {
      char * mode_name = (parser_mode == MODE_DDCUTIL) ? "ddcutil" : "libddcutil";
      if (error) {
         EMIT_PARSER_ERROR(errmsgs, "%s", error->message);
         g_clear_error(&error);
      } else {
         EMIT_PARSER_ERROR(errmsgs, "%s option parsing failed", mode_name);
      }
   }
   ntsa_free(temp_argv, true);

   parsed_cmd->output_level      = output_level;
   parsed_cmd->stats_types       = stats_work;
   parsed_cmd->ignored_hiddevs   = ignored_hiddev_work;
   parsed_cmd->ignored_i2c_buses = ignored_busnos_work;

   parsing_ok &= validate_parsed_options(parsed_cmd, &ctx, parser_mode, errmsgs);
   assign_cmd_flags(parsed_cmd, &ctx);
   parsing_ok &= process_parsed_values(parsed_cmd, &ctx, &parsed_syslog_level, errmsgs);
   parsed_cmd->syslog_level = parsed_syslog_level;

   if (trace_classes) {
      parsing_ok &= parse_trace_classes(trace_classes, parsed_cmd, errmsgs);
      ntsa_free(trace_classes, true);
   }

   parsing_ok &= apply_generic_debug_flags(parsed_cmd, &ctx, errmsgs);

   int rest_ct = 0;
   if (cmd_and_args) {
      for (; cmd_and_args[rest_ct] != NULL; rest_ct++);
   }

   handle_version_flag(&ctx, rest_ct);
   parsing_ok &= validate_watch_loops(&ctx, errmsgs);

#ifdef WATCH_DISPLAYS
   parsed_cmd->xevent_watch_loop_millisec = (uint16_t) ctx.xevent_watch_loop_millis_work;
   parsed_cmd->poll_watch_loop_millisec  = (uint16_t) ctx.poll_watch_loop_millis_work;
#endif

   parsing_ok &= validate_subcommand_presence(parser_mode, rest_ct, cmd_and_args, parsing_ok, errmsgs);

   if (parsing_ok && parser_mode == MODE_DDCUTIL && rest_ct > 0) {
      parsing_ok &= validate_subcommand_args(parsed_cmd, cmd_and_args, errmsgs);
      ntsa_free(cmd_and_args, true);
   }

   parsing_ok &= validate_output_level(parsed_cmd);

   g_option_context_free(context);

   if (!parsing_ok || ctx.parse_only) {
      free_parsed_cmd(parsed_cmd);
      return NULL;
   }

   return parsed_cmd;
}