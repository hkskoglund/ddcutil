/** @file ddc_packets.c
 *
 * Functions for creating DDC packets and interpreting DDC response packets.
 */

// Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config.h"

/** \cond */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util/report_util.h"
#include "util/string_util.h"
#include "util/utilrpt.h"
/** \endcond */

#include "base/core.h"
#include "base/ddc_errno.h"
#include "base/execution_stats.h"
#include "base/rtti.h"

#include "base/ddc_packets.h"


//
// Trace control
//

static const DDCA_Trace_Group TRACE_GROUP = DDCA_TRC_DDCIO;


//
// Utilities
//

/* Tests if a byte is equal to the preceding byte
 *
 * Arguments:   pb   pointer to byte (test this byte and *(pb-1)
 *
 * Returns:
 *    true/false
 */
bool is_double_byte(Byte * pb) {
   Byte * pb0 = pb-1;
   bool result = (*pb == *pb0);
   return result;
}


//
// Checksums
//

/** Calculates the checksum of a DDC message.
 *  \param  bytes   pointer to bytes of message
 *  \param  len     length of message
 *  \param  altmode if true, use 0x50 as the value of bytes[0],
 *                  which is the destination address
 */
Byte ddc_checksum(Byte * bytes, int len, bool altmode) {
   assert(len >= 1);

   Byte checksum = bytes[0];
   if (altmode)
      checksum = 0x50;
   for (int ndx = 1; ndx < len; ndx++) {
      checksum ^= bytes[ndx];
   }
   return checksum;
}


#ifdef TESTCASES
void test_one_checksum(Byte * bytes, int len, bool altmode, Byte expected, char * spec_section) {
   unsigned char actual = ddc_checksum(bytes, len, altmode);
   char * hs =   hexstring(bytes, len);
   printf( "bytes=%s, altmode=%d, expected=0x%02x, actual=0x%02x, spec section=%s\n",
      hs,
      altmode,
      expected, actual, spec_section
     );
   free(hs);
}


void test_checksum(void) {
   puts("\ntest_checksum\n");
   Byte bytes[] = {0x6e, 0x51, 0x82, 0xf5, 0x01};
   test_one_checksum( bytes,                                   5, false, 0x49, "6.2" );
   test_one_checksum( (Byte[]) {0x6e, 0x51, 0x81, 0xb1},       4, false, 0x0f, "6.3" );
   test_one_checksum( (Byte[]) {0x6f, 0x6e, 0x82, 0xa1, 0x00}, 5, true,  0x1d, "6.3" );
   test_one_checksum( (Byte[]) {0x6f, 0x6e, 0x80},             3, true,  0xbe, "6.4" );
   test_one_checksum( (Byte[]) {0xf0, 0xf1, 0x81, 0xb1},       4, false, 0x31, "7.4" );
   test_one_checksum( (Byte[]) {0x6e, 0xf1, 0x81, 0xb1},       4, false, 0xaf, "7.4" );
   test_one_checksum( (Byte[]) {0xf1, 0xf0, 0x82, 0xa1, 0x00}, 5, true,  0x83, "7.4");
   test_one_checksum( (Byte[]) {0x6f, 0xf0, 0x82, 0xa1, 0x00}, 5, true,  0x83, "7.4");
}
#endif


//
//  Packet general functions 
//

/** Returns a pointer to the raw bytes of a #DDC_Packet.
 *  \param  pointer to packet
 *  \return pointer to raw bytes of the packet
 */
Byte * get_packet_start(DDC_Packet * packet) {
   Byte * result = NULL;
   if (packet)
      result = packet->raw_bytes->bytes;
   return result;
}


/** Returns the total length of the raw bytes of a #DDC_Packet
 *  \param  pointer to packet
 *  \param  packet length
 */
int get_packet_len(DDC_Packet * packet) {
   return (packet) ? packet->raw_bytes->len : 0;
}


/** Returns the length of the data portion of a #DDC_Packet
 *  \param  pointer to packet
 *  \return length of data portion
 */
int get_data_len(DDC_Packet * packet) {
   return (packet) ? packet->raw_bytes->len - 4 : 0;
}


/** Returns the start of the data portion of a #DDC_Packet
 *  \param  pointer to packet
 *  \return pointer to the data portion
 */
Byte * get_data_start(DDC_Packet * packet) {
   return (packet) ? packet->raw_bytes->bytes+3 : NULL;
}

/** Checks if a packet contains a DDC Null Message.
 *  A null message has 0 length.
 *  \param  pointer to packet
 *  \return true if the packet contains a DDC Null Message, false if not
 *
 *  Per the DDC/CI spec, Section 6.4 Definition and use of the "Null Message":
 *
 *  The NULL message is used in the following cases:
 *  - To detect that the display is DDC/CI capable (by reading it at the 0x6F slave address)
 *  - To tell the host that the display does not have any answer to give the host
 *    (not ready or not expected)
 *  - The "Enable Application Report" has not been sent before using Application Messages
 *
 *  From various NEC monitor manuals:
 *
 *  The NULL messages returned from the monitor is used in the following cases:
 *  - To tell the host that the display does not have any answer to give the host
 *    (not ready or not expected)
 *  - Following operations need a certain time for to (sic) execute, so the monitor
 *    will return this message when another message is received during execution.
 *    - Power ON, Power OFF, Auto Setup, Input, PIP Input, Auto Setup and Factory reset.
 */
static bool isNullPacket(DDC_Packet * packet) {
   return  (get_data_len(packet) == 0);
}


/** Frees a #DDC_Packet
 *
 *  \param packet pointer to packet to free
 */
void free_ddc_packet(DDC_Packet * packet) {
   if (packet) {
      if (packet->parsed.raw_parsed) {
         free(packet->parsed.raw_parsed);
      }

      buffer_free(packet->raw_bytes, "free DDC packet");

      free(packet);
   }
}


/** Base function for creating any DDC packet
 *
 *  \param  max_size  size of buffer allocated for packet bytes
 *  \param  tag       debug string (may be NULL)
 *  \return pointer to newly allocated #DDC_Packet
 */
static DDC_Packet *
create_empty_ddc_packet(int max_size, const char * tag) {
   DDC_Packet * packet = malloc(sizeof(DDC_Packet));
   if (!packet) {
      return NULL;
   }
   packet->raw_bytes = buffer_new(max_size, "empty DDC packet");
   if (tag) {
      strncpy(packet->tag, tag, sizeof(packet->tag));  // no need to check if packet->tag truncated
      packet->tag[sizeof(packet->tag)-1] = '\0';
   }
   else
      packet->tag[0] = '\0';
   packet->type = DDC_PACKET_TYPE_NONE;
   packet->parsed.raw_parsed = NULL;

   return packet;
}


//
// Request Packets
//

/** Creates a generic DDC request packet
 *
 *  \param  data_bytes   data bytes of packet
 *  \param  data_bytect  number of data bytes
 *  \param  tag          debug string (may be NULL)
 *  \return  pointer to created packet
 */
static DDC_Packet *
create_ddc_base_request_packet(
      Byte         source_addr,
      Byte *       data_bytes,
      int          data_bytect,
      const char*  tag)
{
   assert( data_bytect <= 32 );

   DDC_Packet * packet = create_empty_ddc_packet(3+data_bytect+1, tag);
   if (!packet)
      return NULL;
      
   buffer_set_byte( packet->raw_bytes, 0, 0x6e);   // x37<<1 + 0   destination address, write
   buffer_set_byte( packet->raw_bytes, 1, source_addr);   // x28<<1 + 1   source address
   buffer_set_byte( packet->raw_bytes, 2, data_bytect | 0x80);
   buffer_set_bytes(packet->raw_bytes, 3, data_bytes, data_bytect);
   int packet_size_wo_checksum = 3 + data_bytect;
   Byte checksum = ddc_checksum(packet->raw_bytes->bytes, packet_size_wo_checksum, false);
   buffer_set_byte(packet->raw_bytes, packet_size_wo_checksum, checksum);
   buffer_set_length(packet->raw_bytes, 3 + data_bytect + 1);
   if (data_bytect > 0)
      packet->type = data_bytes[0];
   else
      packet->type = 0x00;

   return packet;
}


/** Creates a DDC VCP table read request packet
 *
 *  \param  request_type     DDC_PACKET_TYPE_CAPABILITIES_REQUEST or
 *                           DDC_PACKET_TYPE_TABLE_READ_REQUEST
 *  \param  request_subtype  VCP code if reading table type feature, ignored for capabilities
 *  \param  offset           offset value
 *  \param  tag              debug string (may be null)
 *  \return pointer to created capabilities request packet
 */
DDC_Packet *
create_ddc_multi_part_read_request_packet(
      Byte         request_type,
      Byte         request_subtype,
      int          offset,
      const char*  tag)
{
   assert (request_type == DDC_PACKET_TYPE_CAPABILITIES_REQUEST ||
           request_type == DDC_PACKET_TYPE_TABLE_READ_REQUEST );

   DDC_Packet * packet_ptr = NULL;
   Byte ofs_hi_byte = (offset >> 8) & 0xff;
   Byte ofs_lo_byte = offset & 0xff;

   if (request_type == DDC_PACKET_TYPE_CAPABILITIES_REQUEST) {
      Byte data_bytes[] = { DDC_PACKET_TYPE_CAPABILITIES_REQUEST ,
                              ofs_hi_byte,
                              ofs_lo_byte
                            };
        packet_ptr = create_ddc_base_request_packet(0x51, data_bytes, 3, tag);
   }
   else {
      Byte data_bytes[] = { DDC_PACKET_TYPE_TABLE_READ_REQUEST,
                            request_subtype,    // VCP code
                            ofs_hi_byte,
                            ofs_lo_byte
                          };
      packet_ptr = create_ddc_base_request_packet(0x51, data_bytes, 4, tag);
   }

   return packet_ptr;
}


/** Updates the offset in a multi part read request packet
 *
 *  \param  packet  address of packet
 *  \offset offset  new offset value
 */
void
update_ddc_multi_part_read_request_packet_offset(
      DDC_Packet * packet,
      int          new_offset)
{
   assert (packet->type == DDC_PACKET_TYPE_CAPABILITIES_REQUEST ||
           packet->type == DDC_PACKET_TYPE_TABLE_READ_REQUEST );

   // update offset
   Byte ofs_hi_byte = (new_offset >> 8) & 0xff;
   Byte ofs_lo_byte = new_offset & 0xff;

   Byte * data_bytes = get_data_start(packet);
   if (packet->type == DDC_PACKET_TYPE_CAPABILITIES_REQUEST) {
      data_bytes[1] = ofs_hi_byte;
      data_bytes[2] = ofs_lo_byte;
   }
   else {
      data_bytes[2] = ofs_hi_byte;
      data_bytes[3] = ofs_lo_byte;
   }

   // update checksum
   Byte * bytes = get_packet_start(packet);
   int packet_size_wo_checksum = get_packet_len(packet)-1;
   bytes[packet_size_wo_checksum] = ddc_checksum(bytes, packet_size_wo_checksum, false);
}


/** Creates a DDC VCP table write request packet
 *
 *  \param  request_type     always DDC_PACKET_TYPE_WRITE_REQUEST
 *  \param  request_subtype  VCP code
 *  \param  offset           offset value
 *  \param  bytes_to_write   pointer to bytes to write
 *  \param  bytect           number of bytes to write
 *  \param  tag              debug string
 *  \return pointer to newly created created multi-part-write request packet
 */
DDC_Packet *
create_ddc_multi_part_write_request_packet(
                Byte   request_type,     // always DDC_PACKET_TYPE_WRITE_REQUEST
                Byte   request_subtype,  // VCP code
                int    offset,
                Byte * bytes_to_write,
                int    bytect,
                const char * tag)
{
   (void) request_type;  // unused, always DDC_PACKET_TYPE_WRITE_REQUEST
   assert (request_type ==  DDC_PACKET_TYPE_TABLE_WRITE_REQUEST );
   assert (bytect + 4 <= 35);    // is this the right limit?, spec unclear

   DDC_Packet * packet_ptr = NULL;
   Byte ofs_hi_byte = (offset >> 8) & 0xff;
   Byte ofs_lo_byte = offset & 0xff;
   Byte data_bytes[40] = { DDC_PACKET_TYPE_TABLE_WRITE_REQUEST,
                           request_subtype,    // VCP code
                           ofs_hi_byte,
                           ofs_lo_byte
                         };
   memcpy(data_bytes+4, bytes_to_write, bytect);
   packet_ptr = create_ddc_base_request_packet(0x51, data_bytes, 4+bytect, tag);

   return packet_ptr;
}


Byte alt_source_addr = 0x00;


/** Creates a Get VCP request packet
 *
 *  \param  vcp_code  VCP feature code
 *  \param  tag       debug string
 *  \return pointer to created DDC packet
 */
DDC_Packet *
create_ddc_getvcp_request_packet(Byte vcp_code, const char * tag)
{
   Byte cmd_code = DDC_PACKET_TYPE_QUERY_VCP_REQUEST;   // 0x01
   Byte data_bytes[] = { cmd_code,
                         vcp_code  // VCP opcode
                       };
   DDC_Packet * pkt = create_ddc_base_request_packet(0x51, data_bytes, 2, tag);

   return pkt;
}


/** Creates a Set VCP request packet
 *
 *  \param   vcp_code  VCP feature code
 *  \param   int       new value
 *  \param   tag       debug string
 *  \return  pointer to created DDC packet
 */
DDC_Packet *
create_ddc_setvcp_request_packet(Byte vcp_code, int new_value, const char * tag)
{
   Byte cmd_code = DDC_PACKET_TYPE_SET_VCP_REQUEST;   // 0x03
   Byte source_addr = 0x51;
   if (alt_source_addr)
     source_addr = alt_source_addr;
   Byte data_bytes[] = { cmd_code,
                         vcp_code,  // VCP opcode
                         (new_value >> 8) & 0xff,
                         new_value & 0xff
                       };
   DDC_Packet * pkt = create_ddc_base_request_packet(source_addr, data_bytes, 4, tag);

   return pkt;
}


/** Creates a request packet for Save Settings command.
 *
 *  \param  tag   debug string
 *  \return pointer to created DDC packet
 */
DDC_Packet *
create_ddc_save_settings_request_packet(const char * tag)
{
   Byte data_bytes[] = { DDC_PACKET_TYPE_SAVE_CURRENT_SETTINGS   // 0x0C
                       };
   DDC_Packet * pkt = create_ddc_base_request_packet(0x51, data_bytes, 1, tag);

   return pkt;
}


//
// Response Packets
//

/** Performs tasks common to creating any DDC response packet.
 *  Checks for malformed packet, but not packet contents.
 *
 *  \param i2c_response_bytes          pointer to raw packet bytes
 *  \param response_bytes_buffer_size  size of buffer pointed to by **i2c_response_bytes**,
 *                                     (used for debug hex dump)
 *  \param tag                         debug string (may be NULL)
 *  \param packet_ptr_loc              where to return pointer to newly allocated #DDC_Packet
 *
 *  \retval 0
 *  \retval DDCRC_DDC_DATA
 *
 *  The pointer returned at packet_ptr_loc is non-null iff the status code is 0.
 */
Status_DDC
create_ddc_base_response_packet(
   Byte *        i2c_response_bytes,
   int           response_bytes_buffer_size,
   const char *  tag,
   DDC_Packet ** packet_ptr_loc)
{
   bool debug = false;

   int result = DDCRC_OK;
   DDC_Packet * packet = NULL;
   if (i2c_response_bytes[0] != 0x6e ) {
      DDCMSG(debug, "Unexpected source address 0x%02x, should be 0x6e", i2c_response_bytes[0]);
      result = DDCRC_DDC_DATA;
   }
   else {
      int data_ct = i2c_response_bytes[1] & 0x7f;
      if (data_ct > MAX_DDC_DATA_SIZE) {
         if ( is_double_byte(&i2c_response_bytes[1])) {
            result = DDCRC_DDC_DATA;
            DDCMSG(debug, "Double byte in packet.");
         }
         else {
            result = DDCRC_DDC_DATA;
            DDCMSG(debug,"Invalid data length in packet: %d exceeds MAX_DDC_DATA_SIZE", data_ct);
         }
      }
      else {
         packet = create_empty_ddc_packet(3 + data_ct + 1, tag);
         if (!packet)
           return DDCRC_OUT_OF_MEMORY;
         if (data_ct > 0)
            packet->type = i2c_response_bytes[2];
         Byte * packet_bytes = packet->raw_bytes->bytes;
         buffer_set_byte(  packet->raw_bytes, 0, 0x6f);     // implicit, would be 0x50 on access bus
         buffer_set_byte(  packet->raw_bytes, 1, 0x6e);     // i2c_response_bytes[0]
         buffer_set_bytes( packet->raw_bytes, 2, i2c_response_bytes+1, 1 + data_ct + 1);
         buffer_set_length(packet->raw_bytes, 3 + data_ct + 1);
         Byte calculated_checksum = ddc_checksum(packet_bytes, 3 + data_ct, true);
         Byte actual_checksum = packet_bytes[3+data_ct];

         if (calculated_checksum != actual_checksum) {
            DDCMSG(debug, "RX checksum error: actual=0x%02x, expected=0x%02x",
                             actual_checksum, calculated_checksum);
            result = DDCRC_DDC_DATA;
            free_ddc_packet(packet);
         }
      }
   }

   if (result != DDCRC_OK) {
      DDCMSG(debug, "i2c_response_bytes: %s",
                       hexstring_t(i2c_response_bytes, response_bytes_buffer_size));
   }

   if (result == DDCRC_OK)
      *packet_ptr_loc = packet;
   else
      *packet_ptr_loc = NULL;

   ASSERT_IFF(result==DDCRC_OK, *packet_ptr_loc);
   return result;
}


/** Creates a DDC response packet, checking for expected type and DDC Null Response
 *
 *  \param i2c_response_bytes          pointer to raw packet bytes
 *  \param response_bytes_buffer_size  size of buffer pointed to by **i2c_response_bytes**
 *  \param expected_type               expected packet type
 *  \param tag                         debug string (may be NULL)
 *  \param packet_ptr_addr             where to return pointer to newly allocated #DDC_Packet
 *
 *  \return 0 for success\n
 *          as from create_ddc_base_response_packet, indicating malformed response
 *  \retval DDCRC_NULL_RESPONSE
 *  \retval DDCRC_DDC_DATA
 *
 *  The pointer returned at packet_ptr_addr is non-null iff the status code is 0.
 */
static Status_DDC
create_ddc_response_packet(
       Byte *          i2c_response_bytes,
       int             response_bytes_buffer_size,
       DDC_Packet_Type expected_type,
       const char *    tag,
       DDC_Packet **   packet_ptr_loc)
{
   bool debug = false;
   Byte recovered_bytes[1 + 1 + MAX_DDC_DATA_SIZE + 1];
   bool using_recovered_bytes = false;

   // Some I2C adapters occasionally return one or more leading 0x00 bytes
   // before the actual DDC reply start byte (0x6e).
   if (response_bytes_buffer_size > 1 && i2c_response_bytes[0] == 0x00) {
      int leading_zero_ct = 0;
      while (leading_zero_ct < response_bytes_buffer_size &&
             i2c_response_bytes[leading_zero_ct] == 0x00) {
         leading_zero_ct++;
      }
      if (leading_zero_ct > 0 &&
          leading_zero_ct < response_bytes_buffer_size &&
          i2c_response_bytes[leading_zero_ct] == 0x6e) {
         DDCMSG(debug,
                "Quirk: response packet has %d leading 0x00 byte(s)",
                leading_zero_ct);
         i2c_response_bytes += leading_zero_ct;
         response_bytes_buffer_size -= leading_zero_ct;
      }
   }

   if (response_bytes_buffer_size > 2 && i2c_response_bytes[0] == 0x6e
                                      && i2c_response_bytes[1] == 0x6e) {
      DDCMSG(debug, "Quirk: response packet starts with double 0x6e");
      i2c_response_bytes++;
      response_bytes_buffer_size--;
   }

   /*
    * Some displays/adapters occasionally return leading 0x00 bytes and then
    * a packet that starts at the length byte (source byte 0x6e missing).
    * Recover only when a candidate validates by length and checksum.
    */
   if (response_bytes_buffer_size > 2 && i2c_response_bytes[0] != 0x6e) {
      for (int ndx = 1; ndx < response_bytes_buffer_size - 2; ndx++) {
         if ((i2c_response_bytes[ndx] & 0x80) == 0) {
            continue;
         }

         int data_ct = i2c_response_bytes[ndx] & 0x7f;
         if (data_ct > MAX_DDC_DATA_SIZE) {
            continue;
         }

         int packet_wo_source_ct = 1 + data_ct + 1;
         if (ndx + packet_wo_source_ct > response_bytes_buffer_size) {
            continue;
         }

         Byte calculated_checksum = 0x50 ^ 0x6e;
         for (int i = 0; i < 1 + data_ct; i++) {
            calculated_checksum ^= i2c_response_bytes[ndx + i];
         }
         Byte actual_checksum = i2c_response_bytes[ndx + 1 + data_ct];
         if (calculated_checksum != actual_checksum) {
            continue;
         }

         recovered_bytes[0] = 0x6e;
         memcpy(recovered_bytes + 1,
                i2c_response_bytes + ndx,
                packet_wo_source_ct);
         i2c_response_bytes = recovered_bytes;
         response_bytes_buffer_size = 1 + packet_wo_source_ct;
         using_recovered_bytes = true;
         DDCMSG(debug,
                "Quirk: recovered response missing source byte at offset %d",
                ndx);
         break;
      }
   }

   if (using_recovered_bytes) {
      DDCMSG(debug,
             "Recovered response bytes: %s",
             hexstring_t(i2c_response_bytes, response_bytes_buffer_size));
   }

   Status_DDC result = create_ddc_base_response_packet(
                          i2c_response_bytes,
                          response_bytes_buffer_size,
                          tag,
                          packet_ptr_loc);
   if (result == 0) {
      if (isNullPacket(*packet_ptr_loc)) {
         result = DDCRC_NULL_RESPONSE;
      }
      else if ( get_data_start(*packet_ptr_loc)[0] != expected_type) {
         result = DDCRC_DDC_DATA;
      }
   }

   if (result != DDCRC_OK && *packet_ptr_loc) {
      free_ddc_packet(*packet_ptr_loc);
      *packet_ptr_loc = NULL;
   }

   if (result < 0) {
      log_status_code(result, __func__);
   }

   ASSERT_IFF( result==DDCRC_OK, *packet_ptr_loc);
   return result;
}


//
// Packet data parsers
//

// Capabilities and table response data

/** Interprets the bytes of a multi part read response.
 *
 *  \param   response_type
 *  \param   data_bytes
 *  \param   bytect
 *  \param   aux_data       pointer to #Interpreted_Multi_Part_Read_Fragment to fill in
 *  \retval  0 success
 *  \retval  DDCRC_DDC_DATA
 */
static Status_DDC
interpret_multi_part_read_response(
       DDC_Packet_Type  response_type,
       Byte*            data_bytes,
       int              bytect,
       Interpreted_Multi_Part_Read_Fragment*
                        aux_data)
{
   bool debug = false;
   int result = DDCRC_OK;

   if (bytect < 3 || bytect > 35) {
      DDCMSG(debug, "Invalid response data length: %d", bytect);
      result = COUNT_STATUS_CODE(DDCRC_DDC_DATA);
   }
   else {
      assert( data_bytes[0] == response_type);
      Byte   offset_hi_byte = data_bytes[1];
      Byte   offset_lo_byte = data_bytes[2];
      int    read_data_length = bytect-3;
      Byte * read_data_start = data_bytes+3;

      aux_data->fragment_type = response_type;
      aux_data->fragment_offset = offset_hi_byte << 8 | offset_lo_byte;
      aux_data->fragment_length = read_data_length;
      assert(read_data_length <= MAX_DDC_MULTI_PART_FRAGMENT_SIZE);
      memcpy(aux_data->bytes, read_data_start, read_data_length);
   }
   return result;
}


void
dbgrpt_interpreted_multi_read_fragment(
      Interpreted_Multi_Part_Read_Fragment * interpreted,
      int depth)
{
   int d1 = depth+1;
   rpt_vstring(depth, "Multi-read response contents:");
   rpt_vstring(d1,    "fragment type:   0x%02x", interpreted->fragment_type);
   rpt_vstring(d1,    "offset:          %d",     interpreted->fragment_offset);
   rpt_vstring(d1,    "fragment length: %d",     interpreted->fragment_length);
   rpt_vstring(d1,    "data addr:       %p",     interpreted->bytes);
   if (interpreted->fragment_type == DDC_PACKET_TYPE_CAPABILITIES_RESPONSE)
   rpt_vstring(d1,    "text:            |%.*s|", interpreted->fragment_length, interpreted->bytes);
   else {
      char * hs = hexstring(interpreted->bytes,  interpreted->fragment_length);
      rpt_vstring(d1, "data:            0x%s", hs);
      free(hs);
   }
}


//  VCP feature response data 

typedef struct {
              Byte  feature_reply_op_code;    // always 0x02
              Byte  result_code;              // 0x00=no error, 0x01=Unsupported op code
              Byte  vcp_opcode;               // VCP opcode from feature request message
              Byte  vcp_typecode;             // 0x00=set parameter, 0x01=momentary
              Byte  mh;
              Byte  ml;
              Byte  sh;
              Byte  sl;
      } Vcp_Response;


/** Interprets the standard 8 byte VCP feature response.
 *
 * The response is checked for validity, and a
 * Interpreted_Nontable_Vcp_Response struct is filled in.
 *
 * \param  vcp_data_bytes      pointer to data bytes
 * \param  bytect              number of bytes in response, must be 8
 * \param  requested_vcp_code  must be in the vcp_code field of he response bytes
 * \param  parsed_response     pointer to #Parsed_Nontable_Vcp_Response struct to be filled in
 *
 * \retval 0    success
 * \retval DDCRC_DDC_DATA
 *
 * \remark
 * It is not an error if the supported_opcode byte is set false in an
 * otherwise well constructed response.
 */
static Status_DDC
interpret_vcp_feature_response_std(
       Byte*                         vcp_data_bytes,
       int                           bytect,
       Byte                          requested_vcp_code,
       Parsed_Nontable_Vcp_Response* parsed_response)   // to be filled in
{
   bool debug = false;

   int result = DDCRC_OK;
   memset(parsed_response, 0, sizeof(Parsed_Nontable_Vcp_Response));

   if (bytect != 8) {
      DDCMSG(debug, "Invalid response data length: %d, should be 8, response data bytes: %s",
                       bytect, hexstring3_t(vcp_data_bytes, bytect, " ", 4, false));
      result = COUNT_STATUS_CODE(DDCRC_DDC_DATA);
   }
   else {
      Vcp_Response * vcpresp = (Vcp_Response *) vcp_data_bytes;
      assert( sizeof(*vcpresp) == 8);
      assert(vcpresp->result_code == vcp_data_bytes[1]);  // validate the overlay
      parsed_response->vcp_code = vcpresp->vcp_opcode;

      if (vcpresp->vcp_opcode != requested_vcp_code){
         DDCMSG(debug, "Unexpected VCP opcode 0x%02x, should be 0x%02x, response data bytes: %s",
                          vcpresp->vcp_opcode, requested_vcp_code,
                          hexstring3_t(vcp_data_bytes, bytect, " ", 4, false));
         result = COUNT_STATUS_CODE(DDCRC_DDC_DATA);
      }

      else if (vcpresp->result_code != 0) {
         if (vcpresp->result_code == 0x01) {
            parsed_response->valid_response = true;
         }
         else {
            DDCMSG(debug, "Unexpected result code: 0x%02x, response_data_bytes: %s",
                             vcpresp->result_code,
                             hexstring3_t(vcp_data_bytes, bytect, " ", 4, false));
            result = COUNT_STATUS_CODE(DDCRC_DDC_DATA);
         }
      }

      else {
         parsed_response->valid_response   = true;
         parsed_response->supported_opcode = true;
         parsed_response->mh = vcpresp->mh;
         parsed_response->ml = vcpresp->ml;
         parsed_response->sh = vcpresp->sh;
         parsed_response->sl = vcpresp->sl;
      }
   }

   return result;
}


void
dbgrpt_interpreted_nontable_vcp_response(
        Parsed_Nontable_Vcp_Response * interpreted, int depth)
{
   rpt_vstring(depth,"VCP code:         0x%02x", interpreted->vcp_code);
   rpt_vstring(depth,"valid_response:   %d",     interpreted->valid_response);
   rpt_vstring(depth,"supported_opcode: %d",     interpreted->supported_opcode);
   rpt_vstring(depth,"max_value:        %d",     RESPONSE_MAX_VALUE(interpreted));
   rpt_vstring(depth,"cur_value:        %d",     RESPONSE_CUR_VALUE(interpreted));
   rpt_vstring(depth,"mh:               0x%02x", interpreted->mh);
   rpt_vstring(depth,"ml:               0x%02x", interpreted->ml);
   rpt_vstring(depth,"sh:               0x%02x", interpreted->sh);
   rpt_vstring(depth,"sl:               0x%02x", interpreted->sl);
}


void
dbgrpt_parsed_vcp_response(Parsed_Vcp_Response * response, int depth)
{
   rpt_vstring(depth, "Parsed_Vcp_Response at %p:", response);

   rpt_vstring(depth, "response_type:   %d",   response->response_type);
   if (response->response_type == DDCA_NON_TABLE_VCP_VALUE) {
      rpt_vstring(depth, "non_table_response at %p:", response->non_table_response);
      dbgrpt_interpreted_nontable_vcp_response(response->non_table_response, depth+1);
   }
   else {
      rpt_vstring(depth, "table_response at %p", response->table_response);
   }
}


//
// Response packets 
//

/** Creates a #DDC_Packet from a raw DDC response.
 *
 *  \param i2c_response_bytes          pointer to raw packet bytes
 *  \param response_bytes_buffer_size  size of buffer pointed to by **i2c_response_bytes**
 *  \param expected_type               expected packet type
 *  \param expected_subtype            depends on expected_type
 *  \param tag                         debug string (may be NULL)
 *  \param packet_ptr_loc              where to return pointer to newly allocated #DDC_Packet
 *
 *  \retval 0
 *  \return as from #create_ddc_response_packet()
 *  \retval DDCRC_INVALID_DATA may be set by function that fills in aux_data struct
 *
 *  The pointer returned at packet_ptr_addr is non-null iff the status code is 0.
 *
 *  The contents of **expected_subtype** depends on the value of **expected_type**.
 *  For DDC_PACKET_TYPE_QUERY_VCP_RESPONSE it is the VCP feature code.
 */
Status_DDC
create_ddc_typed_response_packet(
      Byte*           i2c_response_bytes,
      int             response_bytes_buffer_size,
      DDC_Packet_Type expected_type,
      Byte            expected_subtype,
      const char*     tag,
      DDC_Packet**    packet_ptr_loc)
{
   assert(i2c_response_bytes);

   *packet_ptr_loc = NULL;
   Status_DDC rc = create_ddc_response_packet(
               i2c_response_bytes,
               response_bytes_buffer_size,
               expected_type,
               tag,
               packet_ptr_loc);
   if (rc == 0) {
      DDC_Packet * packet = *packet_ptr_loc;
      assert(packet);
      switch (expected_type) {

      case DDC_PACKET_TYPE_CAPABILITIES_RESPONSE:
      case DDC_PACKET_TYPE_TABLE_READ_RESPONSE:
         {
            Interpreted_Multi_Part_Read_Fragment * aux_data
                  = calloc(1, sizeof(Interpreted_Multi_Part_Read_Fragment));
            assert(packet);
            packet->parsed.multi_part_read_fragment = aux_data;
            rc = interpret_multi_part_read_response(
                   expected_type,
                   get_data_start(packet),
                   get_data_len(packet),
                   aux_data);
         }
         break;

      case DDC_PACKET_TYPE_QUERY_VCP_RESPONSE:
         {
            Parsed_Nontable_Vcp_Response * aux_data
                  = calloc(1, sizeof(Parsed_Nontable_Vcp_Response));
            assert(packet);
            packet->parsed.nontable_response = aux_data;
            rc = interpret_vcp_feature_response_std(
                    get_data_start(packet),
                    get_data_len(packet),
                    expected_subtype,
                    aux_data);
         }
         break;

      default:
         rc = DDCRC_INTERNAL_ERROR;
         SYSLOG2(DDCA_SYSLOG_ERROR, "Unhandled case in %s. expected_type=%d", __func__, expected_type);
         break;
      }
   }

   if (rc != DDCRC_OK && *packet_ptr_loc) {
      free_ddc_packet(*packet_ptr_loc);
      *packet_ptr_loc = NULL;
   }

   ASSERT_IFF(rc == 0, *packet_ptr_loc);
   return rc;
}

//
// Operations on response packets
// 

// VCP Feature Code

/** Extracts the interpretation of a non-table VCP response from a #DDC_Packet.
 *
 * \param   packet     pointer to digested packet (not raw bytes)
 * \param   make_copy  if true, make a copy of the aux_data field,\n
 *                     if false, just return a pointer to it
 * \param   interpreted_loc  where to return pointer to #Parsed_Nontable_Vcp_Response
 * \retval  0                    success
 * \retval  DDCRC_DDC_DATA       not a VCP response packet
 *
 * The value pointed to by **interpreted_loc** is non-null iff the returned status code is 0.
 */
Status_DDC
get_interpreted_vcp_code(
       DDC_Packet *            packet,
       bool                    make_copy,
       Parsed_Nontable_Vcp_Response ** interpreted_loc)
{
   Status_DDC rc = DDCRC_OK;
   if (packet->type != DDC_PACKET_TYPE_QUERY_VCP_RESPONSE) {
      rc = COUNT_STATUS_CODE(DDCRC_DDC_DATA);
      *interpreted_loc = NULL;
   }
   else {
      if (make_copy) {
         Parsed_Nontable_Vcp_Response * copy = malloc(sizeof(Parsed_Nontable_Vcp_Response));
         if (copy != NULL) {
            memcpy(copy, packet->parsed.nontable_response, sizeof(Parsed_Nontable_Vcp_Response));
            *interpreted_loc = copy;
         }
         else {
            rc = DDCRC_OUT_OF_MEMORY;
            *interpreted_loc = NULL;
         }
      }
      else {
         *interpreted_loc = packet->parsed.nontable_response;
      }
   }
   ASSERT_IFF(rc == 0, *interpreted_loc);
   return rc;
}


/** Emits a debug report of a #DDC_Packet
 *  \param  packet  pointer to packet
 *  \param  depth   logical indentation depth
 */
void dbgrpt_packet(DDC_Packet * packet, int depth) {
   assert(packet);      // make clang analyzer happy
   int d0 = depth;
   rpt_vstring(depth, "DDC_Packet dump.  Addr: %p, Type: 0x%02x, Tag: |%s|, buf: %p, parsed: %p",
          packet, packet->type, packet->tag, packet->raw_bytes, packet->parsed.raw_parsed);
   dbgrpt_buffer(packet->raw_bytes, d0);
   if (packet->parsed.raw_parsed) {
      switch(packet->type) {
      case (DDC_PACKET_TYPE_CAPABILITIES_RESPONSE):
      case (DDC_PACKET_TYPE_TABLE_READ_RESPONSE):
         dbgrpt_interpreted_multi_read_fragment(packet->parsed.multi_part_read_fragment, d0);
         break;
      case (DDC_PACKET_TYPE_QUERY_VCP_RESPONSE):
         dbgrpt_interpreted_nontable_vcp_response(packet->parsed.nontable_response, d0);
         break;
      default:
         rpt_vstring(d0, "PROGRAM_LOGIC_ERROR: Unexpected packet type: -x%02x", packet->type);
      }
   }
}


void init_ddc_packets(void) {
   RTTI_ADD_FUNC(create_empty_ddc_packet);
   RTTI_ADD_FUNC(update_ddc_multi_part_read_request_packet_offset);
   RTTI_ADD_FUNC(create_ddc_base_request_packet);
   RTTI_ADD_FUNC(create_ddc_base_response_packet);
   RTTI_ADD_FUNC(create_ddc_response_packet);
   RTTI_ADD_FUNC(create_ddc_setvcp_request_packet);
   RTTI_ADD_FUNC(create_ddc_typed_response_packet);
   RTTI_ADD_FUNC(interpret_vcp_feature_response_std);
}
