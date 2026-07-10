/** @file per_display_data.c
 */

// Copyright (C) 2018-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

#include <assert.h>
#include <glib.h>
#include <string.h>
#include <sys/types.h>

#include "util/debug_util.h"
#include "util/glib_util.h"
#include "util/linux_util.h"
#include "util/report_util.h"
#include "util/string_util.h"

#include "base/core.h"
#include "base/display_retry_data.h"    // temp circular
#include "base/displays.h"
#include "base/dsa2.h"
#include "base/parms.h"
#include "base/per_thread_data.h"
#include "base/rtti.h"
#include "base/sleep.h"

#include "base/per_display_data.h"

#define TRACE_GROUP  DDCA_TRC_NONE

// Master table of sleep data for all displays
GHashTable * per_display_data_hash = NULL;

//
// Unified Locking & Synchronization State
//
static GMutex pdd_state_mutex;
static GCond  pdd_state_cond;

static bool   cross_thread_operation_active = false;
static pid_t  cross_thread_operation_owner  = 0;

static GPrivate pdd_lock_depth;
static bool     debug_mutex = false;
static int      pdd_lock_count = 0;
static int      pdd_unlock_count = 0;
static int      pdd_cross_thread_operation_blocked_count = 0;

DDCA_Sleep_Multiplier       default_user_sleep_multiplier = 2.0; // may be changed by --sleep-multiplier option
User_Multiplier_Source default_user_multiplier_source = Default;

void dbgrpt_per_display_data_locks(int depth) {
   rpt_vstring(depth, "pdd_lock_count:                            %-4d", pdd_lock_count);
   rpt_vstring(depth, "pdd_unlock_count:                          %-4d", pdd_unlock_count);
   rpt_vstring(depth, "pdd_cross_thread_operation_blocked_count:  %-4d", pdd_cross_thread_operation_blocked_count);
}


/** * Locks the state to safely execute operations across all display data.
 */
bool pdd_cross_display_operation_start(const char * caller) {
   bool debug = false;
   debug = debug || debug_mutex;

   bool lock_performed = false;

   int display_lock_depth = GPOINTER_TO_INT(g_private_get(&pdd_lock_depth));
   DBGTRC_STARTING(debug, DDCA_TRC_NONE,
      "Caller %s, lock depth: %d. pdd_lock_count=%d, pdd_unlock_count=%d",
      caller, display_lock_depth, pdd_lock_count, pdd_unlock_count);

   if (display_lock_depth == 0) {    // (A)
      Thread_Output_Settings * thread_settings = get_thread_settings();
      intmax_t cur_thread_id = thread_settings->tid;  // alt: get_thread_id()

      g_mutex_lock(&pdd_state_mutex);

      // If another thread is already doing a cross-thread operation, wait our turn
      while (cross_thread_operation_active) {
          g_cond_wait(&pdd_state_cond, &pdd_state_mutex);
      }

      lock_performed = true;
      cross_thread_operation_active = true;
      cross_thread_operation_owner = cur_thread_id;
      pdd_lock_count++;

      g_mutex_unlock(&pdd_state_mutex);

      DBGMSF(debug, "          Locked performed by thread %d", cur_thread_id);
   }
   display_lock_depth+=1;
   g_private_set(&pdd_lock_depth, GINT_TO_POINTER(display_lock_depth));
   DBGTRC_DONE(debug, DDCA_TRC_NONE,
         "Caller: %s, pdd_display_lock_depth=%d, pdd_lock_count=%d, pdd_unlock_count=%d, Returning lock_performed: %s,",
         caller, display_lock_depth, pdd_lock_count, pdd_unlock_count, sbool(lock_performed));
   return lock_performed;
}


/** * Ends the cross-thread operation and instantly wakes any waiting threads.
 */
void pdd_cross_display_operation_end(const char * caller) {
   bool debug = false;
   debug = debug || debug_mutex;
   int display_lock_depth = GPOINTER_TO_INT(g_private_get(&pdd_lock_depth));
   DBGTRC_STARTING(debug, DDCA_TRC_NONE,
         "Caller: %s, display_lock_depth=%d, pdd_lock_count=%d, pdd_unlock_count=%d",
         caller, display_lock_depth, pdd_lock_count, pdd_unlock_count);
   assert(display_lock_depth >= 1);
   g_private_set(&pdd_lock_depth, GINT_TO_POINTER(display_lock_depth-1));

   if (display_lock_depth == 1) {
      g_mutex_lock(&pdd_state_mutex);

      cross_thread_operation_active = false;
      cross_thread_operation_owner = 0;
      pdd_unlock_count++;
      assert(pdd_lock_count == pdd_unlock_count);

      // Wake up ALL threads that were waiting in pdd_cross_display_operation_block
      g_cond_broadcast(&pdd_state_cond);

      g_mutex_unlock(&pdd_state_mutex);
   }
   else {
      assert( pdd_lock_count > pdd_unlock_count );
   }
   display_lock_depth -= 1;
   DBGTRC_DONE(debug, DDCA_TRC_NONE, "Caller: %s, display_lock_depth=%d, pdd_lock_count=%d, pdd_unlock_count=%d",
         caller, display_lock_depth, pdd_lock_count, pdd_unlock_count);
}


/** Block execution of single Per_Display_Data operations when an operation
 * involving multiple Per_Thead_Data instances is active.
 */

void pdd_cross_display_operation_block(const char * caller) {
   (void) caller;
   Thread_Output_Settings * thread_settings = get_thread_settings();
   intmax_t cur_thread_id = thread_settings->tid;

   g_mutex_lock(&pdd_state_mutex);

   if (cross_thread_operation_active && cur_thread_id != cross_thread_operation_owner) {
      __sync_fetch_and_add(&pdd_cross_thread_operation_blocked_count, 1);

      // Wait efficiently until the cross-thread operation finishes
      while (cross_thread_operation_active) {
         g_cond_wait(&pdd_state_cond, &pdd_state_mutex);
      }
   }

   g_mutex_unlock(&pdd_state_mutex);
}


// GDestroyNotify: void (*GDestroyNotify) (gpointer data);

void per_display_data_destroy(void * data) {
   if (data) {
      Per_Display_Data * pdd = data;
      g_mutex_clear(&pdd->io_mutex);
      g_cond_clear(&pdd->io_cond);
      free(pdd);
   }
}


//
// Sleep Multiplier Factor
//

const char * user_multiplier_source_name(User_Multiplier_Source source) {
   char * s = NULL;
   switch(source) {
   case Default:     s = "Implicit";  break;
   case Explicit:    s = "Explicit";  break;
   case Reset:       s = "Reset";     break;
   default:          s = NULL;        break;
   }
   return s;
}


/** Sets the default sleep multiplier factor, used for the creation of any new displays.
 * This is a global value and is a floating point number.
 *
 * @param multiplier
 *
 * @remark Intended for use only during program initialization.  If used
 * more generally, get and set of default sleep multiplier needs to
 * be protected by a lock.
 * @todo
 * Add Sleep_Event_Type bitfield to make sleep factor dependent on event type?
 */
void pdd_set_default_sleep_multiplier_factor(
        DDCA_Sleep_Multiplier multiplier, User_Multiplier_Source source)
{
   bool debug = false;
   DBGTRC(debug, DDCA_TRC_NONE,
                    "Executing. Setting default_sleep_multiplier_factor = %6.3f, explicit = %s",
                    multiplier, user_multiplier_source_name(source));
   assert(multiplier >= 0);
   // still needed?
   // if (multiplier == 0.0f)
   //    multiplier = .01;
   default_user_sleep_multiplier = multiplier;
   default_user_multiplier_source = source;
}


/** Gets the default sleep multiplier factor.
 *
 * @return sleep multiplier factor
 */
DDCA_Sleep_Multiplier pdd_get_default_sleep_multiplier_factor() {
   bool debug = false;
   DBGTRC(debug, DDCA_TRC_NONE,
          "Returning default_sleep_multiplier_factor = %6.3f", default_user_sleep_multiplier);
   return default_user_sleep_multiplier;
}


/** Initializes a newly allocated #Per_Display_Data struct
 *
 * @parampdd  pointer to instance to initialize
 */
void pdd_init_pdd(Per_Display_Data * pdd) {
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE,
         "Initializing Per_Display_Data for %s", dpath_repr_t(&pdd->dpath));
   pdd->user_sleep_multiplier                      = default_user_sleep_multiplier;
   pdd->user_multiplier_source                     = default_user_multiplier_source;
   pdd->initial_adjusted_sleep_multiplier          = -1.0f;
   pdd->final_successful_adjusted_sleep_multiplier = -1.0f;
   pdd->most_recent_adjusted_sleep_multiplier      = -1.0f;
   pdd->total_sleep_time_millis = 0;
   pdd->dsa2_enabled = pdd->dpath.io_mode == DDCA_IO_I2C && dsa2_is_enabled();
   pdd->dsa2_data = NULL;
   pdd->dynamic_sleep_active = true;
   g_mutex_init(&pdd->io_mutex);
   g_cond_init(&pdd->io_cond);
   pdd->io_locked = false;
   pdd->io_owner_thread = NULL;
   pdd->io_owner_tid = 0;

   pdd->try_stats[0].retry_op = WRITE_ONLY_TRIES_OP;
   pdd->try_stats[1].retry_op = WRITE_READ_TRIES_OP;
   pdd->try_stats[2].retry_op = MULTI_PART_READ_OP;
   pdd->try_stats[3].retry_op = MULTI_PART_WRITE_OP;

   pdd->min_successful_sleep_multiplier = -1.0;
   pdd->max_successful_sleep_multiplier = -1.0;
   pdd->total_successful_sleep_multiplier = 0;
   pdd->successful_sleep_multiplier_ct = 0;

   DBGTRC_DONE(debug, DDCA_TRC_NONE, "Device = %s, user_sleep_multiplier=%4.2f",
                      dpath_repr_t(&pdd->dpath), pdd->user_sleep_multiplier);
   if (debug)
      dbgrpt_per_display_data(pdd, 1);
}


static struct Results_Table * pdd_ensure_dsa2_data(Per_Display_Data * pdd) {
   if (pdd->dsa2_enabled && !pdd->dsa2_data) {
      pdd->dsa2_data = dsa2_get_results_table_by_busno(pdd->dpath.path.i2c_busno, true);
   }
   return pdd->dsa2_data;
}


Error_Info * pdd_io_lock(DDCA_IO_Path dpath, bool wait) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "dpath=%s, wait=%s", dpath_repr_t(&dpath), sbool(wait));

   Per_Display_Data * pdd = pdd_get_per_display_data(dpath, true);
   TRACED_ASSERT(pdd);

   Error_Info * err = NULL;
   g_mutex_lock(&pdd->io_mutex);

   if (pdd->io_owner_thread == g_thread_self()) {
      g_mutex_unlock(&pdd->io_mutex);
      err = errinfo_new(DDCRC_ALREADY_OPEN, __func__,
            "Attempting to lock display already locked by current thread");
      DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, err, "");
      return err;
   }

   bool locked = false;
   if (wait) {
      while (pdd->io_locked) {
         g_cond_wait(&pdd->io_cond, &pdd->io_mutex);
      }
      locked = true;
   }
   else {
      gint64 end_time = g_get_monotonic_time() + (DEFAULT_OPEN_MAX_WAIT_MILLISEC * G_TIME_SPAN_MILLISECOND);
      while (pdd->io_locked) {
         if (!g_cond_wait_until(&pdd->io_cond, &pdd->io_mutex, end_time)) {
            break;
         }
      }

      if (!pdd->io_locked) {
         locked = true;
      }
      else {
         err = errinfo_new(DDCRC_LOCKED, __func__,
               "Display %s is locked by another process or thread",
               dpath_short_name_t(&dpath));
      }
   }

   if (locked) {
      pdd->io_locked = true;
      pdd->io_owner_thread = g_thread_self();
      pdd->io_owner_tid = get_thread_id();
   }

   g_mutex_unlock(&pdd->io_mutex);
   DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, err, "");
   return err;
}


Error_Info * pdd_io_unlock(DDCA_IO_Path dpath) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "dpath=%s", dpath_repr_t(&dpath));

   Error_Info * err = NULL;
   Per_Display_Data * pdd = pdd_get_per_display_data(dpath, false);
   if (!pdd) {
      err = errinfo_new(DDCRC_INTERNAL_ERROR, __func__,
            "No per-display record for %s", dpath_short_name_t(&dpath));
      DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, err, "");
      return err;
   }

   g_mutex_lock(&pdd->io_mutex);
   if (pdd->io_owner_thread != g_thread_self()) {
      err = errinfo_new(DDCRC_LOCKED, __func__,
            "Attempting to unlock display lock owned by different thread");
   }
   else {
      pdd->io_owner_thread = NULL;
      pdd->io_owner_tid = 0;
      pdd->io_locked = false;
      g_cond_signal(&pdd->io_cond);
   }
   g_mutex_unlock(&pdd->io_mutex);

   DBGTRC_RET_ERRINFO(debug, TRACE_GROUP, err, "");
   return err;
}


typedef struct {
   int unlocked_ct;
} Pdd_Unlock_Summary;


static void pdd_unlock_if_owned_by_current_thread(Per_Display_Data * pdd, void * arg) {
   Pdd_Unlock_Summary * summary = (Pdd_Unlock_Summary *) arg;
   g_mutex_lock(&pdd->io_mutex);
   if (pdd->io_owner_thread == g_thread_self()) {
      pdd->io_owner_thread = NULL;
      pdd->io_owner_tid = 0;
      pdd->io_locked = false;
      g_cond_signal(&pdd->io_cond);
      summary->unlocked_ct++;
   }
   g_mutex_unlock(&pdd->io_mutex);
}


int pdd_io_unlock_all_for_current_thread() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "thread="PRItid, TID());

   Pdd_Unlock_Summary summary = { .unlocked_ct = 0 };
   pdd_apply_all(pdd_unlock_if_owned_by_current_thread, &summary);

   DBGTRC_DONE(debug, TRACE_GROUP, "Returning %d", summary.unlocked_ct);
   return summary.unlocked_ct;
}


static void pdd_reset_io_lock_state(Per_Display_Data * pdd, void * arg) {
   (void) arg;
   g_mutex_lock(&pdd->io_mutex);
   pdd->io_owner_thread = NULL;
   pdd->io_owner_tid = 0;
   pdd->io_locked = false;
   g_cond_broadcast(&pdd->io_cond);
   g_mutex_unlock(&pdd->io_mutex);
}


void pdd_io_reset_locks() {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "");
   pdd_apply_all(pdd_reset_io_lock_state, NULL);
   DBGTRC_DONE(debug, TRACE_GROUP, "");
}


/** Gets the #Per_Display_Data struct for a specified display.
 * If the struct does not already exist, it is allocated and initialized.
 *
 * @param  dpath  device access path
 * @return pointer to #Per_Display_Data struct
 *
 * @remark
 * Historical comment from per-thread data.  Does this still matter?
 * The structs are maintained centrally rather than using a thread-local pointer
 * to a block on the heap because the of a problems when the thread is closed.
 * Valgrind complains of access errors for closed threads, even though the
 * struct is on the heap and still readable.
 */
Per_Display_Data * pdd_get_per_display_data(DDCA_IO_Path dpath, bool create_if_not_found) {
   bool debug = false;
   debug = debug || debug_mutex;
   DBGTRC_STARTING(debug, TRACE_GROUP, "Getting per display data for %s, create_if_not_found = %s",
         dpath_repr_t(&dpath), sbool(create_if_not_found));

   // Block while a cross-display operation is active, without releasing the
   // state mutex in between check and hash-table access.
   intmax_t cur_thread_id = get_thread_id();
   g_mutex_lock(&pdd_state_mutex);
   while (cross_thread_operation_active && cur_thread_id != cross_thread_operation_owner) {
      __sync_fetch_and_add(&pdd_cross_thread_operation_blocked_count, 1);
      g_cond_wait(&pdd_state_cond, &pdd_state_mutex);
   }

   assert(per_display_data_hash);    // allocated by init_display_data_module()
   int hval = dpath_hash(dpath);
   Per_Display_Data * pdd = g_hash_table_lookup(per_display_data_hash, GINT_TO_POINTER(hval));

   if (!pdd && create_if_not_found) {
      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Per_Display_Data not found for %s", dpath_repr_t(&dpath));

      pdd = g_new0(Per_Display_Data, 1);
      pdd->dpath = dpath;

      // Note: Setting GPrivate needs to be done carefully if it's the first time
      // this thread initializes data, but g_private_set is thread-safe on its own.
      g_private_set(&pdd_lock_depth, GINT_TO_POINTER(0));

      pdd_init_pdd(pdd);

      g_hash_table_insert(per_display_data_hash, GINT_TO_POINTER(hval), pdd);

      DBGTRC_NOPREFIX(debug, TRACE_GROUP, "Created Per_Display_Data struct for %s", dpath_repr_t(&pdd->dpath));
      DBGMSF(debug, "per_display_data_hash size=%d", g_hash_table_size(per_display_data_hash));
      if (debug)
         dbgrpt_per_display_data(pdd, 1);
   }

   g_mutex_unlock(&pdd_state_mutex);

   DBGTRC_NOPREFIX(  debug, TRACE_GROUP, "Device dpath:%s", dpath_repr_t(&dpath) );
   DBGTRC_RET_STRUCT(debug, TRACE_GROUP, Per_Display_Data, dbgrpt_per_display_data, pdd);
   return pdd;
}

/** Controls whether dynamic sleep is to be applied to sleep multiplier
 * calls, even when dynamic sleep is enabled.
 *
 * Used to temporarily suspend dynamic sleep multiplier adjustment.
 *
 * @param  pdd     #Per_Display_Data instance
 * @param  onoff
 */
bool pdd_set_dynamic_sleep_active(Per_Display_Data * pdd, bool onoff) {
   bool old = pdd->dynamic_sleep_active;
   pdd->dynamic_sleep_active = onoff;
   return old;
}


bool pdd_is_dynamic_sleep_active(Per_Display_Data * pdd) {
   return pdd->dynamic_sleep_active;
}


/** Notes use of the current sleep multiplier.
 *
 * Updates both the most_recent_adjusted_sleep_multiplier and
 * if the use was successful, final_adjusted_sleep_multiplier.
 *
 * @param  pdd         #Per_Display_Data instance
 * @param  successful  was the use successful
 */
void pdd_record_adjusted_sleep_multiplier(Per_Display_Data * pdd, bool successful) {
   assert(pdd);
   bool debug = false;
   DBGTRC_STARTING(debug, DDCA_TRC_NONE, "bus=%d, initial_adjusted_sleep_multiplier = %4.2f",
         pdd->dpath.path.i2c_busno, pdd->initial_adjusted_sleep_multiplier);
   DDCA_Sleep_Multiplier cur_sleep_multiplier = pdd_get_adjusted_sleep_multiplier(pdd);

   if (cur_sleep_multiplier >= 0) {
      if (pdd->initial_adjusted_sleep_multiplier < 0.0f)    // if not yet set
         pdd->initial_adjusted_sleep_multiplier = cur_sleep_multiplier;
      if (successful) {
         pdd->final_successful_adjusted_sleep_multiplier = cur_sleep_multiplier;

         pdd->successful_sleep_multiplier_ct ++;
         pdd->total_successful_sleep_multiplier += cur_sleep_multiplier;

         if (pdd->max_successful_sleep_multiplier < 0) {
            pdd->max_successful_sleep_multiplier = cur_sleep_multiplier;
         }
         else {
            if (cur_sleep_multiplier > pdd->max_successful_sleep_multiplier)
               pdd->max_successful_sleep_multiplier = cur_sleep_multiplier;
         }

         if (pdd->min_successful_sleep_multiplier < 0) {
            pdd->min_successful_sleep_multiplier = cur_sleep_multiplier;
         }
         else {
            if (cur_sleep_multiplier < pdd->min_successful_sleep_multiplier)
               pdd->min_successful_sleep_multiplier = cur_sleep_multiplier;
         }
      }
   }

   DBGTRC_DONE(debug, DDCA_TRC_NONE, "cur_sleep_multiplier=%4.2f, initial_adjusted_sleep_multiplier = %4.2f, final_successful_adjusted_sleep_multiplier=%4.2f",
         cur_sleep_multiplier, pdd->initial_adjusted_sleep_multiplier, pdd->final_successful_adjusted_sleep_multiplier);
}


/** Output a debug report of a #Per_Display_Data struct.
 *
 * @param  data   pointer to #Per_Display_Data struct
 * @param  depth  logical indentation level
 *
 * // relies on caller for possible blocking
 */
void dbgrpt_per_display_data(Per_Display_Data * pdd, int depth) {
   int d1 = depth+1;
   rpt_structure_loc("Per_Display_Data",  pdd, depth);
 //rpt_int( "sizeof(Per_Display_Data)",   NULL, sizeof(Per_Display_Data),          d1);
   rpt_vstring(d1, "dpath                                                    : %s", dpath_repr_t(&pdd->dpath) );
   rpt_vstring(d1, "dsa2_enabled                                             : %s", sbool(pdd->dsa2_enabled));
   // Sleep multiplier adjustment:
   rpt_vstring(d1, "user_sleep_multiplier                                    : %3.2f", pdd->user_sleep_multiplier);
   rpt_vstring(d1, "user_multiplier_source                                   : %s", user_multiplier_source_name(pdd->user_multiplier_source));
   rpt_vstring(d1, "initial_adjusted_sleep_multiplier                        : %3.2f", pdd->initial_adjusted_sleep_multiplier);
   rpt_vstring(d1, "final_successful_adjusted_sleep_multiplier               : %3.2f", pdd->final_successful_adjusted_sleep_multiplier);
   rpt_vstring(d1, "most_recent_adjusted_sleep_multiplier                    : %3.2f", pdd->most_recent_adjusted_sleep_multiplier);
   rpt_vstring(d1, "total_sleep_multiplier_millis                            : %d", pdd->total_sleep_time_millis);
   rpt_vstring(d1, "cur_loop_null_msg_ct                                     : %d", pdd->cur_loop_null_msg_ct);
   rpt_vstring(d1, "dsa2_enabled                                             : %s", sbool(pdd->dsa2_enabled));
   rpt_vstring(d1, "dynamic_sleep_active                                     : %s", sbool(pdd->dynamic_sleep_active));
   rpt_vstring(d1, "cur_loop_null_adjustment_occurred                        : %s", sbool(pdd->cur_loop_null_adjustment_occurred));
   rpt_vstring(d1, "successful_sleep_multiplier_ct                           : %d", pdd->successful_sleep_multiplier_ct);
   rpt_vstring(d1, "total_successful_sleep_multiplier                        : %5.2f", pdd->total_successful_sleep_multiplier);

   double avg = (pdd->successful_sleep_multiplier_ct == 0) ? -1.0f :
                (pdd->total_successful_sleep_multiplier / pdd->successful_sleep_multiplier_ct);
   rpt_vstring(d1, "average successful sleep _multiplier                     : %3.2f", avg);

   rpt_vstring(d1, "min_successful_sleep_multiplier                          : %3.2f", pdd->min_successful_sleep_multiplier);
   rpt_vstring(d1, "max_successful_sleep_multiplier                          : %3.2f", pdd->max_successful_sleep_multiplier);

   // Maxtries history
   for (int retry_type = 0; retry_type < 4; retry_type++) {
      char * buf = int_array_to_string( pdd->try_stats[retry_type].counters, MAX_MAX_TRIES+1);
      rpt_vstring(d1, "try_stats[%d=%-27s].counters = %s",
                      retry_type, retry_type_name(retry_type), buf);
      free(buf);
   }
}


/** Applies a specified function with signature GFunc to all
 * #Per_Display_Data instances.
 *
 * @param  func  function to apply
 * \param  arg   an arbitrary argument passed as a pointer
 *
 * This is a multi-instance operation.
 */
void pdd_apply_all(Pdd_Func func, void * arg) {
   pdd_cross_display_operation_start(__func__);
   bool debug = false;
   assert(per_display_data_hash);    // allocated by init_display_data_module()

      GHashTableIter iter;
      gpointer key, value;
      g_hash_table_iter_init (&iter,per_display_data_hash);
      while (g_hash_table_iter_next (&iter, &key, &value)) {
         Per_Display_Data * data = value;
         DBGMSF(debug, "Thread id: %d", data->dpath);
         func(data, arg);
      }

   pdd_cross_display_operation_end(__func__);
}


/** Apply a given function to all #Per_Display_Data structs, ordered by display id.
 * Note that this report includes structs for displays that have been closed.
 *
 * @param func function to apply
 * @param arg pointer or integer value
 *
 * This is a multi-instance operation.
 */
void pdd_apply_all_sorted(Pdd_Func func, void * arg) {
   bool debug = false;
   DBGMSF(debug, "Starting");
   pdd_cross_display_operation_start(__func__);
   assert(per_display_data_hash);

   DBGMSF(debug, "hash table size = %d", g_hash_table_size(per_display_data_hash));
   GList * keys = g_hash_table_get_keys (per_display_data_hash);
   GList * new_head = g_list_sort(keys, gaux_ptr_intcomp);
   GList * l;
   for (l = new_head; l != NULL; l = l->next) {
      int key = GPOINTER_TO_INT(l->data);
      DBGMSF(debug, "Key: %d", key);
      Per_Display_Data * data = g_hash_table_lookup(per_display_data_hash, l->data);
      assert(data);

      func(data, arg);
   }
   g_list_free(new_head);   // would keys also work?

   pdd_cross_display_operation_end(__func__);
   DBGMSF(debug, "Done");
}

// typedef void (*Pdd_Func)(Per_Display_Data * data, void * arg);
void pdd_enable_dynamic_sleep(Per_Display_Data * pdd, void * arg) {
   (void) arg;
   pdd->dsa2_enabled = true;
}
void pdd_disable_dynamic_sleep(Per_Display_Data * pdd, void * arg) {
   (void) arg;
   pdd->dsa2_enabled = false;
}
void   pdd_enable_dynamic_sleep_all(bool onoff) {
   dsa2_enable(onoff);
   if (onoff)  {
      pdd_apply_all(pdd_enable_dynamic_sleep, NULL);
   }
   else {
      pdd_apply_all(pdd_disable_dynamic_sleep, NULL);
   }
}

bool pdd_is_dynamic_sleep_enabled() {
   return dsa2_is_enabled();
}


/** Function called for option "--vstats errors"
 *
 * @param depth  logical indentation depth
 */
void pdd_report_all_per_display_error_counts(int depth) {
   bool debug = false;
   DBGMSF(debug, "Starting");
   rpt_label(depth, "No per-display status code statistics are collected");
   rpt_nl();
   DBGMSF(debug, "Done");
}


/** Function called for option "--vstats calls"
 *
 * @param depth  logical indentation depth
 */
void pdd_report_all_per_display_call_stats(int depth) {
   bool debug = false;
   DBGMSF(debug, "Starting");
   rpt_label(depth, "No per-display call statistics are collected");
   rpt_nl();
   DBGMSF(debug, "Done");
}


/** Reports "--vstats elapsed" or "--istats elapsed" data for a single display
 *
 * @param  pdd    Per_Display_Data
 * @param  include_dsa_internal report internal dsa stats, if available
 * @param depth  logical indentation depth
 */
void pdd_report_elapsed(Per_Display_Data * pdd, bool include_dsa_internal, int depth) {
   // DBGMSG("include_dsa_internal=%s", sbool(include_dsa_internal));
   // bool debug = false;
   rpt_vstring(depth, "Elapsed time report for display %s", dpath_short_name_t(&pdd->dpath));
   int d1 = depth+1;

   const char * s0 = user_multiplier_source_name(pdd->user_multiplier_source);
   struct Results_Table * rtable = pdd_ensure_dsa2_data(pdd);
   char * s1 = (pdd->dsa2_enabled && rtable && dsa2_is_from_cache(rtable) ?   "  from cache" : "" );

   rpt_vstring(d1, "User sleep multiplier factor:   %7.2f  %s",   pdd->user_sleep_multiplier, s0);
   rpt_vstring(d1, "Initial adjusted multiplier:    %7.2f%s", pdd->initial_adjusted_sleep_multiplier, s1);
   if (pdd->final_successful_adjusted_sleep_multiplier < 0.0)
      rpt_vstring(d1, "Final adjusted multiplier:      Not set");
   else
      rpt_vstring(d1, "Final adjusted multiplier:      %7.2f",   pdd->final_successful_adjusted_sleep_multiplier);
   rpt_vstring(d1, "Total sleep time (milliseconds):  %5d",   pdd->total_sleep_time_millis);
   rpt_nl();

   char buf[20];
 #define FVAL(_title, _val)        \
   do { \
      if (_val == -1.0f)    \
         strcpy(buf, "Not set");   \
      else                         \
         g_snprintf(buf, 20, "%3.2f", _val); \
      rpt_vstring(d1, _title "   %s", buf); \
   } while (0)

   rpt_vstring(d1,
        "Successful sleep multiplier count:     %d",  pdd->successful_sleep_multiplier_ct);
   FVAL("Minimum successful sleep multiplier:", pdd->min_successful_sleep_multiplier);
   FVAL("Maximum successful sleep multiplier:", pdd->max_successful_sleep_multiplier);
   double avg = (pdd->successful_sleep_multiplier_ct == 0) ? -1.0f :
           pdd->total_successful_sleep_multiplier/ pdd->successful_sleep_multiplier_ct;
   FVAL("Average successful sleep multiplier:", avg);

#undef FVAL
   rpt_nl();

   if (include_dsa_internal) {
      if (pdd->dsa2_enabled && rtable) {
         dsa2_report_internal(rtable, d1);  // detailed internal info
         rpt_nl();
      }
   }
}


/** Reports "--vstats elapsed" or "--istats elapsed" data for all displays
 *
 * @param  pdd    Per_Display_Data
 * @param  include_dsa_internal report internal dsa stats, if available
 * @param depth  logical indentation depth
 */
void pdd_report_all_per_display_elapsed_stats(bool include_dsa_internal, int depth) {
   rpt_label(depth, "Per display elapsed time");
   for (int ndx = 0; ndx <= I2C_BUS_MAX; ndx++) {
      DDCA_IO_Path dpath;
      dpath.io_mode = DDCA_IO_I2C;
      dpath.path.i2c_busno = ndx;
      Per_Display_Data * pdd = pdd_get_per_display_data(dpath, false);
      if (pdd)
         pdd_report_elapsed(pdd, include_dsa_internal, depth+1);
   }
}


/** Resets the sleep-multiplier value for a display
 *
 * @param  pdd         #Per_Display_Data instance
 * @param  multiplier  new sleep-multiplier value
 */
void pdd_reset_multiplier(Per_Display_Data * pdd, DDCA_Sleep_Multiplier multiplier) {
   pdd->user_sleep_multiplier = multiplier;
   pdd->user_multiplier_source = Reset;
   if (pdd->dsa2_enabled) {
      dsa2_reset_results_table(pdd->dpath.path.i2c_busno, multiplier);
   }
}


/** Returns the sleep-multiplier in effect for the specified display.
 *
 * The sleep-multiplier is, in descending order
 * - Obtained from the dynamic sleep algorithm, if one is in effect
 * - Obtained from the command line or configuration file
 * - Default sleep-multiplier (1.0)
 *
 * @param  pdd Per_Display_Data for the display
 * @return sleep-multiplier
 */
DDCA_Sleep_Multiplier pdd_get_adjusted_sleep_multiplier(Per_Display_Data * pdd) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "pdd=%p, cur_loop_null_msg_ct=%d", pdd,pdd->cur_loop_null_msg_ct);
   float result = 1.0f;

   if (pdd->dynamic_sleep_active && pdd->dsa2_enabled) {
      struct Results_Table * rtable = pdd_ensure_dsa2_data(pdd);
      result = (rtable) ? dsa2_get_adjusted_sleep_mult(rtable) : pdd->user_sleep_multiplier;
   }
   else {
      result = pdd->user_sleep_multiplier;
   }

   DBGTRC_DONE(debug, TRACE_GROUP, "Returning %5.2f", result);
   return result;
}


/** Called from the retry loop when a retryable failure occurs in a write-read operation.
 *
 * Note this is NOT called when the final try in a write-read loop fails.
 *
 * @param  pdd              per display data instance
 * @param  ddcrc            status code of write-read operation
 * @param  remaining_tries  tries remaining in loop
 *
 *
 */
void pdd_note_retryable_failure(Per_Display_Data * pdd, DDCA_Status ddcrc, int remaining_tries) {
   if (pdd->dynamic_sleep_active) {
      if (pdd->dsa2_enabled) {
         struct Results_Table * rtable = pdd_ensure_dsa2_data(pdd);
         if (rtable)
            dsa2_note_retryable_failure(rtable, ddcrc, remaining_tries);
      }
      pdd_record_adjusted_sleep_multiplier(pdd, false);
      if (ddcrc == DDCRC_NULL_RESPONSE)
         pdd->cur_loop_null_msg_ct++;
   }
}


/** Called after then final try in a write-read retry loop, which may have succeeded or failed.
 *
 * @param  pdd
 * @param  ddcrc
 * @param  tries  number of tries that occurred
 *
 * Resets the per-loop counters for the next retryable operation.
 */
void  pdd_record_final(Per_Display_Data * pdd, DDCA_Status ddcrc, int tries) {
   if (pdd->dynamic_sleep_active) {
      if (pdd->dsa2_enabled) {
         struct Results_Table * rtable = pdd_ensure_dsa2_data(pdd);
         if (rtable)
            dsa2_record_final(rtable, ddcrc, tries, pdd->cur_loop_null_adjustment_occurred);
      }
      pdd_record_adjusted_sleep_multiplier(pdd, ddcrc==0);
   }
   pdd->cur_loop_null_msg_ct = 0;
   pdd->cur_loop_null_adjustment_occurred = false;
}


//
// Wrappers invoking Per_Display_Data functions by Display_Handle
//

void pdd_reset_multiplier_by_dh(
      Display_Handle * dh,
      DDCA_Sleep_Multiplier multiplier)
{
   pdd_reset_multiplier(dh->dref->pdd, multiplier);
}


DDCA_Sleep_Multiplier pdd_get_sleep_multiplier_by_dh(Display_Handle * dh)
{
   return pdd_get_adjusted_sleep_multiplier(dh->dref->pdd);
}


void pdd_note_retryable_failure_by_dh(
      Display_Handle * dh,
      DDCA_Status      ddcrc,
      int              remaining_tries)
{
   pdd_note_retryable_failure(dh->dref->pdd, ddcrc, remaining_tries);
}


void pdd_record_final_by_dh(Display_Handle * dh, DDCA_Status ddcrc, int retries) {
   pdd_record_final(dh->dref->pdd, ddcrc, retries);
}


//
// Initialization and Termination
//

void init_per_display_data() {
   RTTI_ADD_FUNC(pdd_get_per_display_data);
   RTTI_ADD_FUNC(pdd_cross_display_operation_start);
   RTTI_ADD_FUNC(pdd_cross_display_operation_end);
   RTTI_ADD_FUNC(pdd_get_adjusted_sleep_multiplier);

   g_mutex_init(&pdd_state_mutex);
   g_cond_init(&pdd_state_cond);

   per_display_data_hash = g_hash_table_new_full(g_direct_hash, NULL, NULL, per_display_data_destroy);
}

void terminate_per_display_data(bool wait) {
   if (wait && per_display_data_hash) {
      g_hash_table_destroy(per_display_data_hash);
      per_display_data_hash = NULL;
   }
   if (wait) {
      g_mutex_clear(&pdd_state_mutex);
      g_cond_clear(&pdd_state_cond);
   }
}
