// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * newvers: stamp the kernel version into a file. xnu's build runs it (as
 * $(NEWVERS)) on a copy of config/version.c.template and on the Info.plist
 * files of the kernel and the System.kext bundles; it replaces the
 * ###KERNEL_...### markers with the version read from $OBJROOT/xnuVersion and
 * with facts about the build.
 *
 * usage: newvers [<file> ...]
 *
 * With no file it prints the values it would stamp.
 *
 * Environment, as xnu's makefiles export it:
 *   SRCROOT, OBJROOT            required
 *   TARGET                      the build directory, default $OBJROOT
 *   CURRENT_KERNEL_CONFIG_LC    "release", "development" ...; default "unknown"
 *   RC_XBS, RC_ProjectNameAndSourceVersion, RC_ProjectBuildVersion
 *   KERNEL_BUILD_DATE           replaces the current date
 *   KERNEL_BUILD_OBJROOT        replaces the derived build path
 *   KERNEL_BUILDER              replaces the name of the user (ours, below)
 *
 * This is our replacement for xnu's config/newvers.pl (perl is not a tool
 * this build may use) and gives the same file contents for the same inputs.
 * Where the script's result depends on perl's rules, the rule is kept and
 * named below. It differs from the script in five places, all deliberate:
 *
 *  - it never asks git for a tag. The script puts "git describe" output into
 *    the build path when the checkout is tagged xnu-<version>; a GRAPHYX
 *    checkout is not, and a version string must not depend on what tags a
 *    clone happens to carry;
 *  - SRCROOT and OBJROOT are compared as paths, where the script uses them
 *    as regular expressions (so that its "." matches any character);
 *  - a version whose third component holds no digit is refused, where the
 *    script stamps whatever its previous pattern match left behind;
 *  - messages are prefixed "newvers:", and a file is replaced only when
 *    every marker has been substituted, by renaming a finished copy over it;
 *  - KERNEL_BUILDER, when set and true to perl, is the builder instead of the
 *    user's name, as KERNEL_BUILD_DATE and KERNEL_BUILD_OBJROOT replace their
 *    values in the script: a version string must not depend on the account
 *    that ran the build, and ours says which project built the kernel.
 */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

__attribute__((noreturn, format(printf, 1, 2))) static void die(const char *format, ...)
{
    va_list args;
    fputs("newvers: ", stderr);
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    exit(1);
}

static void *must(void *memory)
{
    if (memory == NULL) {
        die("out of memory");
    }
    return memory;
}

/* printf into a new string. */
__attribute__((format(printf, 1, 2))) static char *text(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int size = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (size < 0) {
        die("cannot format a string");
    }
    char *result = must(malloc((size_t)size + 1));
    va_start(args, format);
    vsnprintf(result, (size_t)size + 1, format, args);
    va_end(args);
    return result;
}

/* What perl takes for false in a string: nothing, the empty string and "0". */
static bool is_false(const char *value)
{
    return value == NULL || value[0] == '\0' || strcmp(value, "0") == 0;
}

/* A copy without trailing slashes (the script's s,/+$,,). */
static char *without_trailing_slashes(const char *path)
{
    size_t size = strlen(path);
    /* "$" also matches before a final newline; a path does not end in one. */
    while (size > 0 && path[size - 1] == '/') {
        size--;
    }
    char *copy = must(malloc(size + 1));
    memcpy(copy, path, size);
    copy[size] = '\0';
    return copy;
}

/* The part after the last slash (File::Basename on a path that ends in no
 * slash). */
static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

/* If `path` is `root` followed by a slash, what comes after that slash. */
static const char *below(const char *path, const char *root)
{
    size_t size = strlen(root);
    if (strncmp(path, root, size) == 0 && path[size] == '/') {
        return path + size + 1;
    }
    return NULL;
}

struct file {
    char *data;
    size_t size;
};

static bool read_file(const char *path, struct file *file)
{
    FILE *in = fopen(path, "rb");
    size_t capacity = 4096;
    if (in == NULL) {
        return false;
    }
    file->data = must(malloc(capacity));
    file->size = 0;
    for (;;) {
        if (file->size == capacity) {
            capacity *= 2;
            file->data = must(realloc(file->data, capacity));
        }
        size_t got = fread(file->data + file->size, 1, capacity - file->size, in);
        file->size += got;
        if (got == 0) {
            break;
        }
    }
    bool ok = ferror(in) == 0;
    fclose(in);
    return ok;
}

/* Replaces every occurrence of `marker`; returns how many there were. */
static unsigned substitute(struct file *file, const char *marker, const char *value)
{
    size_t marker_size = strlen(marker);
    size_t value_size = strlen(value);
    unsigned count = 0;
    for (size_t i = 0; i + marker_size <= file->size; i++) {
        if (memcmp(file->data + i, marker, marker_size) == 0) {
            count++;
            i += marker_size - 1;
        }
    }
    if (count == 0) {
        return 0;
    }
    size_t size = file->size - count * marker_size + count * value_size;
    char *data = must(malloc(size + 1));
    size_t out = 0;
    size_t i = 0;
    while (i < file->size) {
        if (i + marker_size <= file->size && memcmp(file->data + i, marker, marker_size) == 0) {
            memcpy(data + out, value, value_size);
            out += value_size;
            i += marker_size;
        }
        else {
            data[out++] = file->data[i++];
        }
    }
    free(file->data);
    file->data = data;
    file->size = size;
    return count;
}

/* Writes a finished copy beside the file and renames it over the file, so
 * that a reader, or a second newvers run by a parallel make, never sees half
 * of one. The copy keeps the file's permission bits. */
static void replace_file(const char *path, const struct file *file)
{
    struct stat st;
    char temporary[PATH_MAX];
    int n = snprintf(temporary, sizeof(temporary), "%s.XXXXXX", path);
    if (n < 0 || (size_t)n >= sizeof(temporary) || stat(path, &st) < 0) {
        die("Can't write file \"%s\"", path);
    }
    int fd = mkstemp(temporary);
    if (fd < 0) {
        die("Can't write file \"%s\": %s", path, strerror(errno));
    }
    size_t done = 0;
    while (done < file->size) {
        ssize_t put = write(fd, file->data + done, file->size - done);
        if (put < 0) {
            int saved = errno;
            unlink(temporary);
            die("Can't write file \"%s\": %s", path, strerror(saved));
        }
        done += (size_t)put;
    }
    if (fchmod(fd, st.st_mode & 07777) < 0 || close(fd) < 0 || rename(temporary, path) < 0) {
        int saved = errno;
        unlink(temporary);
        die("Can't write file \"%s\": %s", path, strerror(saved));
    }
}

/* The current time as date(1) prints it in the C locale. */
static char *current_date(void)
{
    char buffer[128];
    time_t now = time(NULL);
    struct tm local;
    if (localtime_r(&now, &local) == NULL ||
        strftime(buffer, sizeof(buffer), "%a %b %e %H:%M:%S %Z %Y", &local) == 0) {
        die("cannot format the current date");
    }
    return text("%s", buffer);
}

/* The name of the user the build runs as, as whoami(1) prints it; empty when
 * the user has no name, which is what the script ends up with as well. */
static const char *current_user(void)
{
    const struct passwd *entry = getpwuid(geteuid());
    return entry != NULL ? must(strdup(entry->pw_name)) : "";
}

struct version {
    char *raw;
    const char *major;
    const char *minor;
    char *variant;
    const char *revision;
    const char *stage_name;
    const char *prerelease_level;
    char *short_form;
    char *long_form;
};

/* The script's split /\./: the fields between dots, without trailing empty
 * ones; the fourth and later are not used. */
static void split_version(char *line, const char *fields[3])
{
    size_t count = 0;
    char *field = line;
    fields[0] = fields[1] = fields[2] = "";
    while (count < 3) {
        char *dot = strchr(field, '.');
        if (dot != NULL) {
            *dot = '\0';
        }
        fields[count++] = field;
        if (dot == NULL) {
            break;
        }
        field = dot + 1;
    }
}

static struct version read_version(const char *path)
{
    struct version v = {0};
    struct file file;
    if (!read_file(path, &file)) {
        die("Can't read file \"%s\"", path);
    }
    /* The first line; a file that starts with a newline has an empty one. */
    size_t line = 0;
    while (line < file.size && file.data[line] != '\n') {
        if (file.data[line] == '\0') {
            die("Invalid xnuVersion in \"%s\": it holds a NUL character", path);
        }
        line++;
    }
    v.raw = must(malloc(line + 1));
    memcpy(v.raw, file.data, line);
    v.raw[line] = '\0';
    free(file.data);

    const char *fields[3];
    char *copy = must(strdup(v.raw));
    split_version(copy, fields);
    v.major = fields[0];
    if (is_false(v.major)) {
        die("Invalid xnuVersion \"%s\"!!! ", v.raw);
    }
    v.minor = is_false(fields[1]) ? "0" : fields[1];
    v.variant = must(strdup(is_false(fields[2]) ? "0" : fields[2]));
    for (char *c = v.variant; *c != '\0'; c++) {
        if (*c >= 'A' && *c <= 'Z') {
            *c = (char)(*c - 'A' + 'a');
        }
    }

    /* The script's m/(\d+)((?:d|a|b|r|fc)?)(\d*)/: the first run of digits
     * anywhere in the variant, a stage letter if one follows, and the digits
     * after that. */
    const char *digits = v.variant + strcspn(v.variant, "0123456789");
    if (*digits == '\0') {
        die("Invalid xnuVersion \"%s\": \"%s\" holds no revision number", v.raw, v.variant);
    }
    size_t revision_size = strspn(digits, "0123456789");
    const char *rest = digits + revision_size;
    char stage = 'r';
    if (*rest == 'd' || *rest == 'a' || *rest == 'b' || *rest == 'r') {
        stage = *rest;
        rest++;
    }
    else if (rest[0] == 'f' && rest[1] == 'c') {
        /* "fc", final candidate, counts as a release. */
        rest += 2;
    }
    size_t level_size = strspn(rest, "0123456789");
    char *revision = text("%.*s", (int)revision_size, digits);
    char *level = text("%.*s", (int)level_size, rest);
    v.revision = is_false(revision) ? "0" : revision;
    v.prerelease_level = is_false(level) ? "0" : level;
    v.stage_name = stage == 'd'   ? "VERSION_STAGE_DEV"
                   : stage == 'a' ? "VERSION_STAGE_ALPHA"
                   : stage == 'b' ? "VERSION_STAGE_BETA"
                                  : "VERSION_STAGE_RELEASE";

    v.short_form = text("%s.%s.%s", v.major, v.minor, v.revision);
    /* The level counts as a number here: "00" is zero. */
    bool level_is_zero = strspn(v.prerelease_level, "0") == strlen(v.prerelease_level);
    if (stage != 'r' || !level_is_zero) {
        v.long_form = text("%s%c%s", v.short_form, stage, v.prerelease_level);
    }
    else {
        v.long_form = v.short_form;
    }
    return v;
}

int main(int argc, char *argv[])
{
    const char *srcroot_env = getenv("SRCROOT");
    const char *objroot_env = getenv("OBJROOT");
    if (srcroot_env == NULL) {
        die("SRCROOT not defined");
    }
    if (objroot_env == NULL) {
        die("OBJROOT not defined");
    }

    /* The script reads "$OBJROOT/xnuVersion", or "xnuVersion" in the current
     * directory when OBJROOT is false to perl. */
    char *version_path =
        is_false(objroot_env) ? text("xnuVersion") : text("%s/xnuVersion", objroot_env);
    char *srcroot = without_trailing_slashes(srcroot_env);
    char *objroot = without_trailing_slashes(objroot_env);
    const char *target_env = getenv("TARGET");
    char *objpath = without_trailing_slashes(is_false(target_env) ? objroot_env : target_env);

    const char *config = getenv("CURRENT_KERNEL_CONFIG_LC");
    if (config == NULL) {
        config = "unknown";
    }
    const char *rc_string = NULL;
    if (getenv("RC_XBS") != NULL) {
        const char *name = getenv("RC_ProjectNameAndSourceVersion");
        const char *build = getenv("RC_ProjectBuildVersion");
        rc_string = text("%s~%s", name != NULL ? name : "", build != NULL ? build : "");
    }

    /* The build path the kernel reports: the build directory relative to the
     * source tree, or else to OBJROOT, under the name of that root. */
    const char *build_objroot = objroot;
    const char *rest = below(objpath, srcroot);
    if (rest != NULL) {
        build_objroot = text("%s/%s", base_name(srcroot), rest);
    }
    else if ((rest = below(objpath, objroot)) != NULL) {
        build_objroot = text("%s/%s", rc_string != NULL ? rc_string : base_name(objroot), rest);
    }

    struct version v = read_version(version_path);

    const char *date_env = getenv("KERNEL_BUILD_DATE");
    const char *objroot_override = getenv("KERNEL_BUILD_OBJROOT");
    const char *build_date = is_false(date_env) ? current_date() : date_env;
    if (!is_false(objroot_override)) {
        build_objroot = objroot_override;
    }
    const char *builder_env = getenv("KERNEL_BUILDER");
    const char *builder = is_false(builder_env) ? current_user() : builder_env;

    /* In the script's order, which matters when a value holds a marker. */
    const struct {
        const char *marker;
        const char *value;
    } stamps[] = {
        {"###KERNEL_VERSION_LONG###", v.long_form},
        {"###KERNEL_VERSION_SHORT###", v.short_form},
        {"###KERNEL_VERSION_MAJOR###", v.major},
        {"###KERNEL_VERSION_MINOR###", v.minor},
        {"###KERNEL_VERSION_VARIANT###", v.variant},
        {"###KERNEL_VERSION_REVISION###", v.revision},
        {"###KERNEL_VERSION_STAGE###", v.stage_name},
        {"###KERNEL_VERSION_PRERELEASE_LEVEL###", v.prerelease_level},
        {"###KERNEL_BUILD_CONFIG###", config},
        {"###KERNEL_BUILDER###", builder},
        {"###KERNEL_BUILD_OBJROOT###", build_objroot},
        {"###KERNEL_BUILD_DATE###", build_date},
    };
    size_t stamp_count = sizeof(stamps) / sizeof(stamps[0]);

    for (int i = 1; i < argc; i++) {
        struct file file;
        printf("newvers: Stamping version \"%s\" into \"%s\" ...", v.long_form, argv[i]);
        fflush(stdout);
        if (!read_file(argv[i], &file)) {
            fputc('\n', stdout);
            fflush(stdout);
            die("Can't read file \"%s\"", argv[i]);
        }
        unsigned count = 0;
        for (size_t s = 0; s < stamp_count; s++) {
            count += substitute(&file, stamps[s].marker, stamps[s].value);
        }
        printf(" %u replacements\n", count);
        replace_file(argv[i], &file);
        free(file.data);
    }

    if (argc == 1) {
        printf("newvers: read version \"%s\" from \"%s\"\n", v.raw, version_path);
        for (size_t s = 0; s < stamp_count; s++) {
            printf("newvers: %s = %s\n", stamps[s].marker, stamps[s].value);
        }
    }
    if (fflush(stdout) != 0) {
        die("cannot write standard output");
    }
    return 0;
}
