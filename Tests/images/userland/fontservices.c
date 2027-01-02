/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /bin/fontservices of the test root: FontServices.framework reads a font from a file, through
 * mmap as its callers will, and gives the same bits as on the host for every sample.
 */

#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "everywhere.h"

struct mapping {
    void *at;
    size_t size;
    int released;
};

static void unmap(void *context)
{
    struct mapping *const m = context;
    m->released += munmap(m->at, m->size) == 0;
}

static bool write_font(const char *path)
{
    const struct testfont_options options = {.units_per_em = 1000};
    size_t size = 0;
    unsigned char *const bytes = testfont_build(&options, &size);
    const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    const bool written = bytes != NULL && fd >= 0 && write(fd, bytes, size) == (ssize_t)size;

    free(bytes);
    return fd >= 0 && close(fd) == 0 && written;
}

static bool map_font(const char *path, struct mapping *m)
{
    const int fd = open(path, O_RDONLY);
    struct stat info;

    if (fd < 0)
        return false;
    if (fstat(fd, &info) == 0 && info.st_size > 0) {
        m->size = (size_t)info.st_size;
        m->at = mmap(NULL, m->size, PROT_READ, MAP_PRIVATE, fd, 0);
    }
    close(fd);
    return m->at != NULL && m->at != MAP_FAILED;
}

static void check_file(void)
{
    static const char path[] = "/tmp/fontservices.ttf";
    struct mapping m = {0};
    font_source_t source = NULL;
    font_face_t face = NULL;
    struct font_metrics metrics;
    char name[64];
    double box[4] = {0};

    CHECK(write_font(path));
    CHECK(map_font(path, &m));
    if (m.at == NULL || m.at == MAP_FAILED)
        return;
    CHECK(font_source_create(m.at, m.size, unmap, &m, &source) == FONT_OK);
    if (source == NULL)
        return;
    CHECK(font_source_face_count(source) == 1);
    CHECK(font_face_create(source, 0, &face) == FONT_OK);
    font_source_release(source);
    if (face == NULL)
        return;

    font_face_metrics(face, &metrics);
    CHECK(metrics.units_per_em == 1000 && metrics.glyph_count == TESTFONT_GLYPH_COUNT);
    CHECK(metrics.ascent == 800 && metrics.descent == -200 && metrics.leading == 90);
    CHECK(font_face_copy_name(face, 6, name, sizeof(name)) != 0);
    CHECK(strcmp(name, "ProbeSans-Regular") == 0);
    CHECK(font_face_glyph(face, 'A') == TESTFONT_GLYPH_A);

    font_scratch_t scratch = font_scratch_create();
    CHECK(scratch != NULL);
    CHECK(font_face_advance(face, TESTFONT_GLYPH_A, scratch) == 600);
    /* CoreText on a Mac gives the same box at size 1000 (coretext/font:bounding-rect). */
    CHECK(font_face_glyph_box(face, TESTFONT_GLYPH_A, scratch, &box[0], &box[1], &box[2], &box[3]));
    CHECK(box[0] == 50 && box[1] == 0 && box[2] == 550 && box[3] == 700);
    font_scratch_destroy(scratch);

    CHECK(m.released == 0);
    font_face_release(face);
    CHECK(m.released == 1);
    CHECK(unlink(path) == 0);
}

int main(void)
{
    check_file();
    CHECK(samples_answer() == SAMPLES_ANSWER);
    return finish("fontservices");
}
