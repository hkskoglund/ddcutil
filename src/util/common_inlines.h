/** @file common_inlines.h */

// Copyright (C) 2025-2026 Sanford Rockowitz <rockowitz@minsoft.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#ifndef COMMON_INLINES_H_
#define COMMON_INLINES_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <unistd.h>
#include <sys/syscall.h>

#ifdef __linux__
/* syscall() prototype may be missing if _GNU_SOURCE was not defined early enough */
long syscall(long number, ...);
#endif


// TODO: merge tid(), pid() with linux_errno.c/h

static inline pid_t tid(void) {
   static __thread pid_t thread_id2;
   if (!thread_id2)
      thread_id2 = syscall(SYS_gettid);
   return thread_id2;
}

#define TID() (intmax_t) tid()

static inline pid_t pid(void) {
   static __thread pid_t process_id;
   if (!process_id)
      process_id = getpid();
   return process_id;
}

#define PID() (intmax_t) pid()

#ifdef __cplusplus
}    // extern "C"
#endif

#endif /* COMMON_INLINES_H_ */
