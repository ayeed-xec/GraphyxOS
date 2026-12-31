/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * fsck_apfs(8): checks an APFS container and its volumes.
 *
 *   fsck_apfs [-n | -y] [-q] [-l] [-s] [-S] [-M | -F] [-g | -x] [-W] [-E path] device
 *
 * It takes the options of Apple's tool, says what that says, and exits as it does. It repairs
 * nothing: with -y, and without -n, it checks as well, and calls what it finds damaged so.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sysexits.h>
#include <unistd.h>

#include "check.h"
#include "device.h"

enum style { STYLE_TEXT, STYLE_GUI, STYLE_XML };

struct output {
    enum style style;
    FILE *summary; /* of -E */
};

__attribute__((noreturn)) static void usage(const char *why)
{
    fputs(
        "usage: fsck_apfs [ [-q | -n | -y] [-l] [-s] [-W] [-S] [-o] [-b num] [-c] [-C] [-d]\n"
        "\t\t[-E path] [-F | -M] [-g | -x] [-T [-D]] ] device\n"
        "       -q            quick check if the superblock and checkpoint superblock are valid.\n"
        "       -n            verify only (answer \"no\" to questions)\n"
        "       -y            verify only as well: repairs are not implemented\n"
        "       -l            live fsck: only of a container that nothing writes to\n"
        "       -s            print space verification summary\n"
        "       -S            skip iteration of snapshots, although no repairs can be made.\n"
        "       -b <num>      set default cache block size to <num> KiB\n"
        "       -E <path>     write warning/error information to <path>; Use \"-\" for stdout\n"
        "       -F            force checking of encrypted volumes\n"
        "       -M            skip checks which require encrypted volumes to be unlocked\n"
        "       -g            print output in form suitable for automatic parsing\n"
        "       -x            print output in XML\n"
        "       -W            treat warnings as errors\n"
        "       -o -c -C -d -T -D  accepted, without an effect\n",
        stderr);
    if (why != NULL)
        fprintf(stderr, "%s\n", why);
    exit(EX_USAGE);
}

/* ---- output ---- */

static void print_escaped(const char *s)
{
    for (; *s != '\0'; s++) {
        switch (*s) {
        case '&':
            fputs("&amp;", stdout);
            break;
        case '<':
            fputs("&lt;", stdout);
            break;
        case '>':
            fputs("&gt;", stdout);
            break;
        default:
            /* XML 1.0 has no place for the other control characters. */
            putchar((unsigned char)*s < 0x20 && *s != '\t' && *s != '\n' ? '?' : *s);
            break;
        }
    }
}

static void print_xml(const struct apfs_check_message *m)
{
    static const char *const types[] = {"VERIFY", "INFORMATION", "SUCCESS", "FAIL",       "ERROR",
                                        "ERROR",  "REPAIR",      "ERROR",   "INFORMATION"};
    /* What has no number is for whoever wants all of it. */
    const int verbosity = m->line == APFS_CHECK_WARNING || m->line == APFS_CHECK_ERROR;

    printf("<plist version=\"1.0\">\n\t<dict>\n"
           "\t\t<key>fsck_msg_type</key> <string>%s</string>\n"
           "\t\t<key>fsck_verbosity</key> <integer>%d</integer>\n"
           "\t\t<key>fsck_msg_number</key> <integer>%u</integer>\n"
           "\t\t<key>fsck_msg_string</key> <string>",
           types[m->line], verbosity, m->number);
    if (verbosity)
        fputs(m->line == APFS_CHECK_WARNING ? "warning: " : "error: ", stdout);
    print_escaped(m->format);
    fputs("</string>\n", stdout);
    if (m->args != 0) {
        fputs("\t\t<key>parameters</key>\n\t\t<array>\n", stdout);
        for (uint32_t i = 0; i < m->args; i++) {
            const char kind = m->kinds[i];

            fputs(kind == 'v'   ? "\t\t\t<dict><key>volumename</key> <string>"
                  : kind == 'i' ? "\t\t\t<integer>"
                                : "\t\t\t<string>",
                  stdout);
            print_escaped(m->arg[i]);
            fputs(kind == 'v'   ? "</string></dict>\n"
                  : kind == 'i' ? "</integer>\n"
                                : "</string>\n",
                  stdout);
        }
        fputs("\t\t</array>\n", stdout);
    }
    fputs("\t</dict>\n</plist>\n", stdout);
}

static void print_message(void *arg, const struct apfs_check_message *m)
{
    static const char *const prefix[] = {
        "** ", "   ", "** ", "** ", "warning: ", "error: ", "** ", "   ", ""};
    const struct output *o = arg;

    if (o->summary != NULL && (m->line == APFS_CHECK_WARNING || m->line == APFS_CHECK_ERROR))
        fprintf(o->summary, "%s%s\n", prefix[m->line], m->text);
    if (o->style == STYLE_XML) {
        print_xml(m);
    }
    else if (o->style == STYLE_GUI && m->line != APFS_CHECK_WARNING &&
             m->line != APFS_CHECK_ERROR && m->line != APFS_CHECK_SUMMARY) {
        printf("(%c,\"%s\",%u)\n",
               m->line == APFS_CHECK_FAILURE || m->line == APFS_CHECK_INVALID ? 'E' : 'S',
               m->format, m->args);
        for (uint32_t i = 0; i < m->args; i++)
            printf("%s\n", m->arg[i]);
    }
    else {
        printf("%s%s\n", prefix[m->line], m->text);
    }
    fflush(stdout);
}

/* ---- what to check ---- */

/* "disk0s2s3" is the third volume in the container disk0s2, when no such device exists. */
static uint32_t split_volume(char *name)
{
    size_t at = strlen(name);
    unsigned long number;

    while (at > 0 && name[at - 1] >= '0' && name[at - 1] <= '9')
        at--;
    if (at < 2 || name[at] == '\0' || name[at - 1] != 's' || name[at - 2] < '0' ||
        name[at - 2] > '9')
        return 0;
    number = strtoul(name + at, NULL, 10);
    if (number == 0 || number > 100)
        return 0;
    name[at - 1] = '\0';
    return (uint32_t)number;
}

static FILE *open_summary(const char *path)
{
    FILE *f;

    if (path == NULL)
        return NULL;
    if (strcmp(path, "-") == 0)
        return stdout;
    f = fopen(path, "a");
    if (f == NULL)
        printf("warning: unable to open %s: %s\n", path, strerror(errno));
    return f;
}

int main(int argc, char **argv)
{
    struct output output = {STYLE_TEXT, NULL};
    struct apfs_check_options check = {.print = print_message, .arg = &output};
    struct apfs_check_result result;
    const char *summary = NULL;
    char name[PATH_MAX];
    static struct device device;
    enum device_use use;
    int no = 0, yes = 0, live = 0, repair = 0, force = 0;
    char ignored[4] = "";
    int option, code;

    opterr = 0;
    while ((option = getopt(argc, argv, "nyqlsSob:cCdE:FMgxWTDfp")) != -1) {
        switch (option) {
        case 'n':
            no = 1;
            break;
        case 'y':
            yes = 1;
            break;
        case 'q':
            check.quick = 1;
            break;
        case 'l':
            live = 1;
            break;
        case 's':
            check.summary = 1;
            break;
        case 'o':
            repair = 1;
            break;
        case 'E':
            summary = optarg;
            break;
        case 'F':
            force = 1;
            break;
        case 'M':
            check.metadata_only = 1;
            break;
        case 'g':
            output.style = STYLE_GUI;
            break;
        case 'x':
            output.style = STYLE_XML;
            break;
        case 'W':
            check.warnings_fatal = 1;
            break;
        case 'f':
        case 'p':
            if (strchr(ignored, option) == NULL) {
                printf("warning: option -%c is not implemented, ignoring\n", option);
                ignored[strlen(ignored)] = (char)option;
            }
            break;
        case 'b': /* how Apple's tool goes about it */
        case 'c':
        case 'C':
        case 'd':
        case 'S': /* no volume with snapshots is checked yet */
        case 'T':
        case 'D':
            break;
        default:
            usage(NULL);
        }
    }
    if (optind + 1 != argc)
        usage(NULL);
    if (yes && (no || live))
        usage("Conflicting options: [ -y ] option cannot be run with the [ -n | -l ] options");
    if (repair && (no || check.quick))
        usage("Conflicting options: [ -o ] option cannot be run with the [ -n | -q ] options");
    if (live && !no && !check.quick)
        usage("Missing required option: [ -l ] option requires the [ -n ] or [ -q ] option");
    if (force && check.metadata_only)
        usage("Conflicting options: [ -F ] option cannot be run with the [ -M ] option");

    device_name(name, argv[optind]);
    if (access(name, F_OK) != 0) {
        const int error = errno;

        check.only_volume = split_volume(name);
        if (check.only_volume == 0 || access(name, F_OK) != 0) {
            fprintf(stderr, "error: unable to access %s: %s\n", argv[optind], strerror(error));
            return EX_NOINPUT;
        }
    }
    use = device_mounted(name);
    if (use == DEVICE_WRITABLE) {
        /* Freezing it needs a call into the file system that apfs.kext does not have yet. */
        fprintf(stderr,
                live ? "error: %s is mounted with write access; a live check is not "
                       "implemented\n"
                     : "error: %s is mounted with write access; please re-run with -l\n",
                name);
        return EX_DATAERR;
    }
    if (device_open(&device, name, 0) != 0) {
        fprintf(stderr, "error: device %s failed to open with error: %s\n", name, strerror(errno));
        return EX_NOINPUT;
    }
    output.summary = open_summary(summary);
    check.device = device.name;
    check.volumes = device.volumes;
    check.bytes = device.bytes;
    code = apfs_check(&device.host, &check, &result);
    if (code == APFS_CHECK_NO_MEMORY)
        fprintf(stderr, "error: out of memory\n");
    device_close(&device);
    if (output.summary != NULL && output.summary != stdout)
        fclose(output.summary);
    return fflush(stdout) == 0 ? code : EX_IOERR;
}
