/* SPDX-License-Identifier: MIT */
/* glibc's <errno.h> ends up here through <bits/errno.h>: hand it the system's own file */
#if defined(__linux__)
#include_next <linux/errno.h>
#else
#include <errno.h>
#endif
