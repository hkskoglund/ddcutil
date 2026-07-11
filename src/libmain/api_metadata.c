// api_metadata.c

// Copyright (C) 2018-2025 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

#include <errno.h>
#include <string.h>
 
#include "public/ddcutil_status_codes.h"
#include "public/ddcutil_c_api.h"

#include "util/report_util.h"
#include "util/string_util.h"

#include "base/core.h"
#include "base/displays.h"
#include "base/feature_lists.h"
#include "base/feature_set_ref.h"
#include "base/monitor_model_key.h"
#include "base/rtti.h"

#include "vcp/vcp_feature_codes.h"

#include "ddc/ddc_vcp_version.h"

#include "dynvcp/dyn_feature_codes.h"
#include "dynvcp/dyn_feature_files.h"
#include "dynvcp/dyn_feature_set.h"

#include "libmain/api_error_info_internal.h"
#include "libmain/api_base_internal.h"
#include "libmain/api_displays_internal.h"
#include "libmain/api_metadata_internal.h"


//
// Feature Lists
//
// TODO: Move most functions into directory src/base
//

static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_API;

const DDCA_Feature_List DDCA_EMPTY_FEATURE_LIST = {{0}};


void ddca_feature_list_clear(DDCA_Feature_List* vcplist) {
   feature_list_clear(vcplist);
}


DDCA_Feature_List
ddca_feature_list_add(DDCA_Feature_List * vcplist, uint8_t vcp_code) {
   feature_list_add(vcplist, vcp_code);
   return *vcplist;
}


bool ddca_feature_list_contains(DDCA_Feature_List vcplist, uint8_t vcp_code) {
   return feature_list_contains(&vcplist, vcp_code);
}


const char *
ddci_feature_list_id_name(
      DDCA_Feature_Subset_Id  feature_subset_id)
{
   char * result = NULL;
   switch (feature_subset_id) {
   case DDCA_SUBSET_KNOWN:
      result = "DDCA_SUBSET_KNOWN";
      break;
   case DDCA_SUBSET_COLOR:
      result = "DDCA_SUBSET_COLOR";
      break;
   case DDCA_SUBSET_PROFILE:
      result = "DDCA_SUBSET_PROFILE";
      break;
   case DDCA_SUBSET_MFG:
      result = "DDCA_SUBSET_MFG";
      break;
   case DDCA_SUBSET_UNSET:
      result = "DDCA_SUBSET_NONE";
      break;
   case DDCA_SUBSET_CAPABILITIES:
      result = "DDCA_SUBSET_CAPABILITIES";      // ???
      break;
   case DDCA_SUBSET_SCAN:
      result = "DDCA_SUBSET_SCAN";
      break;
   case DDCA_SUBSET_CUSTOM:
      result = "DDCA_SUBSET_CUSTOM";      // or VCP_SUBSET_NONE?
      break;
   }
   return result;
}


const char *
ddca_feature_list_id_name(
      DDCA_Feature_Subset_Id  feature_subset_id)
{
   return ddci_feature_list_id_name(feature_subset_id);
}


DDCA_Feature_List
feature_list_from_dyn_feature_set(Dyn_Feature_Set * fset)
{
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "feature_set = %p -> %s",
         (void*)fset, feature_subset_name(fset->subset));
   if (IS_DBGTRC(debug, TRACE_GROUP)) {
      dbgrpt_dyn_feature_set(fset, false, 1);
   }

   DDCA_Feature_List vcplist = {{0}};
   assert( fset && memcmp(fset->marker, DYN_FEATURE_SET_MARKER, 4) == 0);
   int ndx = 0;
   for (; ndx < fset->members_dfm->len; ndx++) {
      Display_Feature_Metadata * vcp_entry = g_ptr_array_index(fset->members_dfm,ndx);

      feature_list_add(&vcplist, vcp_entry->feature_code);

   }

   DBGTRC_RET_STRING(debug, TRACE_GROUP, feature_list_string(&vcplist, "", ","), "");

   return vcplist;
}

DDCA_Status
ddca_get_feature_list_by_dref(
      DDCA_Feature_Subset_Id  feature_set_id,
      DDCA_Display_Ref        ddca_dref,
      bool                    include_table_features,
      DDCA_Feature_List*      feature_list_loc)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "feature_subset_id=%d=0x%08x=%s, ddca_dref=%p, "
              "include_table_features=%s, feature_list_loc=%p",
              feature_set_id, feature_set_id, ddci_feature_list_id_name(feature_set_id),
          ddca_dref,
          sbool(include_table_features),
          feature_list_loc);
   assert(feature_list_loc);
   DDCA_Status psc = 0;
   VCP_Feature_Subset subset = VCP_SUBSET_NONE;  // pointless initialization to avoid compile warning

   WITH_VALIDATED_DR4(
         ddca_dref, psc, DREF_VALIDATE_BASIC_ONLY,
         {
               DDCA_MCCS_Version_Spec vspec = // dref->vcp_version;
                                             get_vcp_version_by_dref(dref);
               DBGMSF(debug, "vspec=%s", format_vspec_verbose(vspec) );
               assert(vcp_version_is_valid(vspec, /* allow unknown */ false));

               switch (feature_set_id) {
               case DDCA_SUBSET_KNOWN:
                  subset = VCP_SUBSET_KNOWN;
                  break;
               case DDCA_SUBSET_COLOR:
                  subset = VCP_SUBSET_COLOR;
                  break;
               case DDCA_SUBSET_PROFILE:
                  subset = VCP_SUBSET_PROFILE;
                  break;
               case DDCA_SUBSET_MFG:
                  subset = VCP_SUBSET_MFG;
                  break;
               case DDCA_SUBSET_UNSET:
                  subset = VCP_SUBSET_NONE;
                  break;
               case DDCA_SUBSET_CAPABILITIES:
                  subset = VCP_SUBSET_NONE;
                  // Currently handled in ddcui
                  DBGMSG("DDCA_SUBSET_CAPABILITIES -> VCP_SUBSET_NONE");
                  break;
               case DDCA_SUBSET_SCAN:
                  subset = VCP_SUBSET_SCAN;
                  break;
               case DDCA_SUBSET_CUSTOM:
                  subset = VCP_SUBSET_NONE;
                  // handled in ddcui
                  DBGMSG("DDCA_SUBSET_CUSTOM -> VCP_SUBSET_NONE");
                  break;
               }
               DBGMSF(debug, "subset=%d=%s", subset, feature_subset_name( subset));
               Feature_Set_Flags flags = 0x00;
               if (!include_table_features)
                  flags |= FSF_NOTABLE;
               Dyn_Feature_Set * fset = dyn_create_feature_set(subset, dref, flags);
               DDCA_Feature_List result = feature_list_from_dyn_feature_set(fset);
               memcpy(feature_list_loc, &result, sizeof(DDCA_Feature_List));
               dyn_free_feature_set(fset);
         }
   );

   DBGTRC_NOPREFIX(debug, TRACE_GROUP,
          "Feature list: %s", feature_list_string(feature_list_loc, "", ","));
   API_EPILOG_RET_DDCRC(debug, RESPECT_QUIESCE, psc, "feature_set_id=%d=0x%08x=%s, subset=%d=%s",
         feature_set_id, feature_set_id, ddci_feature_list_id_name(feature_set_id),
         subset, feature_subset_name(subset));
}


bool
ddca_feature_list_eq(
      DDCA_Feature_List vcplist1,
      DDCA_Feature_List vcplist2)
{
   return memcmp(&vcplist1, &vcplist2, sizeof(DDCA_Feature_List)) == 0;
}


DDCA_Feature_List
ddca_feature_list_or(
      DDCA_Feature_List vcplist1,
      DDCA_Feature_List vcplist2)
{
   return feature_list_or(&vcplist1, &vcplist2);
}


DDCA_Feature_List
ddca_feature_list_and(
      DDCA_Feature_List vcplist1,
      DDCA_Feature_List vcplist2)
{
   return feature_list_and(&vcplist1, &vcplist2);
}


DDCA_Feature_List
ddca_feature_list_and_not(
      DDCA_Feature_List vcplist1,
      DDCA_Feature_List vcplist2)
{
   return feature_list_and_not(&vcplist1, &vcplist2);
}


int
ddca_feature_list_count(
      DDCA_Feature_List feature_list)
{
   return feature_list_count(&feature_list);
}


const char *
ddca_feature_list_string(
      DDCA_Feature_List feature_list,
      const char * value_prefix,
      const char * sepstr)
{
   return feature_list_string(&feature_list, value_prefix, sepstr);
}


//
// Feature Metadata
//


// UNPUBLISHED
/**
 * Gets characteristics of a VCP feature.
 *
 * VCP characteristics (C vs NC, RW vs RO, etc) can vary by MCCS version.
 *
 * @param[in]  feature_code     VCP feature code
 * @param[in]  vspec            MCCS version (may be DDCA_VSPEC_UNKNOWN)
 * @param[out] p_feature_flags  address of flag field to fill in
 * @return     status code
 * @retval     DDCRC_ARG        invalid MCCS version
 * @retval     DDCRC_UNKNOWN_FEATURE  unrecognized feature
 *
 * @since 0.9.0
 */
DDCA_Status
ddca_get_feature_flags_by_vspec(
      DDCA_Vcp_Feature_Code         feature_code,
      DDCA_MCCS_Version_Spec        vspec,
      DDCA_Feature_Flags *          feature_flags)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, NORESPECT_QUIESCE, "");
   DDCA_Status psc = DDCRC_ARG;
   API_PRECOND_W_EPILOG(feature_flags);
   if (vcp_version_is_valid(vspec, /*unknown_ok*/ true)) {
      Display_Feature_Metadata * dfm =  get_version_feature_info_by_vspec_dfm(
            feature_code,
            vspec,
            false,                       // with_default
            true);                       // false => version specific, true=> version sensitive
      if (dfm) {
         *feature_flags = dfm->version_feature_flags;
         dfm_free(dfm);
         psc = 0;
      }
      else {
         psc = DDCRC_UNKNOWN_FEATURE;
      }
   }
   API_EPILOG_RET_DDCRC(debug, false, psc, "");
}

DDCA_Status
ddca_get_feature_metadata_by_vspec(
      DDCA_Vcp_Feature_Code       feature_code,
      DDCA_MCCS_Version_Spec      vspec,
      bool                        create_default_if_not_found,
      DDCA_Feature_Metadata **    info_loc) //
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, NORESPECT_QUIESCE, "feature_code=0x%02x, vspec=%s, create_default_if_not_found=%s, info_loc=%p",
                 feature_code, format_vspec_verbose(vspec), sbool(create_default_if_not_found), info_loc);
   API_PRECOND_W_EPILOG(info_loc);
   *info_loc = NULL;

   DDCA_Feature_Metadata * meta = NULL;
   DDCA_Status psc = 0;

   if (!vcp_version_is_valid(vspec, true)) {
      psc = DDCRC_ARG;
      goto bye;
   }

   Display_Feature_Metadata * dfm =
         get_version_feature_info_by_vspec_dfm(
               feature_code,
               vspec,
               create_default_if_not_found,
               true);        // false => version specific, true=> version sensitive
   if (dfm) {
      meta = dfm_to_ddca_feature_metadata(dfm);
      if (!meta) {
         psc = DDCRC_OTHER;
      }
      dfm_free(dfm);
   }
   else {
      psc = create_default_if_not_found ? DDCRC_OTHER : DDCRC_UNKNOWN_FEATURE;
   }

bye:
   if (debug) {
      DBGMSG("Returning: %s", psc_desc(psc));
      if (psc == 0 && meta)
         dbgrpt_ddca_feature_metadata(meta, 2);
   }
   *info_loc = meta;

   API_EPILOG_BEFORE_RETURN(debug, NORESPECT_QUIESCE, psc, "");
   return psc;
}


DDCA_Status
ddca_get_feature_metadata_by_dref(
      DDCA_Vcp_Feature_Code       feature_code,
      DDCA_Display_Ref            ddca_dref,
      bool                        create_default_if_not_found,
      DDCA_Feature_Metadata **    metadata_loc)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "feature_code=0x%02x, ddca_dref=%p, create_default_if_not_found=%s, meta_loc=%p",
                     feature_code, ddca_dref, sbool(create_default_if_not_found), metadata_loc);
   assert(metadata_loc);

   DDCA_Status psc = 0;
   WITH_VALIDATED_DR4(
         ddca_dref, psc, DREF_VALIDATE_BASIC_ONLY,
         {
               DDCA_Feature_Metadata * external_metadata = NULL;
               Display_Feature_Metadata * internal_metadata =
                  dyn_get_feature_metadata_by_dref(feature_code, dref, true, create_default_if_not_found);
               if (!internal_metadata) {
                  psc = DDCRC_NOT_FOUND;
               }
               else {
                  external_metadata = dfm_to_ddca_feature_metadata(internal_metadata);
                  if (!external_metadata) {
                     psc = DDCRC_OTHER;
                  }
                  dfm_free(internal_metadata);
               }
               *metadata_loc = external_metadata;
         }
   );
   API_EPILOG_RET_DDCRC(debug, RESPECT_QUIESCE, psc, "");
   return psc;
}


DDCA_Status
ddca_get_feature_metadata_by_dh(
      DDCA_Vcp_Feature_Code       feature_code,
      DDCA_Display_Handle         ddca_dh,
      bool                        create_default_if_not_found,
      DDCA_Feature_Metadata **    metadata_loc)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE,
          "feature_code=0x%02x, ddca_dh=%p->%s, create_default_if_not_found=%s, metadata_loc=%p",
          feature_code, ddca_dh, dh_repr((Display_Handle *)ddca_dh), sbool(create_default_if_not_found), metadata_loc);
   API_PRECOND_W_EPILOG(metadata_loc);
   DDCA_Status psc = 0;
   WITH_VALIDATED_DH3(
         ddca_dh, psc,
         {
               if (debug)
                  dbgrpt_display_ref(dh->dref, true, 1);

               DDCA_Feature_Metadata * external_metadata = NULL;
               Display_Feature_Metadata * internal_metadata =
                  dyn_get_feature_metadata_by_dh(feature_code, dh, /*check_udf=*/ true, create_default_if_not_found);
               if (!internal_metadata) {
                  psc = DDCRC_NOT_FOUND;
               }
               else {
                  external_metadata = dfm_to_ddca_feature_metadata(internal_metadata);
                  if (!external_metadata) {
                     psc = DDCRC_OTHER;
                  }
                  dfm_free(internal_metadata);
               }
               *metadata_loc = external_metadata;
                if (psc == 0 && IS_DBGTRC(debug,TRACE_GROUP)) {
                   dbgrpt_ddca_feature_metadata(external_metadata, 5);
                }
         }
      );
   API_EPILOG_RET_DDCRC(debug, RESPECT_QUIESCE, psc, "");
}

void
ddca_free_feature_metadata(DDCA_Feature_Metadata* metadata) {
   bool debug = false;
   API_PROLOG(debug, NORESPECT_QUIESCE, "metadata=%p", metadata);
   if (metadata) {
      // Internal DDCA_Feature_Metadata instances (DDCA_PERSISTENT_METADATA) should never make it out into the wild
      if ( (memcmp(metadata->marker, DDCA_FEATURE_METADATA_MARKER, 4) == 0) &&
           (!(metadata->feature_flags & DDCA_PERSISTENT_METADATA)) )
      {
         free_ddca_feature_metadata(metadata);
      }
   }
   API_EPILOG_BEFORE_RETURN(debug, NORESPECT_QUIESCE, 0, "");
}


// returns pointer into permanent internal data structure, caller should not free
const char *
ddca_get_feature_name(DDCA_Vcp_Feature_Code feature_code) {
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "feature_code=0x%02x", feature_code);
   // do we want get_feature_name()'s handling of mfg specific and unrecognized codes?
   char * result = get_feature_name_by_id_only(feature_code);
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "Returning %s", result);
   return result;
}



//
// Display Inquiry
//


DDCA_Status
ddca_get_simple_nc_feature_value_name_by_table(
      const DDCA_Feature_Value_Entry * feature_value_table,
      uint8_t                     feature_value,
      const char**                value_name_loc)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, NORESPECT_QUIESCE, "feature_value_table = %p, feature_value = 0x%02x", feature_value_table, feature_value);
   DDCA_Status rc = 0;

   assert(value_name_loc);
   DDCA_Feature_Value_Entry * feature_value_entries = (DDCA_Feature_Value_Entry *)feature_value_table;
   *value_name_loc = sl_value_table_lookup(feature_value_entries, (Byte)feature_value);
   if (!*value_name_loc)
      rc = DDCRC_NOT_FOUND;               // correct handling for value not found?
   assert ( (rc==0 && *value_name_loc) || (rc!=0 && !*value_name_loc) );
   API_EPILOG_RET_DDCRC(debug, NORESPECT_QUIESCE, rc, "");
}

void
ddca_dbgrpt_feature_metadata(
      const DDCA_Feature_Metadata * md,
      int                     depth)
{
   bool debug = false;
   API_PROLOG_NO_DISPLAY_IO(debug, NORESPECT_QUIESCE, "");
   dbgrpt_ddca_feature_metadata((DDCA_Feature_Metadata *)md, depth);
   API_EPILOG_NO_RETURN(debug, NORESPECT_QUIESCE, "");
}


//
//  Dynamic
//

bool
ddca_enable_udf(bool onoff)
{
   bool debug = false;
   API_PROLOG(debug, NORESPECT_QUIESCE, "onoff=%s", SBOOL(onoff));

   bool oldval = enable_dynamic_features;
   enable_dynamic_features = onoff;

   API_EPILOG_RET_BOOL(debug, NORESPECT_QUIESCE, oldval, "");
}


bool
ddca_is_udf_enabled(void)
{
   bool debug = false;
   API_PROLOG(debug, NORESPECT_QUIESCE, "");
   API_EPILOG_RET_BOOL(debug, NORESPECT_QUIESCE, enable_dynamic_features, "");
}


DDCA_Status
ddca_dfr_check_by_dref(DDCA_Display_Ref ddca_dref)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "ddca_dref=%p", ddca_dref);

   DDCA_Status psc = 0;
   WITH_VALIDATED_DR4(ddca_dref, psc, DREF_VALIDATE_BASIC_ONLY,
      {
            Error_Info * ddc_excp = dfr_check_by_dref(dref);
            if (ddc_excp) {
               if (ddc_excp->status_code != DDCRC_NOT_FOUND) {
                  psc = ddc_excp->status_code;
                  save_thread_error_detail(error_info_to_ddca_detail(ddc_excp));
               }
               errinfo_free(ddc_excp);
            }
      }
   );

   API_EPILOG_RET_DDCRC(debug, RESPECT_QUIESCE, psc, "");
}


DDCA_Status
ddca_dfr_check_by_dh(DDCA_Display_Handle ddca_dh)
{
   bool debug = false;
   free_thread_error_detail();
   API_PROLOGX(debug, RESPECT_QUIESCE, "ddca_dh=%p", ddca_dh);

   DDCA_Status psc = 0;
   WITH_VALIDATED_DH3(ddca_dh, psc,
      {
            DBGTRC_NOPREFIX(debug, DDCA_TRC_NONE, "dh=%s", dh_repr_p(dh));
            Error_Info * ddc_excp = dfr_check_by_dh(dh);
            if (ddc_excp) {
               if (ddc_excp->status_code != DDCRC_NOT_FOUND) {
                  psc = ddc_excp->status_code;
                  save_thread_error_detail(error_info_to_ddca_detail(ddc_excp));
               }
               errinfo_free(ddc_excp);
           }
      }
   );

   API_EPILOG_RET_DDCRC(debug, RESPECT_QUIESCE, psc, "ddca_dh=%p->%s.",
          ddca_dh, dh_repr((Display_Handle *)ddca_dh) );
}


void init_api_metadata(void) {
   RTTI_ADD_FUNC(ddca_free_feature_metadata);
   RTTI_ADD_FUNC(ddca_get_feature_list_by_dref);
   RTTI_ADD_FUNC(ddca_get_feature_metadata_by_vspec);
   RTTI_ADD_FUNC(ddca_get_feature_metadata_by_dref);
   RTTI_ADD_FUNC(ddca_get_feature_metadata_by_dh);
   RTTI_ADD_FUNC(ddca_get_simple_nc_feature_value_name_by_table);
   RTTI_ADD_FUNC(ddca_enable_udf);
   RTTI_ADD_FUNC(ddca_is_udf_enabled);
   RTTI_ADD_FUNC(ddca_dfr_check_by_dref);   // error because deprecated
   RTTI_ADD_FUNC(ddca_dfr_check_by_dh);
}
