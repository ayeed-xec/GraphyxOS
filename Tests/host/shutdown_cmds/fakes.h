/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Included before the source of a program: after the system's headers, each call that would
 * touch this machine gets another name. So the program cannot reach the real one, which
 * run.sh checks once more in the objects.
 */

#ifndef FAKES_H
#define FAKES_H

#include <ctype.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <paths.h>
#include <pwd.h>
#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/types.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "check.h"

#define __APPLE__ 1
#define __unused __attribute__((unused))
#define __COPYRIGHT(text)
#define __FBSDID(text)

/* The machine. */
#define reboot fake_reboot
#define kill fake_kill
#define fork fake_fork
#define popen fake_popen
#define pclose fake_pclose
#define sync fake_sync
#define setpriority fake_setpriority
#define setsid fake_setsid
#define pututxline fake_pututxline
#define openlog fake_openlog
#define syslog fake_syslog
#define auditon fake_auditon
#define access fake_access
#define environ fake_environ
#undef _PATH_NOLOGIN
#define _PATH_NOLOGIN fake_nologin

/* The time. */
#define time fake_time
#define gettimeofday fake_gettimeofday
#define sleep fake_sleep
#define alarm fake_alarm

/* Who runs it. */
#define geteuid fake_geteuid
#define getuid fake_getuid
#define getlogin fake_getlogin
#define getpwuid fake_getpwuid
#define gethostname fake_gethostname
#define getprogname fake_getprogname

/* The end, which a test may want to survive. */
#define exit fake_exit
#define err fake_err
#define errx fake_errx
#define warn fake_warn
#define warnx fake_warnx

/* BSD's, which takes a lone "-" as an option. */
#define getopt bsd_getopt
#define optind bsd_optind

#endif
