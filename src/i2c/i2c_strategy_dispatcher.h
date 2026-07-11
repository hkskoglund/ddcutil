/** \file i2c_strategy_dispatcher.h
 *
 *  Dispatcher for I2C I/O strategies. Allows switching between IOCTL and FILEIO
 *  to support driver-specific workarounds (e.g. the NVIDIA EINVAL bug).
 */
// Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef I2C_STRATEGY_DISPATCHER_H_
#define I2C_STRATEGY_DISPATCHER_H_

#include "util/coredefs.h"

#include "base/execution_stats.h"
#include "base/status_code_mgt.h"
#include "base/i2c_bus_base.h"

#include "i2c_execute.h"

const char *
i2c_io_strategy_id_name(I2C_IO_Strategy_Id id);

/** Describes one I2C IO strategy */
typedef struct {
   I2C_IO_Strategy_Id strategy_id;       ///< id of strategy
   char *             strategy_name;     ///< name of strategy
   I2C_Writer         i2c_writer;        ///< writer function
   I2C_Reader         i2c_reader;        ///< read function
   char *             i2c_writer_name;   ///< write function name
   char *             i2c_reader_name;   ///< read function name
} I2C_IO_Strategy;

bool
is_nvidia_einval_bug(I2C_IO_Strategy_Id strategy_id, int busno, int rc);

void
i2c_set_io_strategy_by_id(I2C_IO_Strategy_Id strategy_id);

I2C_IO_Strategy_Id
i2c_get_bus_strategy_id(int busno);

I2C_IO_Strategy_Id
i2c_get_io_strategy_id(void);

Status_Errno_DDC
invoke_i2c_writer(
      int    fd,
      Byte   slave_address,
      int    bytect,
      Byte * bytes_to_write);

Status_Errno_DDC
invoke_i2c_reader(
       int        fd,
       Byte       slave_address,
       bool       read_bytewise,
       int        bytect,
       Byte *     readbuf);

void init_i2c_strategy_dispatcher(void);

#endif /* I2C_STRATEGY_DISPATCHER_H_ */
