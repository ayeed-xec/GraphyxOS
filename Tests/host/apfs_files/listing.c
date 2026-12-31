/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What an image holds, as text, and whether a mounted volume holds the same. */

#include "listing.h"

#include <apfs/apfs.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#define LINE 8192

static uint64_t sum(uint64_t h, const uint8_t *p, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++)
        h = (h ^ p[i]) * 0x100000001b3u;
    return h;
}

#define START 0xcbf29ce484222325u

/* The path of a name, from the root down. */
static void path_of(const struct model *m, int at, char *path, size_t cap)
{
    char rest[LINE] = "";

    for (;;) {
        const struct model_name *n = &m->name[at];
        char whole[LINE];
        int i;

        if (snprintf(whole, sizeof(whole), "%.*s%s%s", (int)n->len, (const char *)n->name,
                     rest[0] != '\0' ? "/" : "", rest) >= LINE)
            exit(2);
        memcpy(rest, whole, sizeof(rest));
        if (n->dir == 0)
            break;
        for (i = 0; m->name[i].node != n->dir; i++)
            ;
        at = i;
    }
    snprintf(path, cap, "%s", rest);
}

/* macOS shows a file as hidden too when its Finder information says that it is invisible, without
 * a flag in the inode (probes H.4). */
static uint32_t shown_flags(const struct model_node *n)
{
    uint32_t k;

    for (k = 0; k < MODEL_ATTRIBUTES; k++) {
        if (strcmp(model_attribute_names[k], "com.apple.FinderInfo") == 0 &&
            n->attribute[k].exists && n->attribute[k].len == 32 &&
            (n->attribute[k].value[8] & 0x40) != 0)
            return n->flags | 0x8000u;
    }
    return n->flags;
}

int listing_write(const struct model *m, const char *to)
{
    FILE *f = fopen(to, "wx");
    int i;

    if (f == NULL) {
        perror(to);
        return 1;
    }
    for (i = 0; i < (int)MODEL_NAMES; i++) {
        const struct model_node *n;
        const uint8_t *data;
        char path[LINE];
        uint32_t k;

        if (m->name[i].node < 0)
            continue;
        n = &m->node[m->name[i].node];
        path_of(m, i, path, sizeof(path));
        data = n->kind == 10 ? (const uint8_t *)n->target : n->data;
        fprintf(f, "%o %u %llu %x %llu %llu %llu %llx", n->mode, n->links,
                (unsigned long long)n->ino, shown_flags(n), (unsigned long long)n->size,
                (unsigned long long)n->mod_time, (unsigned long long)n->create_time,
                (unsigned long long)sum(START, data, (size_t)n->size));
        for (k = 0; k < MODEL_ATTRIBUTES; k++) {
            if (n->attribute[k].exists)
                fprintf(f, " %u:%llx", n->attribute[k].len,
                        (unsigned long long)sum(START, n->attribute[k].value, n->attribute[k].len));
            else
                fprintf(f, " -");
        }
        fprintf(f, " %s\n", path);
    }
    return fclose(f) != 0;
}

static ssize_t read_attribute(const char *path, const char *name, void *buf, size_t cap)
{
#ifdef __APPLE__
    return getxattr(path, name, buf, cap, 0, XATTR_NOFOLLOW);
#else
    return lgetxattr(path, name, buf, cap);
#endif
}

static int differs(const char *path, const char *what)
{
    printf("%s: its %s\n", path, what);
    return 1;
}

static int compare_contents(const char *path, uint64_t size, uint64_t want)
{
    static uint8_t buf[65536];
    const int fd = open(path, O_RDONLY);
    uint64_t h = START;
    uint64_t all = 0;
    ssize_t n;

    if (fd < 0) {
        printf("%s: %s\n", path, strerror(errno));
        return 1;
    }
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        h = sum(h, buf, (size_t)n);
        all += (uint64_t)n;
    }
    close(fd);
    return n < 0 || all != size || h != want ? differs(path, "contents") : 0;
}

/* One line. The owner is not looked at: a disk image is mounted without owners. */
static int compare_line(const char *root, char *line)
{
    static uint8_t value[1u << 20];
    unsigned long long ino;
    unsigned long long size;
    unsigned long long modified;
    unsigned long long made;
    unsigned long long hash;
    unsigned int mode;
    unsigned int links;
    unsigned int flags;
    char path[LINE + 256];
    char *word[MODEL_ATTRIBUTES];
    struct stat st;
    char *p;
    int at = 0;
    int bad = 0;
    uint32_t i;

    line[strcspn(line, "\n")] = '\0';
    if (sscanf(line, "%o %u %llu %x %llu %llu %llu %llx %n", &mode, &links, &ino, &flags, &size,
               &modified, &made, &hash, &at) != 8)
        return differs(line, "line");
    p = line + at;
    for (i = 0; i < MODEL_ATTRIBUTES; i++) {
        word[i] = p;
        p = strchr(p, ' ');
        if (p == NULL)
            return differs(line, "line");
        *p++ = '\0';
    }
    snprintf(path, sizeof(path), "%s/%s", root, p);
    if (lstat(path, &st) != 0) {
        printf("%s: %s\n", path, strerror(errno));
        return 1;
    }
    if (st.st_mode != mode)
        bad |= differs(path, "mode");
    if (st.st_ino != ino)
        bad |= differs(path, "number");
    if (!S_ISDIR(st.st_mode) && st.st_nlink != links)
        bad |= differs(path, "links");
#ifdef __APPLE__
    if (st.st_flags != flags) {
        printf("%s: flags %x instead of %x\n", path, st.st_flags, flags);
        bad = 1;
    }
    if ((uint64_t)st.st_mtimespec.tv_sec * 1000000000u + (uint64_t)st.st_mtimespec.tv_nsec !=
        modified)
        bad |= differs(path, "time");
    if ((uint64_t)st.st_birthtimespec.tv_sec * 1000000000u +
            (uint64_t)st.st_birthtimespec.tv_nsec !=
        made)
        bad |= differs(path, "time of birth");
#endif
    if (S_ISLNK(st.st_mode)) {
        const ssize_t n = readlink(path, (char *)value, sizeof(value));

        if (n < 0 || (uint64_t)n != size || sum(START, value, (size_t)n) != hash)
            bad |= differs(path, "target");
    }
    if (S_ISREG(st.st_mode))
        bad |= compare_contents(path, size, hash);
    for (i = 0; i < MODEL_ATTRIBUTES; i++) {
        const ssize_t n = read_attribute(path, model_attribute_names[i], value, sizeof(value));
        char is[64] = "-";

        if (n >= 0)
            snprintf(is, sizeof(is), "%zd:%llx", n,
                     (unsigned long long)sum(START, value, (size_t)n));
        /* macOS does not show a resource fork without contents (probes H.4). */
        if (strcmp(is, word[i]) != 0 && !(n < 0 && strncmp(word[i], "0:", 2) == 0))
            bad |= differs(path, model_attribute_names[i]);
    }
    return bad;
}

int listing_compare(const char *from, const char *root)
{
    static char line[LINE + 1024];
    FILE *f = fopen(from, "r");
    long n = 0;
    long bad = 0;

    if (f == NULL) {
        perror(from);
        return 1;
    }
    for (; fgets(line, sizeof(line), f) != NULL; n++)
        bad += compare_line(root, line);
    fclose(f);
    printf("files compare: %ld names, %ld differ\n", n, bad);
    return n == 0 || bad != 0;
}
