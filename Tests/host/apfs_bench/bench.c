/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CHUNK (1u << 20)
#define RANDOM_CALLS 500u
#define MAX_FILES 4096

struct file {
    uint64_t id;
    uint64_t size;
    char *path;
};

struct files {
    struct file f[MAX_FILES];
    size_t n;
};

struct samples {
    double *v;
    size_t n;
    size_t cap;
};

struct dev {
    int fd;
    uint32_t block_size;
};

static uint8_t chunk[CHUNK];

static double now_us(void)
{
    return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e3;
}

static void push(struct samples *s, double v)
{
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 1024;
        s->v = realloc(s->v, s->cap * sizeof(double));
        if (s->v == NULL)
            exit(2);
    }
    s->v[s->n++] = v;
}

static int dcmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double pct(struct samples *s, double p)
{
    size_t i;

    if (s->n == 0)
        return 0;
    qsort(s->v, s->n, sizeof(double), dcmp);
    i = (size_t)(p * (double)(s->n - 1) + 0.5);
    return s->v[i];
}

static void report(const char *fixture, const char *side, const char *what, uint64_t bytes,
                   struct samples *runs, struct samples *calls)
{
    double med = pct(runs, 0.5);
    double mbps = med > 0 ? (double)bytes / med : 0;

    printf("%s\t%s\t%s\tbytes=%llu\treps=%zu\trun_med_us=%.1f\trun_p95_us=%.1f\tMB/s=%.1f\t"
           "calls=%zu\tcall_med_us=%.2f\tcall_p95_us=%.2f\n",
           fixture, side, what, (unsigned long long)bytes, runs->n, med, pct(runs, 0.95), mbps,
           calls->n, pct(calls, 0.5), pct(calls, 0.95));
}

static int dev_read(void *d, uint64_t paddr, uint32_t count, void *buf)
{
    struct dev *dv = d;
    size_t len = (size_t)count * dv->block_size;

    if (pread(dv->fd, buf, len, (off_t)(paddr * dv->block_size)) != (ssize_t)len)
        return APFS_ERR_IO;
    return APFS_ERR_OK;
}

static void *dev_alloc(size_t n)
{
    return malloc(n);
}

static void dev_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

static void add_file(struct files *fs, uint64_t id, uint64_t size, const char *path)
{
    if (fs->n == MAX_FILES)
        return;
    fs->f[fs->n].id = id;
    fs->f[fs->n].size = size;
    fs->f[fs->n].path = strdup(path);
    fs->n++;
}

struct walk {
    const struct apfs_volume *vol;
    struct files *fs;
    const char *prefix;
    int depth;
};

static int lib_walk(const struct apfs_volume *vol, uint64_t dir, const char *prefix,
                    struct files *fs, int depth);

static int lib_cb(const uint8_t *name, uint32_t len, const struct apfs_drec *drec, void *arg)
{
    struct walk *w = arg;
    struct apfs_file_info info;
    char path[1024];

    if (apfs_volume_stat(w->vol, drec->file_id, &info) != APFS_ERR_OK)
        return APFS_ERR_OK;
    snprintf(path, sizeof(path), "%s/%.*s", w->prefix, (int)len, (const char *)name);
    if (S_ISREG(info.mode))
        add_file(w->fs, drec->file_id, info.size, path);
    else if (S_ISDIR(info.mode) && w->depth < 32)
        lib_walk(w->vol, drec->file_id, path, w->fs, w->depth + 1);
    return APFS_ERR_OK;
}

static int lib_walk(const struct apfs_volume *vol, uint64_t dir, const char *prefix,
                    struct files *fs, int depth)
{
    struct walk w = {vol, fs, prefix, depth};

    return apfs_volume_listdir(vol, dir, lib_cb, &w);
}

static int lib_open(struct apfs_host *host, struct dev *dv, struct apfs_volume *vol)
{
    static struct apfs_nx nx;
    int rc;

    apfs_volume_close(vol);
    memset(&nx, 0, sizeof(nx));
    memset(vol, 0, sizeof(*vol));
    dv->block_size = 4096;
    rc = apfs_nx_open(host, &nx);
    if (rc != APFS_ERR_OK)
        return rc;
    dv->block_size = nx.block_size;
    return apfs_volume_open(host, &nx, nx.fs_oid[0], vol);
}

static uint64_t lib_read_all(const struct apfs_volume *vol, struct files *fs, struct samples *calls)
{
    uint64_t total = 0;
    size_t i, n;

    for (i = 0; i < fs->n; i++) {
        uint64_t off = 0;
        while (off < fs->f[i].size) {
            double t = now_us();
            n = 0;
            if (apfs_volume_read(vol, fs->f[i].id, off, chunk, CHUNK, &n) != APFS_ERR_OK ||
                n == 0) {
                fprintf(stderr, "read failed: %s\n", fs->f[i].path);
                exit(1);
            }
            push(calls, now_us() - t);
            off += n;
        }
        total += off;
    }
    return total;
}

static size_t largest(struct files *fs)
{
    size_t i, best = 0;

    for (i = 1; i < fs->n; i++)
        if (fs->f[i].size > fs->f[best].size)
            best = i;
    return best;
}

static uint64_t rnd_off(uint64_t size)
{
    if (size <= 4096)
        return 0;
    return ((uint64_t)arc4random() << 32 | arc4random()) % (size - 4096);
}

static int bench_lib(const char *fixture, const char *image, int reps)
{
    struct dev dv;
    struct apfs_host host;
    struct apfs_volume vol;
    struct files *fs = calloc(1, sizeof(*fs));
    struct samples cr = {0}, cc = {0}, wr = {0}, wc = {0}, rr = {0}, rc = {0}, op = {0}, oc = {0};
    uint64_t bytes = 0;
    size_t big, k;
    int r;

    memset(&vol, 0, sizeof(vol));
    dv.fd = open(image, O_RDONLY);
    if (dv.fd < 0 || fs == NULL)
        return 1;
    memset(&host, 0, sizeof(host));
    host.dev = &dv;
    host.read_blocks = dev_read;
    host.alloc = dev_alloc;
    host.free = dev_free;
    if (lib_open(&host, &dv, &vol) != APFS_ERR_OK)
        return 1;
    lib_walk(&vol, 2, "", fs, 0);
    if (fs->n == 0)
        return 1;
    for (r = 0; r < reps; r++) {
        double t = now_us();
        if (lib_open(&host, &dv, &vol) != APFS_ERR_OK)
            return 1;
        push(&oc, now_us() - t);
        bytes = lib_read_all(&vol, fs, &cc);
        push(&cr, now_us() - t);
        t = now_us();
        lib_read_all(&vol, fs, &wc);
        push(&wr, now_us() - t);
    }
    big = largest(fs);
    for (r = 0; r < reps; r++) {
        double t0 = now_us();
        for (k = 0; k < RANDOM_CALLS; k++) {
            double t = now_us();
            size_t n = 0;
            if (apfs_volume_read(&vol, fs->f[big].id, rnd_off(fs->f[big].size), chunk, 4096, &n) !=
                APFS_ERR_OK)
                return 1;
            push(&rc, now_us() - t);
        }
        push(&rr, now_us() - t0);
    }
    push(&op, 0);
    printf("%s\tlibapfs\tfiles=%zu\tlargest=%s\tlargest_size=%llu\n", fixture, fs->n,
           fs->f[big].path, (unsigned long long)fs->f[big].size);
    report(fixture, "libapfs", "open", 0, &oc, &op);
    report(fixture, "libapfs", "cold", bytes, &cr, &cc);
    report(fixture, "libapfs", "warm", bytes, &wr, &wc);
    report(fixture, "libapfs", "rand4k", (uint64_t)RANDOM_CALLS * 4096u, &rr, &rc);
    apfs_volume_close(&vol);
    close(dv.fd);
    return 0;
}

static void os_walk(const char *dir, struct files *fs, int depth)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    struct stat st;
    char path[1024];

    if (d == NULL)
        return;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (lstat(path, &st) != 0)
            continue;
        if (S_ISREG(st.st_mode))
            add_file(fs, 0, (uint64_t)st.st_size, path);
        else if (S_ISDIR(st.st_mode) && depth < 32)
            os_walk(path, fs, depth + 1);
    }
    closedir(d);
}

static uint64_t os_read_all(struct files *fs, struct samples *calls)
{
    uint64_t total = 0;
    size_t i;

    for (i = 0; i < fs->n; i++) {
        int fd = open(fs->f[i].path, O_RDONLY);
        ssize_t n;
        if (fd < 0)
            continue;
        for (;;) {
            double t = now_us();
            n = read(fd, chunk, CHUNK);
            push(calls, now_us() - t);
            if (n <= 0)
                break;
            total += (uint64_t)n;
        }
        close(fd);
    }
    return total;
}

static int bench_os(const char *fixture, const char *mnt, int reps, const char *what)
{
    struct files *fs = calloc(1, sizeof(*fs));
    struct samples xr = {0}, xc = {0}, rr = {0}, rc = {0};
    uint64_t bytes = 0;
    size_t big, k;
    int r, fd;

    if (fs == NULL)
        return 1;
    os_walk(mnt, fs, 0);
    if (fs->n == 0)
        return 1;
    for (r = 0; r < reps; r++) {
        double t = now_us();
        bytes = os_read_all(fs, &xc);
        push(&xr, now_us() - t);
    }
    report(fixture, "macos", what, bytes, &xr, &xc);
    if (strcmp(what, "warm") != 0)
        return 0;
    big = largest(fs);
    fd = open(fs->f[big].path, O_RDONLY);
    if (fd < 0)
        return 1;
    for (r = 0; r < reps; r++) {
        double t0 = now_us();
        for (k = 0; k < RANDOM_CALLS; k++) {
            double t = now_us();
            if (pread(fd, chunk, 4096, (off_t)rnd_off(fs->f[big].size)) < 0)
                return 1;
            push(&rc, now_us() - t);
        }
        push(&rr, now_us() - t0);
    }
    close(fd);
    printf("%s\tmacos\tfiles=%zu\tlargest=%s\tlargest_size=%llu\n", fixture, fs->n, fs->f[big].path,
           (unsigned long long)fs->f[big].size);
    report(fixture, "macos", "rand4k", (uint64_t)RANDOM_CALLS * 4096u, &rr, &rc);
    return 0;
}

static void warm_cpu(void)
{
    double end = now_us() + 300000.0;
    volatile uint64_t x = 0;

    while (now_us() < end)
        x = x + 1;
}

int main(int argc, char **argv)
{
    warm_cpu();
    if (argc == 5 && strcmp(argv[1], "lib") == 0)
        return bench_lib(argv[2], argv[3], atoi(argv[4]));
    if (argc == 6 && strcmp(argv[1], "os") == 0)
        return bench_os(argv[2], argv[3], atoi(argv[4]), argv[5]);
    fprintf(stderr, "usage: bench lib <fixture> <image> <reps>\n"
                    "       bench os <fixture> <mountpoint> <reps> cold|warm\n");
    return 2;
}
