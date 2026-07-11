/** @file ddc_serialize.h */

// Copyright (C) 2023 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DDC_SERIALIZE_H_
#define DDC_SERIALIZE_H_

#include <glib.h>
#include <stdbool.h>

#include "base/displays.h"

extern bool   display_caching_enabled;
void          ddc_enable_displays_cache(bool onoff);
char *        ddc_displays_cache_file_name(void);
bool          ddc_store_displays_cache(void);
void          ddc_restore_displays_cache(void);
void          ddc_erase_displays_cache(void);
Display_Ref * ddc_find_deserialized_display(int busno, Byte* edidbytes);
Display_Ref * ddc_take_deserialized_display(int busno, Byte* edidbytes);
void          init_ddc_serialize(void);
void          terminate_ddc_serialize(bool wait);

#endif /* DDC_SERIALIZE_H_ */
