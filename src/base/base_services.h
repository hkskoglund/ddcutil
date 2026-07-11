/** \file base_services.h
 *  Initialize and release base services.
 */

// Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef BASE_SERVICES_H_
#define BASE_SERVICES_H_

#include <stdbool.h>

void init_base_services(void);

void terminate_base_services(bool wait);

#endif /* BASE_SERVICES_H_ */
