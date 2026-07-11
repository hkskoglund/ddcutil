/** @file i2c_services.h
 */

// Copyright (C) 2022-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef I2C_SERVICES_H_
#define I2C_SERVICES_H_

void init_i2c_services(void);
void terminate_i2c_services(bool wait);
void init_i2c_services(void);

#endif /* I2C_SERVICES_H_ */
