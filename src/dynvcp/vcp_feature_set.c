/** @file vcp_feature_set.c
 */

// Copyright (C) 2014-2024 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

/** \cond */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util/debug_util.h"
#include "util/report_util.h"
/** \endcond */

#include "base/core.h"
#include "base/rtti.h"

#include "dynvcp/vcp_feature_set.h"

// Default trace class for this file
// static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_VCP;


/* Free only synthetic VCP_Feature_Table_Entrys,
 * not ones in the permanent data structure.
 */
static void free_transient_vcp_entry(gpointer ptr) {
   // DBGMSG("Starting.  ptr=%p", ptr);
   assert(ptr);

   VCP_Feature_Table_Entry * pfte = (VCP_Feature_Table_Entry *) ptr;
   // DBGMSG("pfte=%p, marker = %.4s   %s", pfte, pfte->marker, hexstring(pfte->marker,4));
   assert(memcmp(pfte->marker, VCP_FEATURE_TABLE_ENTRY_MARKER, 4) == 0);
   if (pfte->vcp_global_flags & DDCA_SYNTHETIC_VCP_FEATURE_TABLE_ENTRY) {
      free_synthetic_vcp_entry(pfte);
   }
}




void free_vcp_feature_set(VCP_Feature_Set * pset) {
   if (pset) {
      assert( memcmp(pset->marker, VCP_FEATURE_SET_MARKER, 4) == 0);

      if (pset->members) {
         g_ptr_array_set_free_func(pset->members, free_transient_vcp_entry);
         g_ptr_array_free(pset->members, true);
      }
      free(pset);
   }
}




VCP_Feature_Table_Entry *
get_vcp_feature_set_entry(
      VCP_Feature_Set * fset,
      unsigned          index)
{
   assert( fset && memcmp(fset->marker, VCP_FEATURE_SET_MARKER, 4) == 0);
   VCP_Feature_Table_Entry * ventry = NULL;
   if (index < fset->members->len)  // n. index is unsigned, no need to test if >= 0
      ventry = g_ptr_array_index(fset->members,index);
   return ventry;
}


int get_vcp_feature_set_size(VCP_Feature_Set * fset) {
   assert( fset && memcmp(fset->marker, VCP_FEATURE_SET_MARKER, 4) == 0);
   return fset->members->len;
}


void report_vcp_feature_set(VCP_Feature_Set* fset, int depth) {
   assert( fset && memcmp(fset->marker, VCP_FEATURE_SET_MARKER, 4) == 0);
   guint ndx = 0;
   for (; ndx < fset->members->len; ndx++) {
      VCP_Feature_Table_Entry * vcp_entry = NULL;
      vcp_entry = g_ptr_array_index(fset->members,ndx);
      rpt_vstring(depth,
                  "VCP code: %02X: %s",
                  vcp_entry->code,
                  get_non_version_specific_feature_name(vcp_entry)
                 );
   }
}


void dbgrpt_vcp_feature_set(VCP_Feature_Set* fset, int depth) {
   rpt_structure_loc("VCP_Feature_Set",fset,depth);
   int d1 = depth+1;
   int d2 = depth+2;

   assert( fset && memcmp(fset->marker, VCP_FEATURE_SET_MARKER, 4) == 0);
   rpt_vstring(depth, "Subset: %d (%s)", fset->subset, feature_subset_name(fset->subset));
   if (fset->members->len == 0)
      rpt_label(d1, "No members");
   else {
      for (guint ndx = 0; ndx < fset->members->len; ndx++) {
         VCP_Feature_Table_Entry * vcp_entry = g_ptr_array_index(fset->members,ndx);
         rpt_vstring(d1,
                     "VCP code: %02X: %s",
                     vcp_entry->code,
                     get_non_version_specific_feature_name(vcp_entry)
                    );
         char buf[50];
         rpt_vstring(d2, "Global feature flags: 0x%04x - %s",
                         vcp_entry->vcp_global_flags,
                         vcp_interpret_global_feature_flags(vcp_entry->vcp_global_flags, buf, 50) );
      }
   }
}

void init_vcp_feature_set(void) {
}

