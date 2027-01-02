/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef SHUTDOWN_CMDS_CHECK_H
#define SHUTDOWN_CMDS_CHECK_H

#include <pwd.h>
#include <stdio.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>

struct utmpx;

int fake_reboot(int howto);
int fake_kill(pid_t pid, int signal);
pid_t fake_fork(void);
FILE *fake_popen(const char *command, const char *mode);
int fake_pclose(FILE *file);
void fake_sync(void);
int fake_setpriority(int which, int who, int priority);
pid_t fake_setsid(void);
struct utmpx *fake_pututxline(const struct utmpx *entry);
void fake_openlog(const char *name, int options, int facility);
void fake_syslog(int priority, const char *format, ...) __attribute__((format(printf, 2, 3)));
int fake_auditon(int command, void *data, int length);
int fake_access(const char *path, int mode);
extern const char **fake_environ;
extern const char *fake_nologin;

time_t fake_time(time_t *out);
int fake_gettimeofday(struct timeval *time, void *zone);
unsigned fake_sleep(unsigned seconds);
unsigned fake_alarm(unsigned seconds);

uid_t fake_geteuid(void);
uid_t fake_getuid(void);
char *fake_getlogin(void);
struct passwd *fake_getpwuid(uid_t uid);
int fake_gethostname(char *name, size_t size);
const char *fake_getprogname(void);

void fake_exit(int status) __attribute__((noreturn));
void fake_err(int status, const char *format, ...) __attribute__((noreturn, format(printf, 2, 3)));
void fake_errx(int status, const char *format, ...) __attribute__((noreturn, format(printf, 2, 3)));
void fake_warn(const char *format, ...) __attribute__((format(printf, 1, 2)));
void fake_warnx(const char *format, ...) __attribute__((format(printf, 1, 2)));

int bsd_getopt(int argc, char *const argv[], const char *options);
extern int bsd_optind;

/* The programs. */
int reboot_main(int argc, char **argv);
int shutdown_main(int argc, char **argv);
/* getoffset() of shutdown, which changes its argument, and what it found. */
void shutdown_parse_time(char *argument, time_t *offset, time_t *when);

#endif
