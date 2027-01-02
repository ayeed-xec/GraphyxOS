// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <stdio.h>
#include <string.h>

#include "surface_state.h"

static unsigned long checks, failures;
#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            if (failures < 20)                                                                     \
                fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);               \
        }                                                                                          \
    } while (0)

static struct surface_page page;
static struct surface_state S;

static void begin(void)
{
    page = (struct surface_page){0};
    surface_state_init(&S, &page);
}

// The lines of windowserver/drawing on a Mac: claims 27, 28 and 30.
static void as_measured(void)
{
    struct surface_holder parent = {0}, child = {0};
    begin();
    CHECK(surface_lock(&S, &parent, false) == SURFACE_OK && page.seed == 1);
    CHECK(surface_unlock(&S, &parent, false) == SURFACE_OK && page.seed == 1);
    CHECK(surface_lock(&S, &parent, true) == SURFACE_OK && page.seed == 1);
    CHECK(surface_lock(&S, &child, false) == SURFACE_OK && page.seed == 2);
    CHECK(surface_unlock(&S, &parent, true) == SURFACE_OK);
    CHECK(surface_unlock(&S, &parent, true) == SURFACE_NOT_PERMITTED);
    CHECK(page.in_use == 0);
    CHECK(surface_right_made(&S) == SURFACE_OK && page.in_use == 1 && page.use_count == 0);
    CHECK(surface_use(&S, &child) == SURFACE_OK && page.use_count == 1);
    surface_right_gone(&S);
    CHECK(page.in_use == 1);
    CHECK(surface_unuse(&S, &parent) == SURFACE_NOT_PERMITTED && page.use_count == 1);
    surface_holder_gone(&S, &child); // it died with a use and a lock
    CHECK(page.in_use == 0 && page.use_count == 0);
}

static void purging(void)
{
    struct surface_holder holder = {0};
    uint32_t before = 9;
    begin();
    CHECK(surface_use(&S, &holder) == SURFACE_OK);
    CHECK(surface_purge(&S, SURFACE_VOLATILE, &before) == SURFACE_NOT_READY && page.purgeable == 0);
    CHECK(surface_unuse(&S, &holder) == SURFACE_OK);
    CHECK(surface_purge(&S, 4, &before) == SURFACE_BAD);
    CHECK(surface_purge(&S, SURFACE_VOLATILE, &before) == SURFACE_OK && before == 0);
    CHECK(surface_use(&S, &holder) == SURFACE_NOT_READY && holder.uses == 0);
    surface_emptied(&S);
    CHECK(surface_purge(&S, SURFACE_KEEP_CURRENT, &before) == SURFACE_OK && before == 2);
    CHECK(surface_purge(&S, SURFACE_NON_VOLATILE, &before) == SURFACE_OK && before == 2);
    surface_emptied(&S);
    CHECK(page.purgeable == 0 && surface_use(&S, &holder) == SURFACE_OK);
}

static void full(void)
{
    struct surface_holder holder = {.uses = INT32_MAX, .read_locks = UINT32_MAX};
    begin();
    page.use_count = INT32_MAX;
    S.rights = UINT32_MAX;
    CHECK(surface_use(&S, &holder) == SURFACE_NO_SPACE && page.use_count == INT32_MAX);
    CHECK(surface_lock(&S, &holder, true) == SURFACE_NO_SPACE);
    CHECK(surface_right_made(&S) == SURFACE_NO_SPACE && S.rights == UINT32_MAX);
}

static uint32_t dice = 1;
static uint32_t roll(uint32_t sides)
{
    dice = dice * 1103515245u + 12345u;
    return (dice >> 16) % sides;
}

// Any order of calls by some clients, against sums that are made anew each time.
static void random_order(void)
{
    enum { HOLDERS = 5 };
    struct surface_holder holders[HOLDERS] = {0};
    uint32_t seed = 0, rights = 0;
    begin();
    for (int i = 0; i < 1000000; i++) {
        struct surface_holder *h = &holders[roll(HOLDERS)];
        const struct surface_holder was = *h;
        const struct surface_page then = page;
        const bool read_only = roll(2) != 0;
        uint32_t before, asked;
        switch (roll(9)) {
        case 0:
            CHECK(surface_lock(&S, h, read_only) == SURFACE_OK);
            seed += !read_only;
            break;
        case 1:
            CHECK((surface_unlock(&S, h, read_only) == SURFACE_OK) ==
                  ((read_only ? was.read_locks : was.write_locks) > 0));
            break;
        case 2:
        case 3:
            CHECK((surface_use(&S, h) == SURFACE_OK) == (then.purgeable == SURFACE_NON_VOLATILE));
            break;
        case 4:
            CHECK((surface_unuse(&S, h) == SURFACE_OK) == (was.uses > 0));
            break;
        case 5:
            CHECK(surface_right_made(&S) == SURFACE_OK);
            rights++;
            break;
        case 6:
            if (rights > 0) {
                surface_right_gone(&S);
                rights--;
            }
            break;
        case 7:
            asked = roll(4);
            if (surface_purge(&S, asked, &before) == SURFACE_OK)
                CHECK(before == then.purgeable &&
                      page.purgeable == (asked == SURFACE_KEEP_CURRENT ? before : asked));
            break;
        default:
            if (roll(4) == 0)
                surface_holder_gone(&S, h);
            else
                surface_emptied(&S);
            break;
        }
        uint32_t uses = 0;
        for (int k = 0; k < HOLDERS; k++)
            uses += holders[k].uses;
        CHECK(page.use_count == uses && page.seed == seed);
        CHECK(page.in_use == (uses > 0 || rights > 0));
        CHECK(uses == 0 || page.purgeable == SURFACE_NON_VOLATILE);
    }
}

int main(void)
{
    as_measured();
    purging();
    full();
    random_order();
    printf("iosurface_state: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
