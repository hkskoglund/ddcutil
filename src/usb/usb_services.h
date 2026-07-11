/** @file usb_services.h */

// Copyright (C) 2023 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef USB_SERVICES_H_
#define USB_SERVICES_H_

void init_usb_services(void);
void terminate_usb_services(bool wait);

#endif /* USB_SERVICES_H_ */
