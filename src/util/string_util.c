/** @file string_util.c
 *
 *  String utility functions
 */

// Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

/** \cond */
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <glib.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <syslog.h>
#include <unistd.h>
/** \endcond */

#include "glib_util.h"
#include "debug_util.h"  // temp

#include "string_util.h"


// Direct writes to stdout/stderr:
//    debug messages
//    stderr: hhs_to_byte() before terminating execution because of bad value


//
// General
//

#ifdef NOT_INLINE
/** Returns a character string representation of an integer as a boolean value.
 *
 * @param value value to represent
 * @return "true" or "false"
 */
char * sbool(int value) {
   return (value) ? "true" : "false";
}
#endif


//
// String functions (other than hex)
//

/** Compares 2 strings for equality, handling nulls
 *
 *  @param s1  first string
 *  @param s2  second string
 *  @return true if the strings match, false if not
 */
bool streq(const char * s1, const char * s2) {
   bool result = false;
   if ( (s1 == NULL && s2 == NULL) ||
        (s1 != NULL && s2 != NULL && (strcmp(s1, s2) == 0) )
      )
      result = true;
   return result;
}


/** Compares 2 strings for equality, ignoring case, and handling nulls
 *
 *  @param s1  first string
 *  @param s2  second string
 *  @return true if the strings match, false if not
 */
bool streqcase(const char * s1, const char * s2) {
   bool result = false;
   if ( (s1 == NULL && s2 == NULL) ||
        (s1 != NULL && s2 != NULL && (strcasecmp(s1, s2) == 0) )
      )
      result = true;
   return result;
}


/** Tests if one string is a valid abbreviation of another.
 *
 * @param  value     is this string an abbreviation?
 * @param  longname  unabbreviated value
 * @param  minchars  minimum number of characters that must match
 * @return true/false
 */
bool is_abbrev(const char * value, const char * longname, size_t  minchars) {
   bool result = false;
   if (value && longname) {
      size_t vlen = strlen(value);
      if ( vlen >= minchars &&
           vlen <= strlen(longname) &&
           memcmp(value, longname, vlen) == 0   // n. returns 0 if vlen == 0
         )
      {
         result = true;
      }
   }
   // printf("(%s) value=|%s|, longname=|%s| returning %d\n", __func__, value, longname, result);
   return result;
}


/** Tests if string starts with a string.
 *
 * @param  value_to_test  value to examine
 * @param  prefix         prefix to check for
 * @return true/false
 *
 * @remark Consider using lib function g_str_prefix() ?? instead
 *
 * @remark
 * Returns **false** if either **value_to_test** or **prefix** are null
 */
bool str_starts_with(const char * value_to_test, const char * prefix) {
   return value_to_test && prefix && is_abbrev(prefix, value_to_test, strlen(prefix));
}


/** Tests if string ends with a string.
 *
 * @param  value_to_test  value to examine
 * @param  suffix         substring to check for
 * @return true/false
 *
 * @remark Consider using lib function g_str_suffix() ?? instead
 */
bool str_ends_with(const char * value_to_test, const char * suffix) {
   bool debug = false;
   if (debug)
      printf("(%s) value_to_test=|%s|, end_part=|%s|\n", __func__, value_to_test, suffix);
   int value_len = strlen(value_to_test);
   int end_part_len = strlen(suffix);
   bool result = false;
   if (end_part_len <=value_len) {
      int startpos = value_len-end_part_len;
      result = streq(value_to_test+startpos, suffix);
   }
   if (debug)
      printf("(%s) returning: %d\n", __func__, result);
   return result;
}


/** Tests if a string contains a substring.
 *  @param value to test   string to examine
 *  @param segment         substring to look for
 *  @return starting position of substring, -1 if not found
 */
int str_contains(const char * value_to_test, const char * segment) {
   bool debug = false;
   if (debug)
      printf("(%s) value_to_test=|%s|, segment=|%s|\n", __func__, value_to_test, segment);
   int result = -1;
   if (value_to_test && segment) {
      int seglen = strlen(segment);
      int laststart = strlen(value_to_test) - seglen;
      for (int ndx = 0; ndx < laststart; ndx++) {
         if (str_starts_with(value_to_test+ndx, segment)) {
            result = ndx;
            break;
         }
      }
   }
   if (debug)
      printf("(%s) Returning: %d\n", __func__, result);
   return result;
}


/** Are all characters in the string printable?
 *
 * @param s   string to test
 * @return    true/false  (true if s==NULL)
 */
bool str_all_printable(const char * s) {
   bool result = true;
   if (s) {
      for (size_t ndx = 0; ndx < strlen(s); ndx++) {
         if (!isprint(s[ndx])) {
            result = false;
            break;
         }
      }
   }
   return result;
}


/** Compares a string to a null-terminated array of strings, using a specified
 *  comparison function.
 *
 *  @param s          string to test
 *  @param match_list null terminated array of strings to test against
 *  @param comp_func  comparison function
 *
 *  @retval >= 0 index of first entry in list for which the comparison function succeeds
 *  @retval -1   no match
 */
int matches_by_func(const char * s, const char ** match_list, String_Comp_Func comp_func) {
   int result = -1;
   int ndx = 0;
   for (ndx=0; match_list[ndx] != NULL; ndx++) {
      if ( (*comp_func)(s, match_list[ndx])) {
         result = ndx;
         break;
      }
   }
   return result;
}


/** Tests if a string exactly matches any string in a null-terminated
 *  array of strings.  (Null_Terminated_String_Array).
 *
 *  @param  s           string to test for
 *  @param  match_list  null terminated array of pointers to strings
 *
 *  @retval >= 0  index of matching array entry
 *  @retval -1    no match
 */
int exactly_matches_any(const char * s, const char ** match_list) {
   return matches_by_func(s, match_list, streq);
}


/** Finds the first entry in a null terminated array of strings
 *  that is the initial portion of a specified string.
 *
 *  @param  s     string to test against
 *  @param  match_list  array of prefix strings (null-terminated)
 *
 *  @retval >= 0 index of matching prefix
 *  @retval -1   not found
 */
int starts_with_any(const char * s, const char ** match_list) {
   return matches_by_func(s, match_list, str_starts_with);
}


/** Trims leading and trailing whitespace from a string and
 * returns the result in a buffer provided by the caller.
 * If the buffer is insufficiently large, the result string
 * is truncated.
 *
 * The result is always null terminated.
 *
 * @param  s      string to trim (not modified)
 * @param  buffer where to return result
 * @param  bufsz  buffer size
 *
 * @return pointer to truncated string (i.e. buffer)
 */
char * strtrim_r(const char * s, char * buffer, int bufsz) {
   bool debug = false;
   if (debug)
      printf("(%s) s=|%s|\n", __func__, s);
   int slen = strlen(s);
   int startpos = 0;
   int lastpos  = slen-1;   // n. -1 for 1 length string
   while ( startpos < slen && isspace(s[startpos]) )
      startpos++;
   if (startpos < slen) {
      while ( lastpos >= startpos && isspace(s[lastpos]))
         lastpos--;
   }
   int tlen = 1 + lastpos - startpos;
   if (debug)
      printf("(%s) startpos=%d, lastpos=%d, tlen=%d\n", __func__, startpos, lastpos, tlen);
   if (tlen > (bufsz-1))
      tlen = bufsz-1;
   memcpy(buffer, s+startpos, tlen);
   buffer[tlen] = '\0';
   if (debug)
      printf("(%s) returning |%s|\n", __func__, buffer);
   return buffer;
}


/** Returns a pointer to the first non-whitespace character in a string.
 *
 *  @param string to trim
 *  @return pointer to first non-whitespace character,
 *          to the ending \0 if all characters are whitespace
 */
char * ltrim_in_place(char * s) {
   char * p = s;
   while (*p && isspace(*p))
      p++;
   return p;
}


/** Trims trailing whitespace from a string.
 *
 * @param s string to trim
 * @return s
 *
 * @remark
 * Particularly useful for stripping trailing newlines.
 */
char * rtrim_in_place(char * s) {
   int len = strlen(s);
   while(len > 0 && isspace(s[len-1])) {
      len--;
      s[len] = '\0';
   }
   return s;
}


/** Trims leading and trailing whitespace from a string.
 *  Trailing whitespace characters are replaced by \0.
 *
 * @param s string to trim
 * @return pointer to first non-whitespcace character
 */
char * trim_in_place(char * s) {
   char * p = s;
   while (*p && isspace(*p))
      p++;
   int len = strlen(p);
   while (len > 0 && isspace(p[len-1]))
      s[--len] = '\0';
   return p;
}


/** Trims leading and trailing whitespace from a string and
 * returns the result in newly allocated memory.
 * It is the caller's responsibility to free this memory.
 * The result string is null terminated.
 *
 * @param  s      string to trim (not modified)
 * @return truncated string in newly allocated memory
 */
char * strtrim(const char * s) {
   int bufsz = strlen(s)+1;
   char * buffer = calloc(1,bufsz);
   strtrim_r(s, buffer, bufsz);
   return buffer;
}


/** Extracts a substring from a string
 *
 * @param s         string to process
 * @param startpos  starting position (0 based)
 * @param ct        number of characters; if ct + startpos is greater than
 *                  the string length, ct is reduced accordingly
 * @return extracted substring, in newly allocated memory
 */
char * substr(const char * s, size_t startpos, size_t ct) {
   size_t slen = strlen(s);
   if (startpos >= slen) {
      ct = 0;
   } else if (ct > slen - startpos) {
      ct = slen - startpos;
   }

   char * result = calloc(ct+1, sizeof(char));
   if (ct > 0)
      memcpy(result, s+startpos, ct);
   result[ct] = '\0';
   return result;
}


/** Returns the initial portion of a string
 *
 * @param s         string to process
 * @param ct        number of characters; if ct is greater than
 *                  the string length, ct is reduced accordingly
 * @return extracted substring, in newly allocated memory
 */
char * lsub(const char * s, size_t ct) {
   return substr(s, 0, ct);
}


/** Joins an array of strings into a single string, using a separator string.
 *
 * @param  pieces   array of strings
 * @param  ct0      number of strings, if < 0 the array is null terminated
 * @param  sepstr   separator string, if NULL then no separator string
 *
 * @return joined string (null terminated)
 *
 * The returned string has been malloc'd.  It is the responsibility of
 * the caller to free it.
 *
 * @remark
 * If ct < 0, i.e. pieces is null terminated, at most the first 9999 strings in
 * the pieces array are joined.
 */
char * strjoin( const char ** pieces, const int ct0, const char * sepstr) {
   // printf("(%s) ct0=%d, sepstr=|%s|\n", __func__, ct0, sepstr);
   int total_length = 0;
   int ndx;
   int seplen = (sepstr) ? strlen(sepstr) : 0;  // sepstr may be null

   int max_ct = (ct0 < 0) ? 9999 : ct0;
   for (ndx=0; ndx < max_ct && pieces[ndx]; ndx++) {
      total_length += strlen(pieces[ndx]);
      if (ndx > 0)
         total_length += seplen;
   }
   total_length += 1;   // for terminating null
   int ct = ndx;

   // printf("(%s) ct=%d, total_length=%d\n", __func__, ct, total_length);
   char * result = malloc(total_length);
   if (!result) {
      return NULL;
   }
   result[0] = '\0';
   char * end = result;
   for (ndx=0; ndx<ct; ndx++) {
      if (ndx > 0 && seplen > 0) {
         strcpy(end, sepstr);
         end += strlen(sepstr);
      }
      strcpy(end, pieces[ndx]);
      end += strlen(pieces[ndx]);
   }
   // printf("(%s) result=%p, end=%p\n", __func__, result, end);
   assert(end == result + total_length -1);
   return result;
}


// TO DO: generalize
char * int_array_to_string(uint16_t * start, int ct) {
   int bufsz = ct*10;
   char * buf = calloc(1, bufsz);
   int next = 0;
   for (int ctr =0; ctr < ct && next < bufsz; ctr++) {
      g_snprintf(buf+next, bufsz-next,"%s%d", (next > 0) ? ", " : "", *(start+ctr) );
      next = strlen(buf);
   }
   // DBGMSG("start=%p, ct=%d, returning %s", start, ct, buf);
   return buf;
}




#ifdef FUTURE
// YAGNI: String_Array

typedef struct {
   int  max_ct;
   int  cur_ct;
   char** s;
} String_Array;


String_Array* new_string_array(int size) {
   String_Array * result = calloc(1, sizeof(String_Array));
   result->max_ct = size;
   result->cur_ct = 0;
   result->s = calloc(sizeof(char*), size);
   return result;
}
#endif


/** Splits a string based on a list of delimiter characters.
 *
 *  @param  str_to_split     string to be split
 *  @param  delims           string of delimiter characters
 *  @return null terminated array of pieces
 *
 * Note: Each character in delims is used as an individual test.
 * The full string is NOT a delimiter string.
 *
 * If str_to_split is NULL, a null terminated array of 0 pieces is returned.
 * If delims is NULL (and str_to_split is not NULL), a null terminated array
 * containing 1 piece (containing the value of str_to_split) is returned.
 */
Null_Terminated_String_Array strsplit(const char * str_to_split, const char * delims) {
   bool debug = false;
   size_t max_pieces = (str_to_split) ? (strlen(str_to_split)+1) : 1;
   if (debug)
      printf("(%s) str_to_split=|%s|, delims=|%s|, max_pieces=%zu\n",
             __func__, str_to_split, delims, max_pieces);

   char** workstruct = calloc(max_pieces+1, sizeof(char *));
   if (!workstruct) {
      return NULL;
   }
   int piecect = 0;
   if (str_to_split) {
      char * str_to_split_dup = g_strdup(str_to_split);
      char * rest = str_to_split_dup;
      char * token;
      // originally token assignment was in while() clause, but valgrind
      // complaining about uninitialized variable, trying to figure out why
      token = strsep(&rest, delims);      // n. overwrites character found
      while (token) {
         if (debug)
            printf("(%s) token: |%s|\n", __func__, token);
         if (strlen(token) > 0)
            workstruct[piecect++] = g_strdup(token);
         token = strsep(&rest, delims);
      }
      free(str_to_split_dup);
   }
   if (debug)
      printf("(%s) piecect=%d\n", __func__, piecect);

   char ** result = calloc(piecect+1, sizeof(char *));
   // n. workstruct[piecect] == NULL because we used calloc()
   memcpy(result, workstruct, (piecect+1)*sizeof(char*) );

   if (debug) {
      int ndx = 0;
      char * curpiece = result[ndx];
      while (curpiece != NULL) {
         printf("(%s) curpiece=%p |%s|\n", __func__, curpiece, curpiece);
         ndx++;
         curpiece = result[ndx];
      }
   }

   free(workstruct);

   return result;
}


/** Splits a string into segments, each of which is no longer
 *  that a specified number of characters.  If delimiters are
 *  specified, then they are used to split the string into segments.
 *  Otherwise all segments, except possibly the last, are
 *  **max_piece_length** in length.
 *
 *  @param  str_to_split     string to be split
 *  @param  max_piece_length maximum length of each segment
 *  @param  delims           string of delimiter characters
 *  @return null terminated array of pieces
 *
 * @remark
 * Each character in **delims** is used as an individual test.
 * The full string is NOT a delimiter string.
 */
Null_Terminated_String_Array
strsplit_maxlength(
      const char *  str_to_split,
      uint16_t      max_piece_length,
      const char *  delims)
{
   bool debug = false;
   if (debug)
      printf("(%s) max_piece_length=%u, delims=|%s|, str_to_split=|%s|\n",
             __func__, max_piece_length, delims, str_to_split);

   GPtrArray * pieces = g_ptr_array_sized_new(20);
   char * str_to_split2 = g_strdup(str_to_split);   // work around constness
   char * start = str_to_split2;
   char * str_to_split2_end = str_to_split2 + strlen(str_to_split);
   if (debug)
      printf("(%s)x start=%p, str_to_split2_end=%p\n", __func__, (void*)start, (void*)str_to_split2_end);
   while (start < str_to_split2_end) {
      if (debug)
         printf("(%s) start=%p, str_to_split2_end=%p\n", __func__, (void*)start, (void*)str_to_split2_end);
      char * end = start + max_piece_length;
      if (end > str_to_split2_end)
         end = str_to_split2_end;
      // int cursize = end-start;
      // printf("(%s) end=%p, start=%p, cursize=%d, max_piece_length=%d\n",
      //        __func__, end, start, cursize, max_piece_length);
      if ( end < str_to_split2_end) {
         // printf("(%s) Need to split. \n", __func__);
         if (delims) {
            char * last = end-1;
            while(last >= start) {
               // printf("(%s) last = %p\n", __func__, last);
               if (strchr(delims, *last)) {
                  end = last+1;
                  break;
               }
               last--;
            }
         }
      }
      char * piece = strndup(start, end-start);
      g_ptr_array_add(pieces, piece);
      start = start + strlen(piece);
   }

   // for some reason, if g_ptr_array_to_ntsa() is called with duplicate=false and
   // g_ptr_array(pieces, false) is called, valgrind complains about memory leak
   Null_Terminated_String_Array result = g_ptr_array_to_ntsa(pieces, /*duplicate=*/ true);
   g_ptr_array_set_free_func(pieces, g_free);
   g_ptr_array_free(pieces, true);
   free(str_to_split2);
   if (debug)
      ntsa_show(result);
   return result;
}


/** Frees a null terminated array of strings.
 *
 *  @param string_array null terminated array of pointers to strings
 *  @param free_strings if set, each string in the array is freed as well
 *
 *  @remark
 *  g_strfreev(string_array) equivalent to ntsa_free(string_array, true)
 */
void ntsa_free(Null_Terminated_String_Array string_array, bool free_strings) {
   bool debug = false;
   if (debug)
      printf("(%s) Freeing NTSA %p, free_strings=%s\n", __func__, (void*) string_array, sbool(free_strings) );
   if (string_array) {
      if (free_strings) {
         int ndx = 0;
         while (string_array[ndx] != NULL) {
            if (debug)
               printf("(%s) Freeing string %d, %p->%s\n",
                      __func__, ndx, string_array[ndx], string_array[ndx]);
            free(string_array[ndx++]);
         }
      }
      if (debug)
         printf("(%s) Freeing string_array=%p\n", __func__, (void*) string_array);
      free(string_array);
   }
}


/** Returns the number of strings in a null terminated array of strings.
 *
 *  @param  string_array null terminated array of pointers to strings
 *  @return number of strings in the array
 *
 *  @remark
 *  Equivalent to g_strv_length()
 */
int ntsa_length(Null_Terminated_String_Array string_array) {
   assert(string_array);
   int ndx = 0;
   while (string_array[ndx] != NULL) {
      ndx++;
   }
   return ndx;
}


/** Creates a new #Null_Terminated_String_Array from 2 existing instances.
 *  The result contains all the strings of the first array, followed by all
 *  the strings of the second.
 *
 *  @param a1  first instance
 *  @param a2  second instance
 *  @param dup if true, the pointers in the output array point to newly
 *                      allocated strings
 *             if false, the pointers in the output array point to the
 *                      original strings.
 *
 *  @return newly allocated #Null_Terminated_String_Array
 */
Null_Terminated_String_Array ntsa_join(
      Null_Terminated_String_Array a1,
      Null_Terminated_String_Array a2,
      bool dup)
{
   assert(a1);
   assert(a2);
   int ct = ntsa_length(a1) + ntsa_length(a2);
   Null_Terminated_String_Array result = calloc((ct+1), sizeof(char *));
   if (!result) {
      return NULL;
   }
   char ** to = result;
   char ** from = a1;
   while (*from) {
      if (dup)
         *to = g_strdup(*from);
      else
         *to = *from;
      to++;
      from++;
   }
   from = a2;
   while (*from) {
      if (dup)
         *to = g_strdup(*from);
      else
         *to = *from;
      to++;
      from++;
   }
   return result;
}



/** Creates copy of a #Null_Terminated_String_Array.
 *
 *  The pointers in the new array point to newly allocated copies of the
 *  original array.
 *
 *  @param a1  instance to copy
 *  @param dup if true, copy the strings as well as pointer array
 *  @return newly allocated #Null_Terminated_String_Array
 */
Null_Terminated_String_Array ntsa_copy(Null_Terminated_String_Array a1, bool dup)
{
   assert(a1);
   int ct = ntsa_length(a1);
   Null_Terminated_String_Array result = calloc((ct+1), sizeof(char *));
   if (!result) {
      return NULL;
   }
   char ** to = result;
   char ** from = a1;
   while (*from) {
      if (dup)
         *to = g_strdup(*from);
      else
         *to = *from;
      to++;
      from++;
   }
   return result;
}


Null_Terminated_String_Array  ntsa_prepend(
      char *                       value,
      Null_Terminated_String_Array old_array,
      bool                         dup)
{
   int old_ct = ntsa_length(old_array);
   int new_ct = old_ct + 1;
   Null_Terminated_String_Array new_array = calloc((new_ct+1), sizeof(char *));
   if (!new_array) {
      return NULL;
   }
   char ** to = new_array;
   *to++ = (dup) ? g_strdup(value) : value;
   char ** from = old_array;
   while (*from) {
      *to++ = (dup) ? g_strdup(*from) : *from;
      from++;
   }
   *to = NULL;

   // ntsa_show(argv);
   return new_array;
}


Null_Terminated_String_Array ntsa_create_empty_array(void) {
   Null_Terminated_String_Array new_array = calloc(1, sizeof(char *));
   if (!new_array) {
      return NULL;
   }
   *new_array = NULL;
   return new_array;
}



/** Searches a #Null_Terminated_String_Array for an entry that matches a given
 *  value using a match function provided.
 *
 *  @param  string_array  null-terminated string array
 *  @param  value         value to look for
 *  @param  func          comparison function
 *  @return index of first matching entry, -1 if not found
 */
int ntsa_findx(
      Null_Terminated_String_Array string_array,
      const char *                 value,
      String_Comp_Func             func)
{
   assert(string_array);
   int result = -1;
   int ndx = 0;
   char * s = NULL;
   while ( (s=string_array[ndx]) ) {
      // printf("(%s) checking ndx=%d |%s|\n", __func__, ndx, s);
      if (func(s,value)) {
         result = ndx;
         break;
      }
      ndx++;
   }
   // printf("(%s) Returning: %d\n", __func__, result);
   return result;
}


/** Searches a #Null_Terminated_String_Array for an entry equal to a
 *  specified value.
 *
 *  @param  string_array  null-terminated string array
 *  @param  value         value to look for
 *  @return index of first matching entry, -1 if not found
 */
int  ntsa_find(  Null_Terminated_String_Array string_array, const char * value) {
   return ntsa_findx(string_array, value, streq);
}


/* Reports the contents of a #Null_Terminated_String_Array.
 *
 * @param string_array null-terminated string array
 *
 * @remark This is not a **report** function as that would make string_util
 * depend on report_util, creating a circular dependency within util
 */
void ntsa_show(Null_Terminated_String_Array string_array) {
   assert(string_array);
   printf("Null_Terminated_String_Array at %p:\n", (void*) string_array);
   int ndx = 0;
   while (string_array[ndx]) {
      printf("  %p: |%s|\n", string_array[ndx], string_array[ndx]);
      ndx++;
   }
   printf("Total entries: %d\n", ndx);
}


/** Converts a #Null_Terminated_String_Array to a GPtrArray of pointers to strings.
 * The underlying strings are referenced, not duplicated.
 *
 * @param  ntsa  null-terminated array of strings
 * @return newly allocate GPtrArray
 */
GPtrArray * ntsa_to_g_ptr_array(Null_Terminated_String_Array ntsa) {
   int len = ntsa_length(ntsa);
   GPtrArray * garray = g_ptr_array_sized_new(len);
   int ndx;
   for (ndx=0; ndx<len; ndx++) {
      g_ptr_array_add(garray, ntsa[ndx]);
   }
   return garray;
}


/** Converts a GPtrArray of pointers to strings to a Null_Terminated_String_Array.
 *
 * @param gparray pointer to GPtrArray
 * @param duplicate if true, the strings are duplicated
 *                  if false, the pointers are copied
 * @return null-terminated array of string pointers
 */
Null_Terminated_String_Array
g_ptr_array_to_ntsa(
      GPtrArray * gparray,
      bool        duplicate)
{
   assert(gparray);
   Null_Terminated_String_Array ntsa = calloc(gparray->len+1, sizeof(char *));
   if (!ntsa) {
      return NULL;
   }
   for (guint ndx=0; ndx < gparray->len; ndx++) {
      if (duplicate)
         ntsa[ndx] = g_strdup(g_ptr_array_index(gparray,ndx));
      else
         ntsa[ndx] = g_ptr_array_index(gparray,ndx);
   }
   return ntsa;
}


/** Converts an ASCII string to upper case.  The original string is converted in place.
 *
 * @param  s string to force to upper case
 */
void strupper(char * s) {
   if (s) {     // check s not a null pointer
      char * p = s;
      while(*p) {
         *p = toupper(*p);
         p++;
      }
   }
}


/** Converts an ASCII string to lower case.  The original string is converted in place.
 *
 * @param  s string to force to lower case
 */
void strlower(char * s) {
   if (s) {     // check s not a null pointer
      char * p = s;
      while(*p) {
         *p = tolower(*p);
         p++;
      }
   }
}


/** Creates an upper case copy of an ASCII string
 *
 * @param  s  string to copy
 * @return newly allocated string, NULL if s is NULL
 */
char * strdup_uc(const char* s) {
   if (!s)
      return NULL;
   char * us = g_strdup( s );
   char * p = us;
   while (*p) {*p=toupper(*p); p++; }
   return us;
}


/* Replaces all instances of a character in a string with a different character.
 * The original string is converted in place.
 *
 * @param  s        string to modify
 * @param  old_char character to replace
 * @param  new_char replacement character
 * @return **s**
 */
char * str_replace_char(char * s, char old_char, char new_char)
{
   if (s) {
      char * p = s;
      while (*p) {
         if (*p == old_char)
            *p = new_char;
         p++;
      }
   }
   return s;
}


/** Concatenates 2 strings into a newly allocated buffer.
 *
 * @param s1 first string
 * @param s2 second string
 * @return newly allocated string
 */
char *strcat_new(const char *s1, const char *s2)
{
    assert(s1);
    assert(s2);

    size_t len1 = strlen(s1);
    size_t len2 = strlen(s2);

    char *result = malloc(len1 + len2 + 1);
    if (!result)
        return NULL;

    memcpy(result, s1, len1);
    memcpy(result + len1, s2, len2 + 1);   // includes terminating '\0'

    return result;
}


/** Converts a sequence of characters into a (null-terminated) string.
 *
 *  @param  start   pointer to first character
 *  @param  len     number of characters
 *  @return newly allocated string,
 *          NULL if start was NULL (is this the most useful behavior?)
 */
char * chars_to_string(const char * start, int len)
{
   assert(len >= 0);
   char * strbuf = NULL;
   if (start) {
      strbuf = malloc(len+1);
      memcpy(strbuf, start, len);
      *(strbuf + len) = '\0';
   }
   return strbuf;
}


/** qsort() style string comparison function
 *
 *  @param a pointer to a pointer to a string
 *  @param b pointer to a pointer to a string
 *  @return -1 if the first string sorts before the second
 *           0 if the strings are identical
 *           1 if the first string sorts after the second
 *
 *  @remark
 *  Satisfies GCompareFunc
 */
int indirect_strcmp(const void * a, const void * b) {
   char * alpha = *(char **) a;
   char * beta  = *(char **) b;
   return strcmp(alpha, beta);
}


/** Appends a value to a string in a buffer.
 *
 * @param buf     pointer to character buffer
 * @param bufsz   buffer size
 * @param sepstr  if non-null, separator string to insert
 * @param nextval value to append
 *
 * @retval true   string was truncated
 * @retval false  normal append
 *
 * @remark
 * Consider allowing the truncation marker, currently "..." to be
 * specified as a parameter.
 */
bool sbuf_append(char * buf, int bufsz, char * sepstr, char * nextval)
{
   assert(buf && (bufsz > 4) );   //avoid handling pathological case
   bool truncated = false;
   size_t seplen = (sepstr) ? strlen(sepstr) : 0;
   size_t maxchars = bufsz-1;
   size_t newlen = ( strlen(buf) == 0 )
                     ? strlen(nextval)
                     : ( strlen(buf) + seplen + strlen(nextval));
   if (newlen <= maxchars) {
      if (strlen(buf) > 0 && sepstr)
         strcat(buf, sepstr);
      strcat(buf, nextval);
   }
   else {
      if ( strlen(buf) < (maxchars-3) )
         strcat(buf, "...");
      else
         strcpy(buf+(maxchars-3), "...");
      truncated = true;
   }
   return truncated;
}


//
// Numeric conversion
//

/** Converts a decimal or hexadecimal string to a long integer value.
 *
 * @param sval   string representing an integer
 * @param p_ival address at which to store long integer value
 * @param base   10, 16, or 0 (see below)
 * @return true if conversion succeeded, false if it failed
 *
 * @remark
 * If base=10, this a normal integer conversion.
 * If base=16, **sval** contains a hex value, optionally
 * beginning with "x" or "0x".
 * If base=0, then either a decimal or hexadecimal conversion is performed.
 * If the value begins with "x" or "0x", it is treated as a hex value.
 * Otherwise it is treated as a decimal value.
 * \remark
 * If conversion fails, the value pointed to by **p_ival** is unchanged.
 * @remark
 * This function wraps system function strtol(), hiding the ugly details.
 */
bool str_to_long(const char * sval, long * p_ival, int base)
{
   assert (base == 0 || base == 10 || base == 16);
   bool debug = false;
   if (debug)
      printf("(%s) sval->|%s|\n", __func__, sval);

   char * endptr;
   bool ok = false;
   if (sval) {
      if ( *sval != '\0') {
         char * work = NULL;
         bool has_digits = false;
         if (sval[0] == 'x' || sval[0] == 'X') {
            work = g_strdup_printf("0%s", sval);
            has_digits = strlen(work) > 2;
         }
         else {
            work = strdup(sval);
            has_digits = work && strlen(work) > 0;
         }

         if (debug)
            printf("(%s) work = %s\n", __func__, work);

         if (has_digits) {
            long result = strtol(work, &endptr, base); // allow hex
            // printf("(%s) sval=%p, endptr=%p, *endptr=|%c| (0x%02x), result=%ld\n",
            //        __func__, sval, endptr, *endptr, *endptr, result);
            if (*endptr == '\0') {
               *p_ival = result;
               ok = true;
            }
         }
         free(work);
      }
   }

   if (debug) {
      if (ok)
        printf("(%s) sval=%s, Returning: %s, *ival = %ld\n", __func__, sval, sbool(ok), *p_ival);
      else
        printf("(%s) sval=%s, Returning: %s\n", __func__, sval, sbool(ok));
   }
   return ok;
}


/** Converts a decimal or hexadecimal string to an integer value.
 *
 * @param sval   string representing an integer
 * @param p_ival address at which to store integer value
 * @param base   10, 16, or 0 (see below)
 * @return true if conversion succeeded, false if it failed
 *
 * @remark
 * This function is implemented using #str_to_long().  See the documentation
 * of that function for details.
 * This function returns false if the value returned by #str_to_long() does
 * fit in an int.
 */
bool str_to_int(const char * sval, int * p_ival, int base)
{
   long lval;
   bool result = str_to_long(sval, &lval, base);
   if (result) {
      *p_ival = lval;
      if (*p_ival!= lval)     // ensure that lval fits in an int
         result = false;
   }
   return result;
}

/** Converts a string to a float value.
 *
 * @param sval   string representing an integer
 * @param p_fval address at which to store float value
 * @return true if conversion succeeded, false if it failed
 *
 * @remark
 * \remark
 * If conversion fails, the value pointed to by **p_fval** is unchanged.
 * @remark
 * This function wraps system function strtof(), hiding the ugly details.
 */
bool str_to_float(const char * sval, float * p_fval)
{
   bool debug = false;
   if (debug)
      printf("(%s) sval->|%s|\n", __func__, sval);

   bool ok = false;
   if ( *sval != '\0') {
      char * tailptr;
      float result = strtof(sval, &tailptr);

      if (*tailptr == '\0') {
         *p_fval = result;
         ok = true;
      }
   }

   if (debug) {
      if (ok)
        printf("(%s) sval=%s, Returning: %s, *p_fval = %16.7f\n", __func__, sval, sbool(ok), *p_fval);
      else
        printf("(%s) sval=%s, Returning: %s\n", __func__, sval, sbool(ok));
   }
   return ok;
}


//
// Hex value conversion.
//

static inline int hex_digit_to_val(char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    return -1;
}

/**
 * Converts a (null terminated) string of 2 hex characters to
 * its byte value.
 *
 * @param  s         pointer to hex string
 * @param  result    pointer to byte in which converted value will be returned
 * @retval **true**  successful conversion,
 * @retval **false** string does not consist of hex characters,
 *
 * ```
 *                  or is not 2 characters in length.
 * ```
 */
bool hhs_to_byte_in_buf(const char *s, Byte *result)
{
    assert(s);
    assert(result);

    if (!s || !result)
        return false;

    if (s[0] == '\0' || s[1] == '\0' || s[2] != '\0')
        return false;

    int hi = hex_digit_to_val(s[0]);
    int lo = hex_digit_to_val(s[1]);

    if (hi < 0 || lo < 0)
        return false;

    *result = (Byte)((hi << 4) | lo);
    return true;
}



/** Converts a hex string representing a single byte into its byte value.
 *  This is a more lenient version of hhs_to_byte_in_buf(), allowing
 *  the value to begin with "0x" or "x", or end with "h".  The allowed
 *  prefix or suffix is case-insensitive.
 *
 *  Note that if the string need not be prefixed with "0X" or suffixed with "h"
 *  to be regarded as a hex value.
 *
 *  @param  s         pointer to hex string
 *  @param  result    pointer to byte in which result will be returned
 *  @retval **true**  successful conversion,
 *  @retval **false** conversion unsuccessful
 */
bool any_one_byte_hex_string_to_byte_in_buf(const char * s, Byte * result)
{
   // printf("(%s) s = |%s|\n", __func__, s);
   bool ok = false;
   char *orig_uc = strdup_uc(s);
   if (!orig_uc)
      return false;

   /* work with an index into the upper-case copy so we can free orig_uc later */
   size_t pos = 0;
   size_t len = strlen(orig_uc);

   if (len == 0) {
      free(orig_uc);
      return false;
   }

   if (str_starts_with(orig_uc, "0X")) {
      pos = 2;
   }
   else if (orig_uc[0] == 'X') {
      pos = 1;
   }

   /* drop trailing 'H' if present */
   if (pos < len && orig_uc[len-1] == 'H') {
      orig_uc[len-1] = '\0';
      len--;
   }

   /* recompute remaining length */
   if (pos >= len) {
      free(orig_uc);
      return false;
   }

   size_t rem = len - pos;
   if (rem == 1 || rem == 2) {
      char buf[3] = { '0', '0', '\0' };
      if (rem == 2) {
         buf[0] = orig_uc[pos];
         buf[1] = orig_uc[pos+1];
      }
      else { /* rem == 1 */
         buf[1] = orig_uc[pos];
      }
      ok = hhs_to_byte_in_buf(buf, result);
   }

   free(orig_uc);
   // printf("(%s) returning %s, *result=0x%02x\n", __func__, SBOOL(ok), *result);
   return ok;
}


/** Converts 2 hex characters to their corresponding byte value.
 *  The characters need not be null terminated.
 *
 *  @param  p_hh      pointer to hex characters.
 *  @param  converted pointer to byte in which converted value will be returned
 *  @retval **true**  successful conversion
 *  @retval **false** **s** does not point to hex characters
 */
bool hhc_to_byte_in_buf(const char * p_hh, Byte * converted)
{
   // printf("(%s) Starting p_hh=%.2s   \n", __func__, hh );
   char hhs[3];
   hhs[0] = p_hh[0];
   // hhs[1] = cc[1];   // why does compiler complain?
   hhs[1] = *(p_hh+1);
   hhs[2] = '\0';
   return  hhs_to_byte_in_buf(hhs, converted);
}


/** Converts a string of hex characters (null terminated) to an array of bytes.
 *
 *  @param   hhs     string of hex characters
 *  @param   ba_loc  address at which to return pointer to byte array
 *  @retval  >= 0 number of bytes in array,
 *  @retval  -1   string could not be converted
 *
 * If successful, the byte array whose address is returned in ba_loc has
 * been malloc'd.  It is the responsibility of the caller to free it.
 */
int hhs_to_byte_array(const char * hhs, Byte ** ba_loc)
{
    bool debug = false;

    if (!hhs || !ba_loc)
        return -1;

    *ba_loc = NULL;

    if (debug)
        printf("(%s) strlen(hhs) = %zu, ba_loc=%p\n",
               __func__, strlen(hhs), (void *)ba_loc);

    size_t len = strlen(hhs);

    if (len % 2) {    // if odd number of characters
        if (debug)
            printf("(%s) Odd number of hex characters\n", __func__);
        return -1;
    }

    const char xlate[] = "0123456789ABCDEF";

    int bytect = (int)(len / 2);

    Byte *ba = malloc(bytect);
    if (!ba) {
        if (debug)
            printf("(%s) malloc(%d) failed\n", __func__, bytect);
        return -1;
    }

    bool ok = true;

    for (int ndx = 0; ndx < bytect && ok; ndx++) {
        char ch0 = (char)toupper((unsigned char)hhs[ndx * 2]);
        char ch1 = (char)toupper((unsigned char)hhs[ndx * 2 + 1]);

        const char *pos0 = strchr(xlate, ch0);
        const char *pos1 = strchr(xlate, ch1);

        if (pos0 && pos1) {
            ba[ndx] = (Byte)(((pos0 - xlate) << 4) | (pos1 - xlate));
        }
        else {
            ok = false;
        }
    }

    if (!ok) {
        free(ba);
        bytect = -1;
    }
    else {
        *ba_loc = ba;
    }

    if (debug) {
        printf("(%s) Returning: %d. *ba_loc = %p\n",
               __func__, bytect, (void *)*ba_loc);

        if (bytect > 0 && *ba_loc) {
            printf("   0x");
            for (int ndx = 0; ndx < bytect; ndx++) {
                printf("%02x", (*ba_loc)[ndx]);
            }
            printf("\n");
        }
    }

    return bytect;
}


bool hhs4_to_uint16(char * hhs4, uint16_t* result_loc) {
   // printf("(%s) Starting. hhs4 = |%s|\n", __func__, hhs4);
   bool ok = false;
   *result_loc = 0;
   if (strlen(hhs4) == 4) {
      uint8_t hi_byte;
      uint8_t lo_byte;
      if (hhc_to_byte_in_buf(&hhs4[0], &hi_byte) && hhc_to_byte_in_buf(&hhs4[2], &lo_byte) )
         *result_loc = hi_byte << 8 | lo_byte;
      ok = true;
   }
   // printf("(%s) Returning %s, *result_loc = 0x%04x\n", __func__, sbool(ok), *result_loc);
   return ok;
}



/** Converts a single byte to a 2 byte hex string.
 *
 *  @param ch        byte to convert
 *  @param out       buffer to write to, must be at least 3 bytes
 *  @param uppercase if true, use uppercase letters
 */
static void byte_to_hs(const unsigned char ch, char * out, bool uppercase) {
   assert(out);
   const char *table = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
   out[0] = table[ch >> 4];
   out[1] = table[ch & 0x0F];
   out[2] = '\0';
}


/** Converts a sequence of bytes to its representation as a string of hex characters.
 *
 *  @param  bytes     pointer to bytes
 *  @param  len       number of bytes
 *  @return pointer to newly allocated hex string
 *
 * The value returned by this function has been malloc'd.   It is the
 * responsibility of the caller to free the memory.
 */
char * hexstring(const unsigned char * bytes, int len)
{
   int alloc_size = 3*len + 1;
   char* str_buf = malloc(alloc_size);

   int i;
   for (i = 0; i < len; i++) {
      // printf("(%s) 3*i = %d, alloc_size-3*i = %d\n", __func__, 3*i, alloc_size-3*i);
      snprintf(str_buf+3*i, alloc_size-3*i, "%02x ", bytes[i]);
   }
   // printf ("(%s) Final null offset: %d\n", __func__, 3*len-1);
   str_buf[3*len-1] = 0x00;
   // printf("(%s) Returning: |%s|\n", __func__, str_buf);
   return str_buf;
}


/** Converts a sequence of bytes to its representation as a string of hex characters.
 *
 * @param   bytes    pointer to bytes
 * @param   len      number of bytes
 * @param   sepstr   string to separate each 2 hex character pairs representing a byte,
 *                  if NULL then no separators will be inserted
 * @param   uppercase if true, use uppercase hex characters,
 *                    if false, use lower case hex characters
 * @param   buffer    pointer to buffer in which hex string will be returned,
 *                    if NULL, then a buffer will be allocated
 * @param   bufsz     size of buffer
 *                    if 0, then a buffer will be allocated
 * @return  pointer to hex string
 *
 * If this function allocates a buffer, it is the responsibility of the caller
 * to free the memory.
 */
char * hexstring2(
          const unsigned char * bytes,
          int                   len,
          const char *          sepstr,
          bool                  uppercase,
          char *                buffer,
          size_t                bufsz)
{
   int sepsize = 0;
   if (sepstr)
      sepsize = (int) strlen(sepstr);

   if (len <= 0) {
      /* empty string */
      if (!buffer || bufsz == 0) {
         char *tmp = malloc(1);
         if (!tmp) return NULL;
         tmp[0] = '\0';
         return tmp;
      }
      buffer[0] = '\0';
      return buffer;
   }

   if (!bytes)
      return NULL;

   /* compute required size and check for overflow */
   size_t n = (size_t) len;
   size_t required_size = 0;
   /* required = 2*n + (n-1)*sepsize + 1 */
   if (sepsize == 0) {
      if (n > (SIZE_MAX - 1) / 2) return NULL; /* overflow */
      required_size = 2*n + 1;
   } else {
      /* (n-1)*sepsize may overflow; check conservatively */
      if (n > 0 && (n - 1) > (SIZE_MAX / (size_t) sepsize)) return NULL;
      size_t sep_total = (n - 1) * (size_t) sepsize;
      if (2*n > SIZE_MAX - sep_total - 1) return NULL;
      required_size = 2*n + sep_total + 1;
   }

   if (!buffer)
      bufsz = 0;
   
   if (bufsz != 0 && bufsz < required_size)
    return NULL;

   if (bufsz == 0) {
      buffer = malloc(required_size);
      if (!buffer)
         return NULL;
   }

   /* write directly into buffer */
   char *p = buffer;
   for (int i = 0; i < len; ++i) {
      byte_to_hs(bytes[i], p, uppercase);
      p += 2;
      if (i < (len - 1) && sepstr) {
         memcpy(p, sepstr, sepsize);
         p += sepsize;
      }
   }
   *p = '\0';

   return buffer;
}


/** Thread safe version of #hexstring2().
 *
 * This function allocates a thread specific buffer in which the hex string is built.
 * The buffer is valid until the next call of this function in the same thread.
 *
 * @param   bytes    pointer to bytes
 * @param   len      number of bytes
 * @param   sepstr   string to separate each segment of 2 hex character pairs representing bytes
 *                   if NULL then no separators will be inserted
 * @param   hunk_size separator string frequency
 * @param   uppercase if true, use uppercase hex characters,
 *                    if false, use lower case hex characters
 * @return  pointer to hex string
 *
 * Note that if the returned pointer is referenced after another call to
 * this function, the results are unpredictable.
 *
 * This function is intended to simplify formatting of diagnostic messages.
 * The caller needn't be concerned with buffer size and allocation.
 */
char * hexstring3_t(
          const unsigned char * bytes,      // bytes to convert
          int                   len,        // number of bytes
          const char *          sepstr,     // separator string between hex digits
          uint8_t               hunk_size,  // separator string frequency
          bool                  uppercase)  // use upper case hex characters
{
   static GPrivate  hexstring3_key = G_PRIVATE_INIT(g_free);
   static GPrivate  hexstring3_len_key = G_PRIVATE_INIT(g_free);

   if (hunk_size == 0)
      sepstr = NULL;
   else if (sepstr == NULL)
      hunk_size = 0;

   size_t sepsize = (sepstr) ? strlen(sepstr) : 0;

   /* compute required size exactly considering hunk_size */
   size_t required_size = 1; /* terminating NUL for len == 0 */
   if (len > 0) {
      size_t n = (size_t) len;
      if (sepsize == 0 || hunk_size == 0) {
         if (n > (SIZE_MAX - 1) / 2) return NULL;
         required_size = 2*n + 1;
      } else {
         /* number of separators = (n-1)/hunk_size rounded down */
         size_t sep_count = (n > 1) ? ((n - 1) / (size_t) hunk_size) : 0;
         /* check overflow */
         if (sep_count > 0 && sepsize > SIZE_MAX / sep_count) return NULL;
         size_t sep_total = sep_count * sepsize;
         if (2*n > SIZE_MAX - sep_total - 1) return NULL;
         required_size = 2*n + sep_total + 1;
      }
   }

   char * buf = get_thread_dynamic_buffer(&hexstring3_key, &hexstring3_len_key, required_size);
   if (!buf) return NULL;

   char * p = buf;
   if (len <= 0) {
      *p = '\0';
      return buf;
   }

   for (int i = 0; i < len; ++i) {
      byte_to_hs(bytes[i], p, uppercase);
      p += 2;

      bool want_sep = false;
      if (sepstr && i < (len - 1)) {
         if (hunk_size == 0)
            want_sep = true;
         else if (((i + 1) % hunk_size) == 0)
            want_sep = true;
      }

      if (want_sep) {
         if (sepsize > 0) {
            memcpy(p, sepstr, sepsize);
            p += sepsize;
         }
      }
   }
   *p = '\0';

   assert((size_t)(p - buf) <= required_size - 1);
   return buf;
}


/** Thread safe version of #hexstring().
 *
 * This function allocates a thread specific buffer in which the hex string is built.
 * The buffer is valid until the next call of this function in the same thread.
 *
 * @param   bytes    pointer to bytes
 * @param   len      number of bytes
 * @return  pointer to hex string
 *
 * Note that if the returned pointer is referenced after another call to
 * this function, the results are unpredictable.
 *
 * This function is intended to simplify formatting of diagnostic messages, since
 * the caller needn't be concerned with buffer size and allocation.
 */
char * hexstring_t(
          const unsigned char * bytes,
          int                   len)
{
      return hexstring3_t(bytes, len, " ", 1, false);
}


/** Dump a region of memory as hex characters and their ASCII values.
 *  The output is indented by the specified number of spaces, and
 *  collected in a GPtrArray.
 *
 *  @param collector  line of output are added to this array
 *  @param data       start of region to show
 *  @param size       length of region
 *  @param indents    number of spaces to indent the output
 */
void hex_dump_indented_collect(GPtrArray * collector, const Byte* data, int size, int indents)
{
   bool debug = false;
   DBGF(debug, "Starting. indents=%d", indents);
   assert(collector);
   if (debug) {
      show_backtrace(0);
      backtrace_to_syslog(LOG_NOTICE, 0);
   }

   int i; // index in data...
   int j; // index in line...
   char temp[10];    // was 8, compiler complains that too small
   char buffer[128];
   char *ascii;
   char indentation[100];
   g_snprintf(indentation, 100, "%.*s", indents, "");

   memset(buffer, 0, 128);

   // Printing the ruler...
   char * line = g_strdup_printf(
           "%s        +0          +4          +8          +c            0   4   8   c   ",
           indentation);
   g_ptr_array_add(collector, line);

   ascii = buffer + 58;
   memset(buffer, ' ', 58 + 16);
   buffer[58 + 16] = '\0';
   buffer[0] = '+';
   buffer[1] = '0';
   buffer[2] = '0';
   buffer[3] = '0';
   buffer[4] = '0';
   for (i = 0, j = 0; i < size; i++, j++) {
      if (j == 16) {
         line = g_strdup_printf("%s%s", indentation, buffer);
         g_ptr_array_add(collector, line);
         memset(buffer, ' ', 58 + 16);
         sprintf(temp, "+%04x", i);
         memcpy(buffer, temp, 5);
         j = 0;
      }

      sprintf(temp, "%02x", 0xff & data[i]);
      memcpy(buffer + 8 + (j * 3), temp, 2);
      if ((data[i] > 31) && (data[i] < 127))
         ascii[j] = data[i];
      else
         ascii[j] = '.';
   }

   if (j != 0) {
      line = g_strdup_printf("%s%s", indentation, buffer);
      g_ptr_array_add(collector, line);
   }
   DBGF(debug, "Done");
}


/** Dump a region of memory as hex characters and their ASCII values.
 *  The output is indented by the specified number of spaces.
 *
 *  @param fh       where to write output, if NULL, write nothing
 *  @param data     start of region to show
 *  @param size     length of region
 *  @param indents  number of spaces to indent the output
 */
void fhex_dump_indented(FILE * fh, const Byte* data, int size, int indents)
{
   GPtrArray * collector = g_ptr_array_new_with_free_func(g_free);
   hex_dump_indented_collect(collector, data, size, indents);
   for (guint ndx = 0; ndx < collector->len; ndx++) {
      fprintf(fh, "%s\n", (char*) g_ptr_array_index(collector, ndx));
   }
   g_ptr_array_free(collector, true);
}


/** Dump a region of memory as hex characters and their ASCII values.
 *  Output is written to the location specified by parameter fh.
 *
 * @param   fh       where to write output
 * @param   data     start of region to show
 * @param   size     length of region
 */
void fhex_dump(FILE * fh, const Byte* data, int size)
{
   fhex_dump_indented(fh, data, size, 0);
}


/** Dump a region of memory as hex characters and their ASCII values.
 *  Output is written to stdout.
 *
 * @param   data     start of region to show
 * @param   size     length of region
 */
void hex_dump(const Byte* data, int size)
{
   fhex_dump(stdout, data, size);
}


/** Extension of fputc() that allows a NULL stream argument,
 * in which case no output is written.
 *
 *  @param  c          character to write
 *  @param  stream     if null do nothing
 *
 *  @return result of underlying fputs(), or 0 if stream is NULL
 */
int f0putc(int c, FILE * stream)
{
   int rc = 0;
   if (stream)
      rc = fputc(c, stream);
   return rc;
}


/** Extension of fputs() that allows a NULL stream argument,
 * in which case no output is written.
 *
 * @param   msg        text to write
 * @param   stream     if null do nothing
 *
 * @return   result of underlying fputs(), or 0 if stream is NULL
 */
int f0puts(const char * msg, FILE * stream)
{
   int rc = 0;
   if (stream)
      rc = fputs(msg, stream);
   return rc;
}


/** Extension of fprintf() that allows a NULL stream argument,
 * in which case no output is written.
 *
 * @param stream     if null do nothing
 * @param format     format string
 *
 * @return  result of underlying vfprintf(), or 0 if stream is NULL
 */
int f0printf(FILE * stream, const char * format, ...)
{
   int rc = 0;
   // printf("(%s) stream=%p\n", __func__, stream);
   if (stream) {
      va_list(args);
      va_start(args, format);
      rc = vfprintf(stream, format, args);
      va_end(args);
   }
   return rc;
}


/** Extension of vfprintf() that allows a NULL stream argument,
 * in which case no output is written.
 *
 * @param stream     if null do nothing
 * @param format     format string
 * @param ap         pointer to variable argument list
 *
 * @return result of underlying vfprintf(), or 0 if stream is NULL
 */
int vf0printf(FILE * stream, const char * format, va_list ap)
{
   int rc = 0;
   if (stream)
      rc = vfprintf(stream, format, ap);
   return rc;
}

static bool
stderr_color_enabled(void)
{
   if (getenv("NO_COLOR"))
      return false;

   const char * term = getenv("TERM");
   if (term && streq(term, "dumb"))
      return false;

   return isatty(fileno(stderr));
}

int
stderr_printf_color(const char * format, ...)
{
   int rc = 0;

   va_list args;
   va_start(args, format);
   char * buffer = g_strdup_vprintf(format, args);
   va_end(args);

   if (stderr_color_enabled())
      rc = f0printf(stderr, "\x1b[31m%s\x1b[0m", buffer);
   else
      rc = f0printf(stderr, "%s", buffer);

   g_free(buffer);
   return rc;
}


//
// Miscellaneous
//

/** Tests if a range of bytes is entirely 0
 *
 * @param bytes pointer to first byte
 * @param bytect number of bytes
 * @return **true** if all bytes are zero, **false** if not
 */
bool all_bytes_zero(Byte * bytes, int bytect)
{
   Byte sum = 0;
   for (int ndx=0; ndx < bytect; ndx++) {
      sum |= bytes[ndx];
   }
   return !sum;
}

// Private version of strcasestr(), avoids needing to set _GNU_SOURCE

char * ascii_strcasestr(const char * haystack, const char * needle)
{
   char * result = NULL;
   if (haystack && needle) {
      char * uhaystack = g_ascii_strup(haystack, /*len=*/ -1);   // -1: null-terminated
      char * uneedle   = g_ascii_strup(needle,   /*len=*/ -1);   // -1: null-terminated
      char * ustart = strstr(uhaystack, uneedle);
      if (ustart) {
         int offset = ustart-uhaystack;
         char * h2 = (char *) haystack;  // cast to avoid warning re discarding const qualifier
         result = h2+offset;
      }
      free(uhaystack);
      free(uneedle);
   }
   return result;
}


/** Tests if any of a set of strings is a substring of a given string
 *
 *  @param test         string to check, must not be NULL
 *  @param terms        pointer to array of substring to check
 *  @param ignore_case  if true, test is case-insensitive
 *  @return true if a substring is found
 *
 *  @remark
 *  If **terms** is NULL, returns **false**
 *  @remark
 *  Consider converting ignore_case to a flags byte of options
 */
bool apply_filter_terms(const char * text, char ** terms, bool ignore_case)
{
   assert(text);
   bool debug = false;
   bool result = true;
   char ** term = NULL;
   if (terms) {
       //  printf("(%s) filter_terms:\n", __func__);
       //  ntsa_show(terms);
      result = false;
      term = terms;
      while (*term) {
         // printf("(%s) Comparing |%s|\n", __func__, *term);
         if (ignore_case) {
//          if (strcasestr(text,*term)) {
            if (ascii_strcasestr(text,*term)) {
               result = true;
               break;
            }
         }
         else {
            if (strstr(text, *term)) {
               result = true;
               break;
            }
         }
         term++;
      }
   }

   if (debug) {
      if (result) {
         printf("(%s) text=|%s|, term=|%s|, Returning:  true\n", __func__, text, *term);
      }
      else {
         printf("(%s) text=|%s|, Returning: false\n", __func__, text);
      }
   }

   return result;
}


/** Converts a string containing a (possible) hex value to canonical form.
 *
 *  If the value starts with "x" or "X", or ends with "h" or "H", or starts
 *  with "0X", it is modified to start with "0x".
 *  Otherwise, the returned value is identical to the input value.
 *
 *  @param string_value  value to convert
 *  @return canonicalized value (caller is responsible for freeing)
 *
 *  @remark
 *  Consider converting to a function that uses a thread-specific buffer, making
 *  the returned value valid until the next call to this function on the current
 *  thread.  Would relieve the caller of responsibility for freeing the value.
 */

char *canonicalize_possible_hex_value(const char *string_value)
{
    assert(string_value);

    size_t len = strlen(string_value);
    size_t bufsz = len + 2;

    char *buf = calloc(bufsz, 1);
    if (!buf)
        return NULL;

    if (string_value[0] == 'x' || string_value[0] == 'X') {
        snprintf(buf, bufsz, "0x%s", string_value + 1);
    }
    else if (len > 0 &&
             (string_value[len - 1] == 'h' ||
              string_value[len - 1] == 'H')) {
        snprintf(buf, bufsz, "0x%.*s", (int)(len - 1), string_value);
    }
    else if (str_starts_with(string_value, "0X")) {
        snprintf(buf, bufsz, "0x%s", string_value + 2);
    }
    else {
        strcpy(buf, string_value);
    }

    return buf;
}
