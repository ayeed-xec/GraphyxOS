/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every text that launchctl prints. The public manual page settles neither the
 * wording nor the exit codes of macOS: all of them are pending-probe (R95, R96).
 */

#ifndef LAUNCHCTL_TEXTS_H
#define LAUNCHCTL_TEXTS_H

/* Exit codes. An error of launchd's is its own exit code when that fits in one byte. */
#define STATUS_FAILED 1
#define STATUS_USAGE 64

#define TEXT_PROGRAM "launchctl: "

/* Usage and commands. */
#define TEXT_USAGE "usage: launchctl %s\n"
#define TEXT_USAGE_ALL "usage: launchctl <subcommand> ...\n\nSubcommands:\n"
#define TEXT_HELP_LINE "\t%s\n\t\t%s\n"
#define TEXT_HELP_UNSUPPORTED "\nIn the manual page, but not supported here:\n"
#define TEXT_HELP_NAME "\t%s\n"
#define TEXT_UNKNOWN_COMMAND TEXT_PROGRAM "%s: no such subcommand; see \"launchctl help\"\n"
#define TEXT_NOT_SUPPORTED TEXT_PROGRAM "%s: not supported\n"
#define TEXT_OPTION_NOT_SUPPORTED TEXT_PROGRAM "%s %s: not supported\n"

/* Bad arguments. */
#define TEXT_BAD_TARGET                                                                            \
    TEXT_PROGRAM "%s: not a target; use system, user/<uid>, gui/<uid> or pid/<pid>, "              \
                 "and /<label> after it for a service\n"
#define TEXT_TARGET_NOT_SUPPORTED TEXT_PROGRAM "%s: login/ and session/ targets are not supported\n"
#define TEXT_NEEDS_DOMAIN TEXT_PROGRAM "%s: names a service, but a domain is needed\n"
#define TEXT_NEEDS_SERVICE TEXT_PROGRAM "%s: names a domain, but a service is needed\n"
#define TEXT_BAD_LABEL TEXT_PROGRAM "%s: not a valid label\n"
#define TEXT_BAD_SIGNAL TEXT_PROGRAM "%s: no such signal\n"
#define TEXT_BAD_LIMIT_NAME                                                                        \
    TEXT_PROGRAM "%s: no such limit; use cpu, filesize, data, stack, core, rss, memlock, "         \
                 "maxproc or maxfiles\n"
#define TEXT_BAD_LIMIT_VALUE TEXT_PROGRAM "%s: not a number or \"unlimited\"\n"
#define TEXT_BAD_VARIABLE TEXT_PROGRAM "\"%s\": not a name for a variable\n"
#define TEXT_BAD_SESSION TEXT_PROGRAM "%s: no such session type; use Aqua, Background or System\n"
#define TEXT_SESSION_NOT_SUPPORTED TEXT_PROGRAM "sessions of type %s are not supported\n"
#define TEXT_BAD_SEARCH_DOMAIN                                                                     \
    TEXT_PROGRAM "%s: no such search domain; use system, local, network, all, or user with -S\n"
#define TEXT_BAD_REBOOT                                                                            \
    TEXT_PROGRAM "%s: cannot reboot that; use system, halt, userspace, logout or apps\n"
#define TEXT_BAD_ERROR_CODE TEXT_PROGRAM "%s: not an error number\n"
#define TEXT_BAD_ARGUMENT                                                                          \
    TEXT_PROGRAM "%s: has control characters or is not UTF-8, so no property list can hold it\n"
#define TEXT_SUBMIT_TOO_LARGE TEXT_PROGRAM "submit: the arguments are too long\n"

/* Talking to launchd. */
#define TEXT_NO_MEMORY TEXT_PROGRAM "out of memory\n"
#define TEXT_REQUEST_TOO_LARGE TEXT_PROGRAM "%s: too much for one request to launchd\n"
#define TEXT_NO_LAUNCHD TEXT_PROGRAM "%s: no answer from launchd: %s\n"
#define TEXT_BAD_REPLY TEXT_PROGRAM "%s: launchd's answer cannot be understood\n"
#define TEXT_ERROR TEXT_PROGRAM "%s: %s (%lld)\n"
#define TEXT_ERROR_ON TEXT_PROGRAM "%s %s: %s (%lld)\n"
#define TEXT_REASON TEXT_PROGRAM "reason: %s\n"
#define TEXT_TRUNCATED TEXT_PROGRAM "%s: the answer was too long; the list is not complete\n"
#define TEXT_NOT_SAVED                                                                             \
    TEXT_PROGRAM "%s: done, but not saved; the setting will be lost at the next restart\n"
#define TEXT_IS_DISABLED TEXT_PROGRAM "%s: loaded, but disabled, so it will not start\n"
#define TEXT_FORCE_FAILED TEXT_PROGRAM "%s: launchd did not force it\n"
#define TEXT_NO_PID TEXT_PROGRAM "%s: launchd did not say which process it is\n"
#define TEXT_NO_SUCH_LIMIT TEXT_PROGRAM "launchd did not tell the limit %s\n"
#define TEXT_BAD_ENTRY TEXT_PROGRAM "%s: launchd's list has an entry that cannot be understood\n"
#define TEXT_CANNOT_WRITE TEXT_PROGRAM "cannot write the output: %s\n"

/* Property list files. */
#define TEXT_FILE TEXT_PROGRAM "%s: %s\n"
#define TEXT_FILE_LINK "is a symbolic link, which root does not follow"
#define TEXT_FILE_KIND "is neither a file nor a directory"
#define TEXT_FILE_OWNER "is not owned by root or the user it is loaded for"
#define TEXT_FILE_MODE "can be written by its group or by others"
#define TEXT_FILE_LARGE "is larger than 1 MB"
#define TEXT_FILE_MANY "has too many property lists"
#define TEXT_FILE_BUNDLE "is an XPC service bundle, and loading one is not supported"
#define TEXT_FILE_NO_LABEL "is not a property list with a valid Label"
#define TEXT_FILE_NAME "is too long a path"
#define TEXT_NOTHING_FOUND TEXT_PROGRAM "%s: found no property list\n"
#define TEXT_NO_HOME TEXT_PROGRAM "cannot find the home directory of user %lld: %s\n"
#define TEXT_NO_USER_SWITCH TEXT_PROGRAM "cannot read files as user %lld: %s\n"

/* launchctl error, and the reasons in TEXT_ERROR. */
#define TEXT_ERROR_LINE "%lld: %s\n"
#define TEXT_ERROR_UNKNOWN "unknown error"
#define TEXT_ERROR_NO_DOMAIN "no such domain"
#define TEXT_ERROR_NO_SERVICE "no such service"
#define TEXT_ERROR_DISABLED "the service is disabled"
#define TEXT_ERROR_SESSION "the service is not for sessions of this type"

/* Output. */
#define TEXT_LIST_HEAD "PID\tStatus\tLabel\n"
#define TEXT_LIST_NO_PID "-"
#define TEXT_LIMIT_LINE "\t%s\t%s\t%s\n"
#define TEXT_UNLIMITED "unlimited"
#define TEXT_DISABLED_OPEN "disabled services = {\n"
#define TEXT_DISABLED "disabled"
#define TEXT_STATE_PROBLEM TEXT_PROGRAM "%s: some saved settings do not count: %s\n"
#define TEXT_STATE_PROBLEM_ERROR TEXT_PROGRAM "%s: some saved settings do not count: %s: %s\n"
#define TEXT_ENABLED "enabled"
#define TEXT_TOO_DEEP "(nested too deeply)"
#define TEXT_OTHER_TYPE "(a value of another type)"
#define TEXT_DATA "(%llu bytes)"

/* How print names the values of a domain or service; others keep their key. */
#define TEXT_PRINT_NAMES(X)                                                                        \
    X("last_exit_status", "last exit code", "")                                                    \
    X("last_exit", "last exit reason", "")                                                         \
    X("last_exit_signal", "last exit signal", "")                                                  \
    X("because", "last start reason", "")                                                          \
    X("throttle_ms", "throttle interval", " ms")                                                   \
    X("exit_timeout_ms", "exit timeout", " ms")

/* name, arguments, what it does */
#define TEXT_COMMANDS(X)                                                                           \
    X(bootstrap, "bootstrap", "<domain-target> [path ...]",                                        \
      "Makes a domain, or loads services into one.")                                               \
    X(bootout, "bootout", "<domain-target> [path ...] | <service-target>",                         \
      "Ends a domain, or removes services from one.")                                              \
    X(enable, "enable", "<service-target>", "Lets a service start, also after a restart.")         \
    X(disable, "disable", "<service-target>", "Keeps a service from starting.")                    \
    X(kickstart, "kickstart", "[-k] [-p] <service-target>",                                        \
      "Starts a service now. -k kills it first when it runs, -p prints its pid.")                  \
    X(kill, "kill", "<signal> <service-target>", "Sends a signal to a service's process.")         \
    X(print, "print", "<domain-target> | <service-target>", "Describes a domain or service.")      \
    X(print_disabled, "print-disabled", "<domain-target>",                                         \
      "Lists which services were enabled or disabled.")                                            \
    X(blame, "blame", "<service-target>", "Says why a service was started.")                       \
    X(list, "list", "[label]", "Lists the services, or describes one.")                            \
    X(setenv, "setenv", "<name> <value>", "Sets a variable for services started later.")           \
    X(getenv, "getenv", "<name>", "Prints a variable that setenv set.")                            \
    X(unsetenv, "unsetenv", "<name>", "Removes a variable that setenv set.")                       \
    X(limit, "limit", "[name [both-limits | soft-limit hard-limit]]",                              \
      "Prints or sets launchd's resource limits.")                                                 \
    X(reboot, "reboot", "[system | halt | userspace | logout | apps]",                             \
      "Restarts or halts the system.")                                                             \
    X(error, "error", "[posix | mach | bootstrap] <code>", "Explains an error number.")            \
    X(load, "load", "[-w] [-F] [-S type] [-D domain] [path ...]",                                  \
      "Loads property lists. -w enables the services first.")                                      \
    X(unload, "unload", "[-w] [-F] [-S type] [-D domain] [path ...]",                              \
      "Removes the services of property lists. -w disables them first.")                           \
    X(start, "start", "<label>", "Starts a service.")                                              \
    X(stop, "stop", "<label>", "Stops a service.")                                                 \
    X(remove, "remove", "<label>", "Removes a service.")                                           \
    X(submit, "submit", "-l <label> [-p program] [-o path] [-e path] -- <command> [argument ...]", \
      "Runs a command as a service, without a property list.")                                     \
    X(help, "help", "[subcommand]", "Prints this text.")

/* The other subcommands of launchctl(1), now and in older versions of it. */
#define TEXT_UNSUPPORTED_COMMANDS                                                                  \
    "asuser", "attach", "bootshell", "bsexec", "bslist", "bstree", "config", "debug",              \
        "dumpjpcategory", "dumpstate", "examine", "export", "getrusage", "hostinfo",               \
        "managername", "managerpid", "manageruid", "plist", "print-cache", "procinfo",             \
        "resolveport", "runstats", "shutdown", "singleuser", "umask", "variant", "version"

#endif
