/** \file i2c_execute.c
 *
 * Basic functions for writing to and reading from the I2C bus using
 * alternative mechanisms.
 */
// Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

/** \cond */
#include "ddcutil_types.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
/** \endcond */

#include "util/coredefs.h"
#include "util/debug_util.h"
#include "util/file_util.h"
#include "util/report_util.h"
#include "util/string_util.h"
#include "util/i2c_util.h"
#include "util/sysfs_i2c_util.h"

#include "base/core.h"
#include "base/ddc_errno.h"
#include "base/execution_stats.h"
#include "base/linux_errno.h"
#include "base/parms.h"
#include "base/rtti.h"
#include "base/tuned_sleep.h"

#ifdef TARGET_BSD
#include "bsd/i2c.h"
#include "bsd/i2c-dev.h"
#else
#include "i2c/wrap_i2c-dev.h"
#endif

#include "i2c_execute.h"


// Trace class for this file
static DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_I2C;

/** Default timeout for poll() operations in milliseconds */
#define I2C_IO_POLL_TIMEOUT_MS 100

/** Global variable.  Controls whether function #i2c_set_addr() attempts retry
 *  after EBUSY error by changing ioctl op I2C_SLAVE to I2C_SLAVE_FORCE.
 */
bool i2c_forceable_slave_addr_flag = false;

/** Helper to wait for an I2C file descriptor to be ready for I/O.
 *
 * @param fd      file descriptor
 * @param events  poll events to wait for (e.g., POLLIN, POLLOUT)
 * @return 0 on success, negative errno on failure/timeout
 */
static Status_Errno
wait_for_io_ready(int fd, short events) {
   struct pollfd pfds[1];
   pfds[0].fd = fd;
   pfds[0].events = events;
   int pollrc;
   do {
      RECORD_IO_EVENT(fd, IE_OTHER, (pollrc = poll(pfds, 1, I2C_IO_POLL_TIMEOUT_MS)));
   } while (pollrc < 0 && errno == EINTR);
   if (pollrc < 0) return -errno;
   if (pollrc == 0) return -ETIMEDOUT;

   if (pfds[0].revents & POLLNVAL) return -EBADF;
   if (pfds[0].revents & (POLLERR | POLLHUP)) return -EIO;
   if (pfds[0].revents & events) return 0;

   // Fallback for unexpected revent states if pollrc > 0
   return -EIO;
}

Status_Errno
i2c_set_addr0(int fd, uint16_t op, int addr) {
   bool debug = false;

   DBGTRC_STARTING(debug, TRACE_GROUP,
                 "fd=%d, addr=0x%02x, filename=%s, op=%s",
                 fd, addr,
                 filename_for_fd_t(fd),
                 (op == I2C_SLAVE) ? "I2C_SLAVE" : "I2C_SLAVE_FORCE");

   Status_Errno result = 0;
   int ioctl_rc = 0;
   int errsv = 0;

   do {
   RECORD_IO_EVENT(fd, IE_OTHER, ( ioctl_rc = ioctl(fd, op, addr) ) );
   } while (ioctl_rc < 0 && errno == EINTR);

   if (ioctl_rc < 0) {
      errsv = errno;
      if (errsv == EBUSY) {
         DBGTRC_NOPREFIX(debug, TRACE_GROUP, "ioctl(%s, I2C_SLAVE, 0x%02x) returned EBUSY",
                   filename_for_fd_t(fd), addr);
      }
      else {
         REPORT_IOCTL_ERROR( (op == I2C_SLAVE) ? "I2C_SLAVE" : "I2C_SLAVE_FORCE", errsv);
      }
      result = -errsv;
   }

   assert(result <= 0);
   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, result, "");
   return result;
}


/** Sets the slave address to be used in subsequent i2c-dev write() and read()
 *  operations.
 *
 *  @param fd   file descriptor
 *  @param addr slave address
 *  @return     status code
 */
Status_Errno
i2c_set_addr(int fd, int addr) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP,
                 "fd=%d, addr=0x%02x, filename=%s, i2c_forceable_slave_addr_flag=%s",
                 fd, addr,
                 filename_for_fd_t(fd),
                 sbool(i2c_forceable_slave_addr_flag) );

   Status_Errno result = 0;
   uint16_t op = I2C_SLAVE;

   result = i2c_set_addr0(fd, I2C_SLAVE, addr);

   if (result == -EBUSY &&
       i2c_forceable_slave_addr_flag)
   {
      COUNT_STATUS_CODE(result);

      result = i2c_set_addr0(
          fd,
          I2C_SLAVE_FORCE,
          addr);

      op = I2C_SLAVE_FORCE;
   }

   if (result == -EBUSY) {
      char msgbuf[128];
      g_snprintf(msgbuf, sizeof(msgbuf), "set_addr(%s,%s,0x%02x) failed, error = EBUSY",
                             filename_for_fd_t(fd),
                             (op == I2C_SLAVE) ? "I2C_SLAVE" : "I2C_SLAVE_FORCE",
                             addr);
      DBGTRC_NOPREFIX(debug || get_output_level() >= DDCA_OL_VERBOSE, TRACE_GROUP, "%s", msgbuf);
      SYSLOG2(DDCA_SYSLOG_ERROR, "%s", msgbuf);
   }
   else if (result == 0 && op == I2C_SLAVE_FORCE) {
      char msgbuf[128];
      g_snprintf(msgbuf, sizeof(msgbuf), "set_addr(%s,I2C_SLAVE_FORCE,0x%02x) succeeded on retry after EBUSY error",
            filename_for_fd_t(fd),
            addr);
      DBGTRC_NOPREFIX(debug || get_output_level() >= DDCA_OL_VERBOSE, TRACE_GROUP, "%s", msgbuf);
      SYSLOG2(DDCA_SYSLOG_ERROR, "%s", msgbuf);
   }

   assert(result <= 0);
   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, result, "");
   return result;
}


static bool read_with_timeout  = false;
static bool write_with_timeout = false;

void set_i2c_fileio_use_timeout(bool yesno) {
   // DBGMSG("Setting  %s", sbool(yesno));
   read_with_timeout  = yesno;
   write_with_timeout = yesno;
}

bool get_i2c_fileio_use_timeout() {
   return read_with_timeout;
}


/** Writes to i2c bus using write()
 *
 * @param  fd              Linux file descriptor
 * @param  slave_address   I2C slave address being written to (unused)
 * @param  bytect          number of bytes to write
 * @param  pbytes          pointer to bytes to write
 *
 * @retval 0               success
 * @retval DDCRC_DDC_DATA  incorrect number of bytes read
 * @retval -errno          negative Linux error number
 */
Status_Errno_DDC
i2c_fileio_writer(
      int    fd,
      Byte   slave_address,
      int    bytect,
      Byte * pbytes) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP,
                   "fd=%d, filename=%s, slave_address=0x%02x, bytect=%d, pbytes=%p -> %s",
                   fd, filename_for_fd_t(fd), slave_address,
                   bytect, pbytes, hexstring_t(pbytes, bytect));
   int rc = 0;

   rc = i2c_set_addr(fd, slave_address);
   if (rc < 0)
      goto bye;

   if (write_with_timeout) {
      rc = wait_for_io_ready(fd, POLLOUT);
      if (rc < 0) {
         if (rc == -ETIMEDOUT)
            DBGMSG("poll() timed out waiting for write ready after %d ms", I2C_IO_POLL_TIMEOUT_MS);
         goto bye;
      }
   }

   ssize_t bytes_written;
   do {
     RECORD_IO_EVENT(
           fd,
           IE_FILEIO_WRITE,
           ( bytes_written = write(fd, pbytes, bytect) )
           );
   } while (bytes_written < 0 && errno == EINTR);

   if (bytes_written >= 0) {
      if (bytes_written == bytect)
         rc = 0;
      else {
         DBGMSF(debug, "Short write: requested %d, actual %zd", bytect, bytes_written);
         rc = DDCRC_DDC_DATA;
      }
   }
   else {
      int errsv = errno;
      DBGMSF(debug, "write() failed, errno=%s", linux_errno_desc(errsv));
      rc = -errsv;
   }

  bye:
     DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc, "");
     return rc;
  }


/** Reads from I2C bus using read()
 *
 * @param  fd            Linux file descriptor
 * @param  slave_address I2C slave address being read from
 * @param  read_bytewise if true, use single byte reads
 * @param  bytect        number of bytes to read
 * @param  readbuf       read bytes into this buffer
 *
 * @retval 0                success
 * @retval DDCRC_DDC_DATA   incorrect number of bytes read
 * @retval -errno           negative Linux errno value from read()
 *
 * @remark
 * read_bytewise == true fails on some monitors, should generally be false
 */
Status_Errno_DDC
i2c_fileio_reader(
      int    fd,
      Byte   slave_address,
      bool   single_byte_reads,
      int    bytect,
      Byte * readbuf)
{
   bool debug = false;
   if (!readbuf)
      return -EINVAL;

   if (bytect <= 0)
      return -EINVAL;
   DBGTRC_STARTING(debug, TRACE_GROUP,
                   "fd=%d, fn=%s, bytect=%d, slave_address=0x%02x, single_byte_reads=%s",
                   fd, filename_for_fd_t(fd),
                   bytect, slave_address, sbool(single_byte_reads));

   int rc = i2c_set_addr(fd, slave_address);
   if (rc < 0)
      goto bye;

   if (single_byte_reads) {
      for (int ndx = 0; ndx < bytect && rc == 0; ndx++) {
         if (read_with_timeout) {
            rc = wait_for_io_ready(fd, POLLIN);
            if (rc < 0) break;
         }

         ssize_t this_read;
         do {
         RECORD_IO_EVENT(
            fd,
            IE_FILEIO_READ,
            ( this_read = read(fd, readbuf + ndx, 1) )
           );
         } while (this_read < 0 && errno == EINTR);

         if (this_read == 1)
            rc = 0;
         else if (this_read >= 0)
            rc = DDCRC_DDC_DATA;
         else
            rc = -errno;
      }
   }
   else {
      if (read_with_timeout) {
         rc = wait_for_io_ready(fd, POLLIN);
         if (rc < 0) {
            if (rc == -ETIMEDOUT)
               DBGMSG("poll() timed out waiting for read ready after %d ms", I2C_IO_POLL_TIMEOUT_MS);
            goto bye;
         }
      }

      ssize_t total_read;
      do {
      RECORD_IO_EVENT(
         fd,
         IE_FILEIO_READ,
         ( total_read = read(fd, readbuf, bytect) )
      );
      } while (total_read < 0 && errno == EINTR);

      if (total_read >= 0) {
         if (total_read == bytect)
           rc = 0;
         else {
            DBGMSF(debug, "Short read: requested %d, actual %zd", bytect, total_read);
            rc = DDCRC_DDC_DATA;    // was DDCRC_BAD_BYTECT
         }
      }
      else
         rc = -errno;
   }

bye:
   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc, "readbuf: %s", hexstring_t(readbuf, bytect));
   return rc;
}


STATIC void
dbgrpt_i2c_msg(int depth, struct i2c_msg message) {
   rpt_vstring(depth, "addr:    0x%04x", message.addr);   //      __u16 addr;
   rpt_vstring(depth, "flags:   0x%04x", message.flags);
   // #define I2C_M_RD     0x0001   /* guaranteed to be 0x0001! */
   // #define I2C_M_TEN          0x0010   /* use only if I2C_FUNC_10BIT_ADDR */
   // #define I2C_M_DMA_SAFE     0x0200   /* use only in kernel space */
   // #define I2C_M_RECV_LEN     0x0400   /* use only if I2C_FUNC_SMBUS_READ_BLOCK_DATA */
   // #define I2C_M_NO_RD_ACK    0x0800   /* use only if I2C_FUNC_PROTOCOL_MANGLING */
   // #define I2C_M_IGNORE_NAK   0x1000   /* use only if I2C_FUNC_PROTOCOL_MANGLING */
   // #define I2C_M_REV_DIR_ADDR 0x2000   /* use only if I2C_FUNC_PROTOCOL_MANGLING */
   // #define I2C_M_NOSTART      0x4000   /* use only if I2C_FUNC_NOSTART */
   // #define I2C_M_STOP         0x8000   /* use only if I2C_FUNC_PROTOCOL_MANGLING */
   rpt_vstring(depth, "len:     0x%04x (%d)", message.len, message.len);  // __u16
   // rpt_vstring(depth, "buf:     %p ->  %s", message.buf, hexstring_t(message.buf, message.len)); // __u8 *buf;
   rpt_vstring(depth, "buf:     %p", message.buf); // __u8 *buf;
}


STATIC void
dbgrpt_i2c_rdwr_ioctl_data(int depth, struct i2c_rdwr_ioctl_data * data) {
   bool debug = false;
   DBGMSF(debug, "data=%p", data);
   rpt_structure_loc("i2c_rdwr_ioctl_data", data, depth);
   int d1 = depth+1;
   int d2 = depth+2;
   rpt_vstring(d1, "nmsgs:    %d", data->nmsgs);
   for (int ndx = 0; ndx < data->nmsgs; ndx++) {
      struct i2c_msg  cur = data->msgs[ndx];
      rpt_vstring(d1, "i2c_msg[%d]", ndx);
      // rpt_structure_loc("i2c_msg", cur, depth);
      dbgrpt_i2c_msg(d2, cur);
   }
}


/** Writes to I2C bus using ioctl(I2C_RDWR)
 *
 * @param  fd             Linux file descriptor
 * @param  slave_address  slave address to write to
 * @param  bytect         number of bytes to write
 * @param  pbytes         pointer to bytes to write
 *
 * @retval 0    success
 * @retval <0   negative Linux errno value
 */
Status_Errno_DDC
i2c_ioctl_writer(
      int    fd,
      Byte   slave_address,
      int    bytect,
      Byte * pbytes)
{
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP,
         "fh=%d, filename=%s, slave_address=0x%02x, bytect=%d, pbytes=%p -> %s",
         fd, filename_for_fd_t(fd), slave_address, bytect, pbytes, hexstring_t(pbytes, bytect));

   int rc = 0;
   struct i2c_msg              messages[1];
   struct i2c_rdwr_ioctl_data  msgset;

   // The memset() calls are logically unnecessary, and code works fine without them.
   // However, without the memset() calls, valgrind complains about uninitialized bytes
   // on the ioctl() call.
   // See:  https://stackoverflow.com/questions/17859320/valgrind-error-in-ioctl-call-while-sending-an-i2c-message
   // Also: https://github.com/the-tcpdump-group/libpcap/issues/1083
   memset(messages,0, sizeof(messages));
   memset(&msgset,0,sizeof(msgset));

   messages[0].addr  = slave_address;
   messages[0].flags = 0;
   messages[0].len   = bytect;
   messages[0].buf   = pbytes;

   msgset.msgs  = messages;
   msgset.nmsgs = 1;

   if (IS_DBGTRC(debug, DDCA_TRC_NONE))
      dbgrpt_i2c_rdwr_ioctl_data(1, &msgset);

   // per ioctl() man page:
   // if success:
   //    normally:  0
   //    occasionally >0 is output parm
   // if error:
   //    -1, errno is set
   // 11/15: as seen: always returns 1 for success
   do {
   RECORD_IO_EVENT(
         fd,
         IE_IOCTL_WRITE,
         ( rc = ioctl(fd, I2C_RDWR, &msgset) )
         );
   } while (rc < 0 && errno == EINTR);

   int errsv = errno;
   if (rc < 0) {
      if (rc != -1) {
         DBGTRC_NOPREFIX(debug, TRACE_GROUP,  "Unexpected: ioctl() write returned %d", rc);
         SYSLOG2(DDCA_SYSLOG_ERROR,
               "Unexpected: (%s) ioctl() write returned %d", __func__, rc);
         // show_backtrace(1);
      }
      rc = -errsv;
   }
   else {    // (rc >= 0) {
      if (rc != 1)   {   // expected success value
         DBGTRC_NOPREFIX(debug, TRACE_GROUP,  "Unexpected: ioctl() write returned %d", rc);
         SYSLOG2(DDCA_SYSLOG_ERROR, "(%s) Unexpected: ioctl() write returned %d", __func__, rc);
         // show_backtrace(1);
      }
      rc = 0;
   }

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc, "fh=%d, filename=%s", fd, filename_for_fd_t(fd));
   return rc;
}


/** Reads from I2C bus using ioctl(I2C_RDWR)
 *
 * @param  fd         Linux file descriptor
 * @param  slave_addr slave address to read from
 * @param  bytect     number of bytes to read
 * @param  readbuf    read bytes into this buffer
 *
 * @retval 0    success
 * @retval <0   negative Linux errno value
 */
STATIC Status_Errno_DDC
i2c_ioctl_reader1(
      int    fd,
      Byte   slave_addr,
      int    bytect,
      Byte * readbuf) {
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP, "fd=%d, fn=%s, slave_addr=0x%02x, bytect=%d, readbuf=%p",
                 fd, filename_for_fd_t(fd), slave_addr, bytect, readbuf);

   // If read fails, readbuf will not be set.
   // Initialize it here, otherwise valgrind complains about uninitialized variable
   // in hexstring_t()
   memset(readbuf, 0x00, bytect);

   int rc = 0;
   // Optimization: Use stack allocation instead of calloc() to reduce memory 
   // management overhead during high-frequency DDC/CI communication.
   struct i2c_msg messages[1];
   struct i2c_rdwr_ioctl_data  msgset;
   memset(messages, 0, sizeof(messages));
   memset(&msgset, 0, sizeof(msgset));

   messages[0].addr  = slave_addr;
   messages[0].flags = I2C_M_RD;
   messages[0].len   = bytect;
   messages[0].buf   = readbuf;

   msgset.msgs  = messages;
   msgset.nmsgs = 1;

   if (IS_DBGTRC(debug, DDCA_TRC_NONE))
      dbgrpt_i2c_rdwr_ioctl_data(1, &msgset);

   do {
   RECORD_IO_EVENT(
      fd,
      IE_IOCTL_READ,
      ( rc = ioctl(fd, I2C_RDWR, &msgset))
     );
   } while (rc < 0 && errno == EINTR);

   int errsv = errno;
   if (rc < 0) {
      DBGTRC_NOPREFIX(debug, TRACE_GROUP,
            "Error in ioctl() read, rc=%d, errno=%s, device=%s",
                        rc, psc_desc(-errsv), filename_for_fd_t(fd));
      SYSLOG2(DDCA_SYSLOG_DEBUG, "(%s) Error in ioctl() read, rc=%d, errno=%s, device=%s",
            __func__, rc, psc_desc(-errsv), filename_for_fd_t(fd));
      if (IS_DBGTRC(debug, TRACE_GROUP)) {
         show_backtrace(0);
         dbgrpt_traced_callstack_call_table(0);
      }
      rc = -errsv;
   }
   else {
      if (rc != 1) {
         DBGTRC_NOPREFIX(debug, TRACE_GROUP,
               "Unexpected ioctl() read rc=%d, bytect =%d,  device=%s",
                           rc, bytect, filename_for_fd_t(fd));
         SYSLOG2(DDCA_SYSLOG_ERROR, "(%s) Unexpected ioctl() read rc = %d, bytect =%d, device=%s",
               __func__, rc, bytect, filename_for_fd_t(fd));
        //  show_backtrace(1);
      }
      rc = 0;
   }
   
   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc, "fh=%d, filename=%s, readbuf: %s",
         fd, filename_for_fd_t(fd), hexstring_t(readbuf, bytect));
   return rc;
}


/** Reads from I2C bus using ioctl(I2C_RDWR)
 *
 * @param  fd            Linux file descriptor
 * @param  slave_addr    slave address to read from
 * @param  read_bytewise if true, read single byte at a time
 * @param  bytect        number of bytes to read
 * @param  readbuf       read bytes into this buffer
 *
 * @retval 0    success
 * @retval <0   negative Linux errno value
 */
Status_Errno_DDC
i2c_ioctl_reader(
      int    fd,
      Byte   slave_addr,
      bool   read_bytewise,
      int    bytect,
      Byte * readbuf)
{
   bool debug = false;
   DBGTRC_STARTING(debug, TRACE_GROUP,
         "fd=%d, fn=%s, slave_addr=0x%02x, read_bytewise=%s, bytect=%d, readbuf=%p",
         fd, filename_for_fd_t(fd), slave_addr, SBOOL(read_bytewise), bytect, readbuf);
   int rc = 0;

   if (read_bytewise) {
      int ndx = 0;
      for (; ndx < bytect && rc == 0; ndx++) {
         rc = i2c_ioctl_reader1(fd, slave_addr, 1, readbuf+ndx);
      }
   }
   else {
      rc = i2c_ioctl_reader1(fd, slave_addr, bytect, readbuf);
   }

   DBGTRC_RET_DDCRC(debug, TRACE_GROUP, rc, "fh=%d, filename=%s, readbuf: %s",
         fd, filename_for_fd_t(fd), hexstring_t(readbuf, bytect));
   return rc;
}


void init_i2c_execute() {
   RTTI_ADD_FUNC(i2c_set_addr);
   RTTI_ADD_FUNC(i2c_set_addr0);
   RTTI_ADD_FUNC(i2c_ioctl_reader);
   RTTI_ADD_FUNC(i2c_ioctl_reader1);
   RTTI_ADD_FUNC(i2c_ioctl_writer);
   RTTI_ADD_FUNC(i2c_fileio_reader);
   RTTI_ADD_FUNC(i2c_fileio_writer);
}
