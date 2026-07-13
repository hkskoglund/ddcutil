/** @file ddc_common_init.c
 *  Initialization that must be performed very early by both ddcutil and libddcutil
 */

// Copyright (C) 2021-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

// Contains initialization functions extracted from main.c so they can
// be shared with libmain/api.base.c

#include <assert.h>

#include <errno.h>
#include <glib.h>
#include <stdbool.h>
#include <sys/utsname.h>

#include "config.h"

#include "util/debug_util.h"
#include "util/drm_card_connector_util.h"
#ifdef ENABLE_FAILSIM
#include "util/failsim.h"
#endif
#include "util/report_util.h"
#include "util/string_util.h"
#include "util/subprocess_util.h"
#include "util/sysfs_i2c_util.h"
#include "util/timestamp.h"
#include "util/linux_util.h" // Explicitly include for install_segv_handler
#include "util/traced_function_stack.h"

#include "base/core.h"
#include "base/display_retry_data.h"
#include "base/dsa2.h"
#ifdef USE_LIBDRM
#include "base/drm_connector_state.h"
#endif
#include "base/flock.h"
#include "base/i2c_bus_base.h"
#include "base/parms.h"
#include "base/per_display_data.h"
#include "base/per_thread_data.h"
#include "base/rtti.h"
#include "base/stats.h"
#include "base/tuned_sleep.h"

#include "sysfs/sysfs_base.h"
#include "sysfs/sysfs_sys_drm_connector.h"

#include "vcp/persistent_capabilities.h"

#include "dynvcp/dyn_feature_files.h"

#include "i2c/i2c_bus_core.h"
#include "i2c/i2c_edid.h"
#include "i2c/i2c_execute.h"
#include "i2c/i2c_strategy_dispatcher.h"

#include "ddc_displays.h"
#include "ddc_initial_checks.h"
#include "ddc_multi_part_io.h"
#include "ddc_phantom_displays.h"
#include "ddc_serialize.h"
#include "ddc_services.h"
#include "ddc_try_data.h"
#include "ddc_vcp.h"

#ifdef WATCH_DISPLAYS
#include "dw/dw_common.h"
#include "dw/dw_main.h"
#include "dw/dw_poll.h"
#include "dw/dw_udev2.h"
#endif

#include "ddc_common_init.h"


// more naturally in ahi_base.c, but that would violate layering
bool enable_ddci_init_check_dev_i2c_devices_rw = true;

uint64_t post_resume_delay_millisec = DEFAULT_POST_RESUME_DELAY_MILLISEC;

/** Assembles a #Error_Info struct and appends it to an array.
 *
 *  @param errinfo_accumulator  array of #Error_Info
 *  @param func                 function generating the error
 *  @param errcode              status code
 *  @param format               msg template
 *  @param ...                  substitution arguments
 */
__attribute__((format(printf, 4, 5)))
STATIC void
emit_init_tracing_error(
      GPtrArray*   errinfo_accumulator,
      const char * func,
      DDCA_Status  errcode,
      const char * format, ...)
{
   TRACED_ASSERT(errinfo_accumulator);
   va_list args;
   va_start(args, format);
   char * buffer = g_strdup_vprintf(format, args);
   va_end(args);
   
   g_ptr_array_add(errinfo_accumulator, errinfo_new(errcode, func, buffer));
   g_free(buffer);
}


void
i2c_discard_caches(Cache_Types caches) {
   bool debug = false;
   if (caches & CAPABILITIES_CACHE) {
      DBGMSF(debug, "Erasing capabilities cache");
      delete_capabilities_file();
   }
   if (caches & DISPLAYS_CACHE) {
      DBGMSF(debug, "Erasing displays cache");
      ddc_erase_displays_cache();
   }
   if (caches & DSA2_CACHE) {
      DBGMSF(debug, "Erasing dynamic sleep cache");
      dsa2_erase_persistent_stats();
   }
}


Error_Info *
init_tracing(Parsed_Cmd * parsed_cmd)
{
   bool debug = false;
   Error_Info * result = NULL;
   GPtrArray* errinfo_accumulator = g_ptr_array_new_with_free_func((GDestroyNotify) errinfo_free);
   DBGF(debug, "Starting.");
   if (parsed_cmd->flags & CMD_FLAG_TIMESTAMP_TRACE)    // timestamps on debug and trace messages?
       dbgtrc_show_time = true;                         // extern in core.h
   if (parsed_cmd->flags & CMD_FLAG_WALLTIME_TRACE)     // wall timestamps on debug and trace messages?
       dbgtrc_show_wall_time = true;                    // extern in core.h
   if (parsed_cmd->flags & CMD_FLAG_THREAD_ID_TRACE)    // thread id on debug and trace messages?
       dbgtrc_show_thread_id = true;                    // extern in core.h
   if (parsed_cmd->flags & CMD_FLAG_PROCESS_ID_TRACE)   // process id on debug and trace messages?
       dbgtrc_show_process_id = true;                   // extern in core.h
   if (parsed_cmd->flags & CMD_FLAG_TRACE_TO_SYSLOG_ONLY) {
       dbgtrc_trace_to_syslog_only = true;              // extern in core.h
       xrpt_trc_to_syslog_only = true;
   }
   if (parsed_cmd->flags & CMD_FLAG_TRACE_TO_SYSLOG ||
       parsed_cmd->flags & CMD_FLAG_TRACE_TO_SYSLOG_ONLY)
   {
      xrpt_trc_to_syslog = true;
       dbgtrc_trace_to_syslog = true;
       syslog_level = DDCA_SYSLOG_DEBUG;               // extern in core.h // why doesn't this work?
   }

   report_freed_exceptions = parsed_cmd->flags & CMD_FLAG_REPORT_FREED_EXCP;   // extern in core.h
   add_trace_groups(parsed_cmd->traced_groups);

   if (parsed_cmd->traced_functions) {
       for (int ndx = 0; ndx < ntsa_length(parsed_cmd->traced_functions); ndx++) {
          DBGF(debug, "Adding traced function: %s", parsed_cmd->traced_functions[ndx]);
          char * curfunc = parsed_cmd->traced_functions[ndx];
          bool found = add_traced_function(curfunc);
          if (!found) {
             emit_init_tracing_error(errinfo_accumulator, __func__, -EINVAL,
                                     "Traced function not found: %s", curfunc);
          }
       }
    }

   if (parsed_cmd->backtraced_functions) {
       for (int ndx = 0; ndx < ntsa_length(parsed_cmd->backtraced_functions); ndx++) {
          DBGF(debug, "Adding backtraced function: %s", parsed_cmd->backtraced_functions[ndx]);
          char * curfunc = parsed_cmd->backtraced_functions[ndx];
          bool found = add_backtraced_function(curfunc);
          if (!found) {
             emit_init_tracing_error(errinfo_accumulator, __func__, -EINVAL,
                                     "Back traced function not found: %s", curfunc);
          }
       }
    }

    if (parsed_cmd->traced_api_calls) {
       for (int ndx = 0; ndx < ntsa_length(parsed_cmd->traced_api_calls); ndx++) {
          char * curfunc = parsed_cmd->traced_api_calls[ndx];
          DBGF(debug, "Adding traced api_call: %s", curfunc);
          bool found = add_traced_api_call(curfunc);
          if (!found) {
             emit_init_tracing_error(errinfo_accumulator, __func__, -EINVAL,
                                     "Traced API call not found: %s", curfunc);
          }
       }
   }

   if (parsed_cmd->traced_calls) {
      for (int ndx = 0; ndx < ntsa_length(parsed_cmd->traced_calls); ndx++) {
         char * curfunc = parsed_cmd->traced_calls[ndx];
         DBGF(debug, "Adding traced call stack function: %s", curfunc);
         bool found = add_traced_callstack_call(curfunc);
         if (!found) {
            emit_init_tracing_error(errinfo_accumulator, __func__, -EINVAL,
                                     "Traced call stack function not found: %s", curfunc);
         }
      }
   }

   if (parsed_cmd->traced_files) {
       for (int ndx = 0; ndx < ntsa_length(parsed_cmd->traced_files); ndx++) {
          DBGF(debug, "Adding traced file: %s", parsed_cmd->traced_files[ndx]);
          add_traced_file(parsed_cmd->traced_files[ndx]);
       }
   }

   ptd_api_profiling_enabled = parsed_cmd->flags & CMD_FLAG_PROFILE_API;

   if (errinfo_accumulator->len > 0) {
      result = errinfo_new_with_causes_gptr(
            DDCRC_CONFIG_ERROR, errinfo_accumulator, __func__, "Invalid trace option(s):");
      g_ptr_array_set_free_func(errinfo_accumulator, (GDestroyNotify) errinfo_free);
   }
   g_ptr_array_free(errinfo_accumulator, true);

   traced_function_stack_enabled = parsed_cmd->flags & CMD_FLAG_ENABLE_TRACED_FUNCTION_STACK;
   DBGF(debug, "traced_function_stack_enabled=%s", SBOOL(traced_function_stack_enabled));
   traced_function_stack_errors_fatal = parsed_cmd->flags & CMD_FLAG_TRACED_FUNCTION_STACK_ERRORS_FATAL;
   if (parsed_cmd->flags2 & CMD_FLAG2_F26)
      traced_function_stack_errors_fatal = true;

   tracing_initialized = true;
   return result;
}


STATIC Error_Info * init_ignored_display_models(Parsed_Cmd * parsed_cmd) {
   Error_Info * errinfo = NULL;
   GPtrArray* errinfo_accumulator = g_ptr_array_new_with_free_func((GDestroyNotify) errinfo_free);
   if (parsed_cmd->ddc_disabled) {
    for (int ndx = 0; ndx < ntsa_length(parsed_cmd->ddc_disabled); ndx++) {
          char * cur_mmid = parsed_cmd->ddc_disabled[ndx];
          bool found = ignore_mmk_by_string(cur_mmid);
          if (!found) {
             Error_Info * err = errinfo_new(DDCRC_CONFIG_ERROR, "Invalid mmid: %s", cur_mmid);
             g_ptr_array_add(errinfo_accumulator, err);
          }
       }
    }

   if (errinfo_accumulator->len > 0) {
      errinfo = errinfo_new_with_causes_gptr(
            DDCRC_CONFIG_ERROR, errinfo_accumulator, __func__, "Invalid mmid(s):");
      g_ptr_array_free(errinfo_accumulator, true);
   }
   return errinfo;
}


STATIC Error_Info *
init_failsim(Parsed_Cmd * parsed_cmd) {
   Error_Info * result = NULL;

#ifndef ENABLE_FAILSIM
    (void)parsed_cmd;
#else
    fsim_set_name_to_number_funcs(
        status_name_to_modulated_number,
        status_name_to_unmodulated_number);

    if (parsed_cmd->failsim_control_fn) {
        bool loaded = fsim_load_control_file(parsed_cmd->failsim_control_fn);
        if (loaded) {
            printf("Loaded failure simulation control file %s\n",
                   parsed_cmd->failsim_control_fn);
            fsim_report_failure_simulation_table(2);
        } else {
            result = ERRINFO_NEW(
                DDCRC_CONFIG_ERROR,
                "Error loading failure simulation control file %s",
                parsed_cmd->failsim_control_fn);
        }
    }
#endif

    return result;
}


STATIC void
init_max_tries(Parsed_Cmd * parsed_cmd)
{
   // n. MAX_MAX_TRIES checked during command line parsing
   if (parsed_cmd->max_tries[0] > 0) {
      // resets highest, lowest:
      try_data_init_retry_type(WRITE_ONLY_TRIES_OP, parsed_cmd->max_tries[0]);
      drd_set_default_max_tries(0, parsed_cmd->max_tries[0]);
   }

   if (parsed_cmd->max_tries[1] > 0) {
      try_data_init_retry_type(WRITE_READ_TRIES_OP, parsed_cmd->max_tries[1]);

      drd_set_default_max_tries(1, parsed_cmd->max_tries[1]);
   }

   if (parsed_cmd->max_tries[2] > 0) {
      try_data_init_retry_type(MULTI_PART_READ_OP,  parsed_cmd->max_tries[2]);
      try_data_init_retry_type(MULTI_PART_WRITE_OP, parsed_cmd->max_tries[2]);

      drd_set_default_max_tries(MULTI_PART_READ_OP, parsed_cmd->max_tries[2]);
      // impedance match
      drd_set_default_max_tries(MULTI_PART_WRITE_OP, parsed_cmd->max_tries[2]);
   }
}


STATIC void
init_performance_options(Parsed_Cmd * parsed_cmd)
{
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE,
                         "deferred sleeps: %s, sleep_multiplier: %5.2f",
                         SBOOL(parsed_cmd->flags & CMD_FLAG_DEFER_SLEEPS),
                         parsed_cmd->sleep_multiplier);
   enable_deferred_sleep( parsed_cmd->flags & CMD_FLAG_DEFER_SLEEPS);

   int threshold = DEFAULT_BUS_CHECK_ASYNC_THRESHOLD;
   if (parsed_cmd->i2c_bus_check_async_min >= 0) {
      threshold = parsed_cmd->i2c_bus_check_async_min;
   }
   i2c_businfo_async_threshold = threshold;
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "set i2c_businfo_async_threshold = %d", threshold);

   threshold = DEFAULT_DDC_CHECK_ASYNC_THRESHOLD;
   if (parsed_cmd->ddc_check_async_min >= 0) {
      threshold= parsed_cmd->ddc_check_async_min;
   }
   ddc_set_async_threshold(threshold);


   if (parsed_cmd->sleep_multiplier >= 0) {
      User_Multiplier_Source  source =
            (parsed_cmd->flags & CMD_FLAG_EXPLICIT_SLEEP_MULTIPLIER) ? Explicit : Default;
      pdd_set_default_sleep_multiplier_factor(parsed_cmd->sleep_multiplier, source);
   }

   bool dsa2_enabled = parsed_cmd->flags & CMD_FLAG_DSA2;
   dsa2_enable(dsa2_enabled);
   if (dsa2_enabled) {
      if (parsed_cmd->flags & CMD_FLAG_EXPLICIT_SLEEP_MULTIPLIER) {
         dsa2_reset_multiplier(parsed_cmd->sleep_multiplier);
         dsa2_erase_persistent_stats();
      }
      else {
         Error_Info * stats_errs = dsa2_restore_persistent_stats();
         if (stats_errs) {
            // for now, just dump to terminal
            rpt_vstring(0, "%s", stats_errs->detail);
            for (int ndx = 0; ndx < stats_errs->cause_ct; ndx++) {
               rpt_vstring(1, "%s", stats_errs->causes[ndx]->detail);
            }
            errinfo_free(stats_errs);
         }
      }
      if (parsed_cmd->min_dynamic_multiplier >= 0.0f) {
          dsa2_step_floor = dsa2_multiplier_to_step(parsed_cmd->min_dynamic_multiplier);
          DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
                "min_dynamic_multiplier = %3.1f, setting dsa2_step_floor = %d",
                parsed_cmd->min_dynamic_multiplier, dsa2_step_floor);
      }
   }

   if (display_caching_enabled)
      ddc_restore_displays_cache();

   DBGTRC_DONE(debug, DDCA_TRC_NONE, "");
}

#ifdef WATCH_DISPLAYS
STATIC void
init_display_watch_options(Parsed_Cmd* parsed_cmd) {
   watch_displays_mode        = parsed_cmd->watch_mode;
   enable_watch_displays      = parsed_cmd->flags & CMD_FLAG_WATCH_DISPLAY_EVENTS;
   dw_ctx.poll_loop_ms        = parsed_cmd->poll_watch_loop_millisec;
   dw_ctx.xevent_loop_ms      = parsed_cmd->xevent_watch_loop_millisec;

   if (parsed_cmd->i8 >= 0 && (parsed_cmd->flags2 & CMD_FLAG2_I8_SET))
      dw_ctx.udev_loop_ms = parsed_cmd->i8;
   if (parsed_cmd->flags2 & CMD_FLAG2_F18)
      report_udev_events = true;
}
#endif


STATIC void init_algorithm_options(Parsed_Cmd * parsed_cmd) {
   try_get_edid_from_sysfs_first = parsed_cmd->flags & CMD_FLAG_TRY_GET_EDID_FROM_SYSFS;
   force_sysfs_unreliable = parsed_cmd->flags2 & CMD_FLAG2_F21;
   force_sysfs_reliable   = parsed_cmd->flags2 & CMD_FLAG2_F22;
   use_x37_detection_table = !(parsed_cmd->flags2 & CMD_FLAG2_F20);
}


STATIC void
init_experimental_options(Parsed_Cmd* parsed_cmd) {
   suppress_se_post_read = parsed_cmd->flags2 & CMD_FLAG2_F1;
   ddc_never_uses_null_response_for_unsupported = parsed_cmd->flags2 & CMD_FLAG2_F3;

   if (parsed_cmd->flags2 & CMD_FLAG2_F5)
      EDID_Read_Uses_I2C_Layer = !EDID_Read_Uses_I2C_Layer;
#ifdef USE_LIBDRM
   if (parsed_cmd->flags2 & CMD_FLAG2_F6)
      use_drm_connector_states = true;
#endif
   if (parsed_cmd->flags2 & CMD_FLAG2_F7)
      detect_phantom_displays = false;
   if (parsed_cmd->flags2 & CMD_FLAG2_F9)
      msg_to_syslog_only = true;

   ddc_enable_displays_cache(parsed_cmd->flags & (CMD_FLAG_ENABLE_CACHED_DISPLAYS)); // was CMD_FLAG_ENABLE_CACHED_DISPLAYS
   if (parsed_cmd->flags2 & CMD_FLAG2_F10)
      null_msg_adjustment_enabled = true;
   if (parsed_cmd->flags2 & CMD_FLAG2_F11)
      monitor_state_tests = true;
   if (parsed_cmd->flags2 & CMD_FLAG2_F14)
      debug_flock = true;

   if (parsed_cmd->flags2 & CMD_FLAG2_F16)
      tag_output = true;

   if (parsed_cmd->flags2 & CMD_FLAG2_F17)
      force_failure_i2c_open = true;

#ifdef TEST_EDID_SMBUS
   if (parsed_cmd->flags & CMD_FLAG_F13)
      EDID_Read_Uses_Smbus = true;
#endif
#ifdef GET_EDID_USING_SYSFS
   if (parsed_cmd->flags2 & CMD_FLAG2_F15)
      verify_sysfs_edid = true;
#endif

   if (parsed_cmd->flags2 & CMD_FLAG2_F23)
      primitive_sysfs = true;

#ifdef WATCH_DISPLAYS
   if (parsed_cmd->flags2 & CMD_FLAG2_F24)
      enable_write_detect_to_status = true;
#endif
#ifdef WATCH_DISPLAYS
   if (parsed_cmd->flags2 & CMD_FLAG2_F27)
      enable_dw_start_check_dev_i2c_devices_rw = false;
#endif
   if (parsed_cmd->flags2 & CMD_FLAG2_F28)
      enable_ddci_init_check_dev_i2c_devices_rw = false;
#ifdef LAPTOPS_IGNORABLE
   if (parsed_cmd->flags2 & CMD_FLAG2_F30)
      watch_laptops = true;
#endif
   if (parsed_cmd->flags2 & CMD_FLAG2_F31)
      force_failure_i2c_all_relevant_i2c_buses_rw = true;

   if (parsed_cmd->flags2 & CMD_FLAG2_I2_SET)
        multi_part_null_adjustment_millis = parsed_cmd->i2;
   if (parsed_cmd->flags2 & CMD_FLAG2_I3_SET)
        flock_poll_millisec = parsed_cmd->i3;
   if (parsed_cmd->flags2 & CMD_FLAG2_I4_SET)
        flock_max_wait_millisec = parsed_cmd->i4;
   if (parsed_cmd->flags2 & CMD_FLAG2_I5_SET) {
      if (parsed_cmd->i5 >= 1)
         max_setvcp_verify_tries = parsed_cmd->i5;
      else
         rpt_label(0, "--i5 value must be greater than 1");
   }
#ifdef WATCH_DISPLAYS
   if (parsed_cmd->flags2 & CMD_FLAG2_I9_SET)
        dw_start_watch_delay_ms  = parsed_cmd->i9;
#endif
}


/** Initialization code common to the standalone program ddcutil and
 *  the shared library libddcutil. Called from both main.c and api.base.c.
 *
 *  @param  parsed_cmd   parsed command
 *  @return ok if initialization succeeded, false if not
 */
Error_Info *
submaster_initializer(Parsed_Cmd * parsed_cmd) {
   assert(tracing_initialized);  // Full tracing services now available
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_DDC, "parsed_cmd = %p", parsed_cmd);
   Error_Info * final_result = NULL;

   install_segv_handler();

   redirect_reports_to_syslog = parsed_cmd->flags2 & CMD_FLAG2_F8;

   uid_t ruid, euid, suid;
   getresuid(&ruid, &euid, &suid);
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "ruid=%d, euid=%d", ruid, euid);
   if (euid == 0 && ruid != euid)
      running_as_root = true;

   final_result = init_failsim(parsed_cmd);
   if (final_result)
      goto bye;

   final_result = init_ignored_display_models(parsed_cmd);

   edp_always_laptop = parsed_cmd->flags&CMD_FLAG_EDP_ALWAYS_LAPTOP;

   if (parsed_cmd->flags & CMD_FLAG_NULL_MSG_INDICATES_UNSUPPORTED_FEATURE) {
      DBGMSF(debug, "setting simulate_null_msg_means_unspported = true");
      simulate_null_msg_means_unsupported = true;
   }

   // global variable in dyn_dynamic_features:
   enable_dynamic_features = parsed_cmd->flags & CMD_FLAG_ENABLE_UDF;
   if (parsed_cmd->edid_read_size >= 0)
      EDID_Read_Size = parsed_cmd->edid_read_size;
   if (parsed_cmd->flags & CMD_FLAG_I2C_IO_FILEIO)
      i2c_set_io_strategy_by_id(I2C_IO_STRATEGY_FILEIO);
   if (parsed_cmd->flags & CMD_FLAG_I2C_IO_IOCTL)
      i2c_set_io_strategy_by_id(I2C_IO_STRATEGY_IOCTL);
   i2c_enable_cross_instance_locks(parsed_cmd->flags & CMD_FLAG_FLOCK);

   setvcp_verify_default = parsed_cmd->flags & CMD_FLAG_VERIFY;  // for new threads
   ddc_set_verify_setvcp(setvcp_verify_default);                 // set current thread
   set_output_level(parsed_cmd->output_level);  // current thread
   set_default_thread_output_level(parsed_cmd->output_level); // for future threads
   enable_report_ddc_errors( parsed_cmd->flags & CMD_FLAG_DDCDATA );

   struct utsname uts;
   if (uname(&uts) == 0) {
      const char * expected_architectures[] = {"x86_64", "i386", "i686", "armv7l", "aarch64", "ppc64", NULL};
      bool found_arch = false;
      for (int i = 0; expected_architectures[i]; i++) {
         if (strcmp(uts.machine, expected_architectures[i]) == 0) {
            found_arch = true;
            break;
         }
      }

      if (found_arch) {
         DBGTRC_NOPREFIX(debug, DDCA_TRC_DDC, "Found a known architecture: %s", uts.machine);
      } else {
         DBGTRC_NOPREFIX(debug, DDCA_TRC_DDC, "Unexpected architecture %s. Please report.", uts.machine);
         SYSLOG2(DDCA_SYSLOG_ERROR, "Unexpected architecture %s.", uts.machine);
      }

      if (str_starts_with(uts.machine, "arm") || str_starts_with(uts.machine, "aarch")) {
         primitive_sysfs = true;
      }
   }

   all_video_adapters_implement_drm = false;
   uint64_t t0 = cur_monotonic_nanosec();
   all_video_adapters_implement_drm = check_all_video_adapters_implement_drm();  // in i2c_sysfs.c
   uint64_t t1 = cur_monotonic_nanosec();
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE,
         "check_all_video_adapters_implement_drm() returned %s in %"PRIu64" microsec",
         sbool(all_video_adapters_implement_drm), NANOS2MICROS(t1-t0));

   if (parsed_cmd->flags2 & CMD_FLAG2_F12)
      all_video_adapters_implement_drm = false;

#ifdef USE_LIBDRM
   if (use_drm_connector_states)
      redetect_drm_connector_states();
   DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "use_drm_connector_states=%s, drm_enabled = %s",
         sbool(use_drm_connector_states), sbool(all_video_adapters_implement_drm));
#endif

   init_max_tries(parsed_cmd);
   enable_mock_data = parsed_cmd->flags & CMD_FLAG_MOCK;
   (void) ddc_enable_usb_display_detection( parsed_cmd->flags & CMD_FLAG_ENABLE_USB );

   if (parsed_cmd->flags & CMD_FLAG_DISCARD_CACHES) {
      i2c_discard_caches(parsed_cmd->discarded_cache_types);
   }

   i2c_forceable_slave_addr_flag = parsed_cmd->flags & CMD_FLAG_FORCE_SLAVE_ADDR;

   i2c_exclude_buses(parsed_cmd->ignored_i2c_buses);
#ifdef ENABLE_USB
   usb_ignore_hiddevs(parsed_cmd->ignored_hiddevs);
   Vid_Pid_Value * values = (parsed_cmd->ignored_usb_vid_pid_ct == 0) ? NULL : parsed_cmd->ignored_usb_vid_pids;
   usb_ignore_vid_pid_values(parsed_cmd->ignored_usb_vid_pid_ct, values);
#endif

   init_performance_options(parsed_cmd);
   enable_capabilities_cache(parsed_cmd->flags & CMD_FLAG_ENABLE_CACHED_CAPABILITIES);
   skip_ddc_checks = parsed_cmd->flags & CMD_FLAG_SKIP_DDC_CHECKS;
#ifdef BUILD_SHARED_LIB
   library_disabled = parsed_cmd->flags & CMD_FLAG_DISABLE_API;
#endif
   rpt_set_default_ornamentation_enabled(true); // applies to all new threads
   rpt_set_ornamentation_enabled(true);         // current thread
#ifdef WATCH_DISPLAYS
   init_display_watch_options(parsed_cmd);
#endif
   init_algorithm_options(parsed_cmd);
   init_experimental_options(parsed_cmd);

bye:
   DBGTRC_RET_ERRINFO(debug, DDCA_TRC_DDC, final_result,  "%s","");
   return final_result;
}


void init_ddc_common_init(void) {
   RTTI_ADD_FUNC(submaster_initializer);
   RTTI_ADD_FUNC(init_performance_options);
}
