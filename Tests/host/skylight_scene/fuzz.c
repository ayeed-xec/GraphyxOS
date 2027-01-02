// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Fuzzes the window scene against a simple cell model on a 12x12 grid: order, owners,
// damage that may be too large but never too small, exact visibility below the cover
// limit, releases, displays, numbers and allocation failures.

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ws_region.h"
#include "ws_scene.h"

static unsigned long alloc_calls;
static unsigned long alloc_fail_at = ~0UL;

static void *test_malloc(size_t size);
static void *test_realloc(void *ptr, size_t size);

#define malloc test_malloc
#define realloc test_realloc
#include "ws_book.c"
#include "ws_cover.c"
#include "ws_region.c"
#include "ws_scene.c"
#undef malloc
#undef realloc

static void *test_malloc(size_t size)
{
    unsigned long call = alloc_calls++;
    if (call == alloc_fail_at)
        return NULL;
    return malloc(size);
}

static void *test_realloc(void *ptr, size_t size)
{
    unsigned long call = alloc_calls++;
    if (call == alloc_fail_at)
        return NULL;
    return realloc(ptr, size);
}

// All that a display of a round can reach: a display outside the grid would show windows that the
// model takes for hidden.
#define GW 12
#define GH 12
#define MAXW 8
#define MAXREL 128

static void fail(const char *what, int line)
{
    fprintf(stderr, "skylight_scene-fuzz: %s at %d\n", what, line);
    exit(1);
}

#define REQUIRE(cond)                                                                              \
    do {                                                                                           \
        if (!(cond))                                                                               \
            fail(#cond, __LINE__);                                                                 \
    } while (0)

struct mwin {
    ws_window_id id;
    ws_client_id client;
    struct ws_rect bounds;
    int32_t level;
    float alpha;
    uint32_t flags;
    uint32_t surface;
    uint32_t sw;
    uint32_t sh;
    bool on_screen;
    bool was_on_screen;
    bool visible;
    bool reported;
};

struct rel {
    ws_client_id client;
    uint32_t surface;
};

struct model {
    struct ws_scene *s;
    uint32_t epoch;
    uint32_t next_count;
    struct mwin w[MAXW];
    size_t nw;
    ws_window_id order[MAXW];
    size_t no;
    bool need[GW][GH];
    struct rel pending[MAXREL];
    size_t np;
    struct rel cand[MAXREL];
    size_t nc;
    ws_window_id dead[MAXW];
    size_t nd;
};

static int mfind(const struct model *m, ws_window_id id)
{
    for (size_t i = 0; i < m->nw; i++)
        if (m->w[i].id == id)
            return (int)i;
    return -1;
}

static int opos(const struct model *m, ws_window_id id)
{
    for (size_t i = 0; i < m->no; i++)
        if (m->order[i] == id)
            return (int)i;
    return -1;
}

static bool cell_in_displays(const struct ws_scene *s, int x, int y)
{
    for (size_t i = 0; i < s->display_count; i++) {
        if (ws_rect_contains(s->displays[i], x + 0.5, y + 0.5))
            return true;
    }
    return false;
}

static void need_rect(struct model *m, struct ws_rect r)
{
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++)
            if (ws_rect_contains(r, x + 0.5, y + 0.5))
                m->need[y][x] = true;
}

static void need_whole(struct model *m, struct ws_rect r, bool shadow)
{
    if (ws_rect_empty(r))
        return;
    need_rect(m, r);
    if (shadow) {
        struct ws_rect grown = {r.x - WS_SHADOW_MARGIN, r.y - WS_SHADOW_MARGIN,
                                r.width + 2 * WS_SHADOW_MARGIN, r.height + 2 * WS_SHADOW_MARGIN};
        need_rect(m, grown);
    }
}

static bool in_use(const struct model *m, ws_client_id client, uint32_t surface)
{
    if (surface == 0)
        return false;
    for (size_t i = 0; i < m->nw; i++)
        if (m->w[i].client == client && m->w[i].surface == surface)
            return true;
    return false;
}

static void withdraw_pending(struct model *m, ws_client_id client, uint32_t surface)
{
    size_t j = 0;
    for (size_t i = 0; i < m->np; i++) {
        if (m->pending[i].client == client && m->pending[i].surface == surface)
            continue;
        m->pending[j++] = m->pending[i];
    }
    m->np = j;
}

static void withdraw_cand(struct model *m, ws_client_id client, uint32_t surface)
{
    size_t j = 0;
    for (size_t i = 0; i < m->nc; i++) {
        if (m->cand[i].client == client && m->cand[i].surface == surface)
            continue;
        m->cand[j++] = m->cand[i];
    }
    m->nc = j;
}

static void add_cand(struct model *m, ws_client_id client, uint32_t surface)
{
    if (surface == 0)
        return;
    for (size_t i = 0; i < m->nc; i++)
        if (m->cand[i].client == client && m->cand[i].surface == surface)
            return;
    if (m->nc < MAXREL)
        m->cand[m->nc++] = (struct rel){client, surface};
}

static void finalize(struct model *m)
{
    for (size_t i = 0; i < m->nc; i++) {
        struct rel r = m->cand[i];
        if (in_use(m, r.client, r.surface))
            continue;
        bool already = false;
        for (size_t j = 0; j < m->np; j++)
            if (m->pending[j].client == r.client && m->pending[j].surface == r.surface)
                already = true;
        if (!already && m->np < MAXREL)
            m->pending[m->np++] = r;
    }
    m->nc = 0;
}

static void shown_order(const struct model *m, ws_window_id *out, size_t *count)
{
    size_t n = m->no;
    for (size_t i = 0; i < n; i++)
        out[i] = m->order[i];
    // Stable sort by level, high first, like ws_scene.
    for (size_t i = 1; i < n; i++) {
        ws_window_id cur = out[i];
        int32_t level = m->w[mfind(m, cur)].level;
        size_t j = i;
        while (j > 0 && m->w[mfind(m, out[j - 1])].level < level) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = cur;
    }
    *count = n;
}

// What a frame does: visibility is found, and then its reports are taken.
static bool next_visibility(struct ws_scene *s, ws_window_id *window, bool *visible)
{
    ws_scene_update_visibility(s);
    return ws_scene_next_visibility(s, window, visible);
}

static void recompute_visible(struct model *m)
{
    bool cov[GW][GH];
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++)
            cov[y][x] = cell_in_displays(m->s, x, y);
    for (size_t i = 0; i < m->nw; i++)
        m->w[i].visible = false;
    ws_window_id shown[MAXW];
    size_t n = 0;
    shown_order(m, shown, &n);
    for (size_t k = 0; k < n; k++) {
        int wi = mfind(m, shown[k]);
        if (wi < 0)
            continue;
        struct mwin *w = &m->w[wi];
        bool hit = false;
        for (int y = 0; y < GH; y++)
            for (int x = 0; x < GW; x++)
                if (cov[y][x] && ws_rect_contains(w->bounds, x + 0.5, y + 0.5))
                    hit = true;
        w->visible = hit;
        if ((w->flags & WS_WINDOW_OPAQUE) != 0 && w->alpha == 1.0f && w->surface != 0) {
            for (int y = 0; y < GH; y++)
                for (int x = 0; x < GW; x++)
                    if (ws_rect_contains(w->bounds, x + 0.5, y + 0.5))
                        cov[y][x] = false;
        }
    }
}

static uint32_t rng_state;

static uint32_t rnd(void)
{
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

static uint32_t pick(uint32_t n)
{
    return n == 0 ? 0 : rnd() % n;
}

static struct ws_op mkop(uint16_t kind, ws_window_id id)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = kind;
    op.window = id;
    return op;
}

// Applies ops to the model copy; false when the commit must fail at *failed.
static bool model_ops(struct model *m, ws_client_id client, const struct ws_op *ops, size_t n,
                      enum ws_status *st, size_t *failed)
{
    for (size_t i = 0; i < n; i++) {
        const struct ws_op *op = &ops[i];
        if (op->kind < WS_OP_SET_BOUNDS || op->kind > WS_OP_DESTROY) {
            *st = WS_ERR_INVALID;
            *failed = i;
            return false;
        }
        int wi = mfind(m, op->window);
        if (wi < 0) {
            *st = WS_ERR_NOT_FOUND;
            *failed = i;
            return false;
        }
        struct mwin *w = &m->w[wi];
        if (w->client != client) {
            *st = WS_ERR_NOT_OWNER;
            *failed = i;
            return false;
        }
        switch (op->kind) {
        case WS_OP_SET_BOUNDS: {
            if (!ws_rect_valid(op->u.bounds)) {
                *st = WS_ERR_INVALID;
                *failed = i;
                return false;
            }
            struct ws_rect nb = op->u.bounds;
            if (memcmp(&nb, &w->bounds, sizeof nb) != 0) {
                if (w->on_screen) {
                    bool shadow = (w->flags & WS_WINDOW_SHADOW) != 0;
                    need_whole(m, w->bounds, shadow);
                    need_whole(m, nb, shadow);
                }
                w->bounds = nb;
            }
            break;
        }
        case WS_OP_SET_LEVEL:
            if (op->u.level != w->level) {
                if (w->on_screen) {
                    if ((w->flags & WS_WINDOW_SHADOW) != 0)
                        need_whole(m, w->bounds, true);
                    else
                        need_whole(m, w->bounds, false);
                }
                w->level = op->u.level;
            }
            break;
        case WS_OP_SET_ALPHA: {
            if (!isfinite(op->u.alpha)) {
                *st = WS_ERR_INVALID;
                *failed = i;
                return false;
            }
            float a = op->u.alpha;
            if (a > 1.0f)
                a = 1.0f;
            if (a < 0.0f)
                a = 0.0f;
            if (a != w->alpha) {
                if (w->on_screen)
                    need_whole(m, w->bounds, (w->flags & WS_WINDOW_SHADOW) != 0);
                w->alpha = a;
            }
            break;
        }
        case WS_OP_SET_FLAGS: {
            if ((op->u.flags & ~(uint32_t)WS_WINDOW_FLAGS_ALL) != 0) {
                *st = WS_ERR_INVALID;
                *failed = i;
                return false;
            }
            if (op->u.flags != w->flags) {
                bool shadow = ((w->flags | op->u.flags) & WS_WINDOW_SHADOW) != 0;
                if (w->on_screen)
                    need_whole(m, w->bounds, shadow);
                w->flags = op->u.flags;
            }
            break;
        }
        case WS_OP_ORDER: {
            uint32_t place = op->u.order.place;
            ws_window_id rel = op->u.order.relative;
            if (place != WS_PLACE_OUT && place != WS_PLACE_ABOVE && place != WS_PLACE_BELOW) {
                *st = WS_ERR_INVALID;
                *failed = i;
                return false;
            }
            if (place == WS_PLACE_OUT && rel != 0) {
                *st = WS_ERR_INVALID;
                *failed = i;
                return false;
            }
            if (rel == w->id) {
                *st = WS_ERR_INVALID;
                *failed = i;
                return false;
            }
            if (rel != 0) {
                int ri = mfind(m, rel);
                if (ri >= 0 && m->w[ri].client == client) {
                    if (!m->w[ri].on_screen) {
                        *st = WS_ERR_INVALID;
                        *failed = i;
                        return false;
                    }
                }
                else if (ri < 0 || !m->w[ri].on_screen) {
                    rel = 0;
                }
            }
            bool shadow = (w->flags & WS_WINDOW_SHADOW) != 0;
            if (place == WS_PLACE_OUT) {
                if (!w->on_screen)
                    break;
                int pos = opos(m, w->id);
                memmove(&m->order[pos], &m->order[pos + 1],
                        (m->no - (size_t)pos - 1) * sizeof m->order[0]);
                m->no--;
                w->on_screen = false;
                need_whole(m, w->bounds, shadow);
                break;
            }
            int old_pos = -1;
            if (w->on_screen) {
                old_pos = opos(m, w->id);
                memmove(&m->order[old_pos], &m->order[old_pos + 1],
                        (m->no - (size_t)old_pos - 1) * sizeof m->order[0]);
                m->no--;
            }
            size_t pos;
            if (rel == 0) {
                pos = place == WS_PLACE_ABOVE ? 0 : m->no;
            }
            else {
                int rp = opos(m, rel);
                pos = rp < 0 ? (place == WS_PLACE_ABOVE ? 0 : m->no)
                             : (place == WS_PLACE_ABOVE ? (size_t)rp : (size_t)rp + 1);
            }
            memmove(&m->order[pos + 1], &m->order[pos], (m->no - pos) * sizeof m->order[0]);
            m->order[pos] = w->id;
            m->no++;
            w->on_screen = true;
            w->was_on_screen = true;
            if (!w->on_screen || old_pos < 0 || pos != (size_t)old_pos)
                need_whole(m, w->bounds, shadow);
            break;
        }
        case WS_OP_SET_SURFACE: {
            uint32_t surface = op->u.contents.surface;
            uint32_t width = op->u.contents.width;
            uint32_t height = op->u.contents.height;
            struct ws_rect dmg = op->u.contents.damage;
            if (surface == 0) {
                if (width != 0 || height != 0 || dmg.x != 0 || dmg.y != 0 || dmg.width != 0 ||
                    dmg.height != 0) {
                    *st = WS_ERR_INVALID;
                    *failed = i;
                    return false;
                }
            }
            else {
                if (width == 0 || height == 0) {
                    *st = WS_ERR_INVALID;
                    *failed = i;
                    return false;
                }
                if (dmg.width < 0 || dmg.height < 0) {
                    *st = WS_ERR_INVALID;
                    *failed = i;
                    return false;
                }
                if (dmg.width > 0 && dmg.height > 0) {
                    int64_t right = (int64_t)dmg.x + dmg.width;
                    int64_t bottom = (int64_t)dmg.y + dmg.height;
                    if (dmg.x < 0 || dmg.y < 0 || right > (int64_t)width ||
                        bottom > (int64_t)height) {
                        *st = WS_ERR_INVALID;
                        *failed = i;
                        return false;
                    }
                }
            }
            uint32_t old_surface = w->surface;
            uint32_t old_sw = w->sw;
            uint32_t old_sh = w->sh;
            bool old_has = old_surface != 0;
            bool new_has = surface != 0;
            if (!old_has && !new_has)
                break;
            bool size_changed = old_sw != width || old_sh != height;
            if (!old_has && !new_has)
                break;
            if (!old_has || !new_has || size_changed) {
                bool shadow = old_has != new_has && (w->flags & WS_WINDOW_SHADOW) != 0;
                if (w->on_screen)
                    need_whole(m, w->bounds, shadow);
            }
            else if (w->on_screen && dmg.width > 0 && dmg.height > 0 && w->bounds.width > 0 &&
                     w->bounds.height > 0) {
                int64_t bw = w->bounds.width, bh = w->bounds.height;
                int64_t x0 = (int64_t)dmg.x * bw / width;
                int64_t x1 = ((int64_t)dmg.x + dmg.width) * bw + width - 1;
                x1 /= width;
                int64_t y0 = (int64_t)dmg.y * bh / height;
                int64_t y1 = ((int64_t)dmg.y + dmg.height) * bh + height - 1;
                y1 /= height;
                struct ws_rect mapped = {(int)(w->bounds.x + x0), (int)(w->bounds.y + y0),
                                         (int)(x1 - x0), (int)(y1 - y0)};
                need_rect(m, mapped);
            }
            w->surface = surface;
            w->sw = width;
            w->sh = height;
            if (old_surface != 0 && old_surface != surface && !in_use(m, client, old_surface))
                add_cand(m, client, old_surface);
            if (surface != 0) {
                withdraw_pending(m, client, surface);
                withdraw_cand(m, client, surface);
            }
            break;
        }
        case WS_OP_DESTROY: {
            if (w->on_screen)
                need_whole(m, w->bounds, (w->flags & WS_WINDOW_SHADOW) != 0);
            uint32_t gone_surface = w->surface;
            if (w->on_screen) {
                int pos = opos(m, w->id);
                memmove(&m->order[pos], &m->order[pos + 1],
                        (m->no - (size_t)pos - 1) * sizeof m->order[0]);
                m->no--;
            }
            if (m->nd < MAXW)
                m->dead[m->nd++] = w->id;
            m->w[wi] = m->w[m->nw - 1];
            m->nw--;
            if (gone_surface != 0 && !in_use(m, client, gone_surface))
                add_cand(m, client, gone_surface);
            break;
        }
        default:
            *st = WS_ERR_INVALID;
            *failed = i;
            return false;
        }
    }
    finalize(m);
    return true;
}

static void model_gone(struct model *m, ws_client_id client)
{
    size_t i = 0;
    while (i < m->nw) {
        if (m->w[i].client != client) {
            i++;
            continue;
        }
        if (m->w[i].on_screen) {
            need_whole(m, m->w[i].bounds, (m->w[i].flags & WS_WINDOW_SHADOW) != 0);
            int pos = opos(m, m->w[i].id);
            memmove(&m->order[pos], &m->order[pos + 1],
                    (m->no - (size_t)pos - 1) * sizeof m->order[0]);
            m->no--;
        }
        m->w[i] = m->w[m->nw - 1];
        m->nw--;
    }
    size_t j = 0;
    for (size_t k = 0; k < m->np; k++)
        if (m->pending[k].client != client)
            m->pending[j++] = m->pending[k];
    m->np = j;
}

static int cur_round;
static const char *cur_what = "start";
static struct ws_op cur_ops[4];
static size_t cur_n;

static bool damage_equal(const struct ws_region *a, const struct ws_region *b)
{
    if (a->count != b->count)
        return false;
    if (a->count == 0)
        return true;
    return memcmp(a->rects, b->rects, a->count * sizeof a->rects[0]) == 0;
}

// What says where a window is must say the same everywhere.
static void links_check(const struct ws_scene *s)
{
    size_t owned = 0, contents = 0, on_screen = 0;
    for (size_t i = 0; i < s->clients.count; i++) {
        const struct scene_client *client = s->clients.items[i];
        size_t count = 0;
        for (size_t at = client->first, before = NONE; at != NONE; at = s->windows[at].next) {
            REQUIRE(at < s->window_count && count < s->window_count);
            REQUIRE(s->windows[at].owner == client && s->windows[at].previous == before);
            REQUIRE(s->windows[at].window.client == client->id);
            before = at;
            count++;
        }
        REQUIRE(count > 0 && count == client->window_count);
        owned += count;
    }
    REQUIRE(owned == s->window_count);
    for (size_t i = 0; i < s->window_count; i++) {
        REQUIRE(find_index(s, s->windows[i].window.id) == i);
        REQUIRE(!s->windows[i].noted && !s->windows[i].going);
        contents += s->windows[i].window.surface != 0;
        on_screen += s->windows[i].window.on_screen;
    }
    REQUIRE(contents == s->contents_count && on_screen == s->order_count);
    for (size_t i = 0; i < s->order_count; i++)
        REQUIRE(s->shown[i] < s->window_count && s->windows[s->shown[i]].shown_at == i);
}

// Checks the scene against the model. With partial set, damage is taken only some of
// the time and visibility and release reports are popped only in part, so pending
// work carries over between rounds.
static void verify(struct model *m, bool partial)
{
    struct ws_scene *s = m->s;
    links_check(s);
    // Order and window fields.
    ws_window_id shown[MAXW];
    size_t n = 0;
    shown_order(m, shown, &n);
    const struct ws_window *fw[MAXW];
    REQUIRE(ws_scene_front_to_back(s, fw, MAXW) == n);
    for (size_t i = 0; i < n; i++)
        REQUIRE(fw[i] != NULL && fw[i]->id == shown[i]);
    size_t count = 0;
    for (size_t i = 0; i < s->window_count; i++)
        count++;
    REQUIRE(count == m->nw);
    for (size_t i = 0; i < m->nw; i++) {
        const struct mwin *w = &m->w[i];
        const struct ws_window *a = ws_scene_find(s, w->id);
        if (a == NULL)
            fail("model window missing in scene", __LINE__);
        REQUIRE(memcmp(&a->bounds, &w->bounds, sizeof a->bounds) == 0);
        REQUIRE(a->level == w->level);
        REQUIRE(a->alpha == w->alpha);
        REQUIRE(a->flags == w->flags);
        REQUIRE(a->on_screen == w->on_screen);
        REQUIRE(a->was_on_screen == w->was_on_screen);
        REQUIRE(a->surface == w->surface);
        REQUIRE(a->surface_width == w->sw);
        REQUIRE(a->surface_height == w->sh);
        REQUIRE(a->client == w->client);
    }
    recompute_visible(m);

    // Damage: at least what changed, nothing outside displays.
    if (!partial || pick(3) == 0) {
        struct ws_region dmg = {0};
        REQUIRE(ws_scene_take_damage(s, &dmg) == WS_OK);
        REQUIRE(dmg.count <= WS_DAMAGE_LIMIT);
        for (int y = 0; y < GH; y++) {
            for (int x = 0; x < GW; x++) {
                bool got = ws_region_contains(&dmg, x, y);
                bool disp = cell_in_displays(s, x, y);
                if (got && !disp)
                    fail("damage outside displays", __LINE__);
                if (m->need[y][x] && disp && !got) {
                    fprintf(stderr, "need cell %d,%d missing (round %d, %s)\n", x, y, cur_round,
                            cur_what);
                    for (size_t q = 0; q < cur_n; q++)
                        fprintf(stderr,
                                "  op %zu kind %u window %u order %u/%u bounds %d,%d,%d,%d "
                                "surface %u %ux%u dmg %d,%d,%d,%d alpha %g flags %u level %d\n",
                                q, (unsigned)cur_ops[q].kind, (unsigned)cur_ops[q].window,
                                (unsigned)cur_ops[q].u.order.place,
                                (unsigned)cur_ops[q].u.order.relative, cur_ops[q].u.bounds.x,
                                cur_ops[q].u.bounds.y, cur_ops[q].u.bounds.width,
                                cur_ops[q].u.bounds.height, (unsigned)cur_ops[q].u.contents.surface,
                                (unsigned)cur_ops[q].u.contents.width,
                                (unsigned)cur_ops[q].u.contents.height,
                                cur_ops[q].u.contents.damage.x, cur_ops[q].u.contents.damage.y,
                                cur_ops[q].u.contents.damage.width,
                                cur_ops[q].u.contents.damage.height, (double)cur_ops[q].u.alpha,
                                (unsigned)cur_ops[q].u.flags, (int)cur_ops[q].u.level);
                    fail("damage too small", __LINE__);
                }
            }
        }
        ws_region_free(&dmg);
        memset(m->need, 0, sizeof m->need);
    }

    // Visibility: the windows whose visible changed since reported.
    ws_scene_update_visibility(s);
    bool expect[MAXW];
    size_t expected = 0;
    for (size_t i = 0; i < m->nw; i++) {
        expect[i] = m->w[i].visible != m->w[i].reported;
        if (expect[i])
            expected++;
    }
    ws_window_id rw;
    bool rv;
    size_t want_reports = partial ? pick((uint32_t)(expected + 1)) : expected;
    size_t got_reports = 0;
    bool seen[MAXW] = {false};
    for (size_t q = 0; q < want_reports; q++) {
        if (!next_visibility(s, &rw, &rv))
            fail("missing visibility report", __LINE__);
        int wi = mfind(m, rw);
        if (wi < 0)
            fail("visibility for unknown window", __LINE__);
        if (seen[wi])
            fail("visibility reported twice", __LINE__);
        if (!expect[wi] || rv != m->w[wi].visible)
            fail("unexpected visibility report", __LINE__);
        seen[wi] = true;
        got_reports++;
    }
    if (want_reports == expected && next_visibility(s, &rw, &rv))
        fail("extra visibility report", __LINE__);
    REQUIRE(got_reports == want_reports);
    for (size_t i = 0; i < m->nw; i++)
        if (seen[i])
            m->w[i].reported = m->w[i].visible;

    // Releases, in order.
    ws_client_id rc;
    uint32_t rs;
    size_t want_rel = partial ? pick((uint32_t)(m->np + 1)) : m->np;
    for (size_t q = 0; q < want_rel; q++) {
        if (!ws_scene_next_released(s, &rc, &rs))
            fail("missing release report", __LINE__);
        REQUIRE(m->pending[q].client == rc);
        REQUIRE(m->pending[q].surface == rs);
    }
    if (want_rel == m->np && ws_scene_next_released(s, &rc, &rs))
        fail("extra release report", __LINE__);
    for (size_t q = want_rel; q < m->np; q++)
        m->pending[q - want_rel] = m->pending[q];
    m->np -= want_rel;

    // The model's reported state matches what the scene holds.
    for (size_t i = 0; i < m->nw; i++) {
        size_t j = find_index(s, m->w[i].id);
        REQUIRE(j != SIZE_MAX);
        REQUIRE(s->windows[j].reported == m->w[i].reported);
        REQUIRE(s->windows[j].window.visible == m->w[i].visible);
    }
}

static ws_window_id own_window(const struct model *m, ws_client_id client)
{
    size_t own[MAXW];
    size_t count = 0;
    for (size_t i = 0; i < m->nw; i++) {
        if (m->w[i].client == client)
            own[count++] = i;
    }
    return count == 0 ? 0 : m->w[own[pick((uint32_t)count)]].id;
}

// Mostly ops that are allowed: one that is not refuses the whole commit, and then nothing of the
// others is tested.
static struct ws_op gen_op(struct model *m, ws_client_id client)
{
    int mode = (int)pick(12);
    ws_window_id id = 0;
    if (m->nw > 0 && pick(10) != 0)
        id = m->w[pick((uint32_t)m->nw)].id;
    if (m->nw == 0 || pick(20) == 0)
        id = m->nw > 0 && pick(2) ? m->w[0].id : 0x01000001u + pick(20);
    if (pick(7) == 0 && m->nw > 0)
        id = m->w[pick((uint32_t)m->nw)].id;
    if (pick(20) != 0)
        id = own_window(m, client);
    if (mode == 11 && pick(3) != 0)
        mode = 2; // windows should live long enough to lie over each other
    switch (mode) {
    case 0: {
        struct ws_op op = mkop(WS_OP_SET_BOUNDS, id);
        int x = (int)pick(7) - 1, y = (int)pick(7) - 1;
        int w = (int)pick(5), h = (int)pick(5);
        if (pick(60) == 0) {
            op.u.bounds = (struct ws_rect){x, y, -1, h};
        }
        else if (pick(60) == 0) {
            op.u.bounds = (struct ws_rect){WS_COORD_MAX + 1, y, w, h};
        }
        else {
            op.u.bounds = (struct ws_rect){x, y, w, h};
        }
        return op;
    }
    case 1: {
        struct ws_op op = mkop(WS_OP_SET_LEVEL, id);
        static const int32_t levels[] = {INT32_MIN, -5, 0, 0, 1, 3, 2147483630, INT32_MAX};
        op.u.level = levels[pick(8)];
        return op;
    }
    case 2:
    case 3: {
        struct ws_op op = mkop(WS_OP_ORDER, id);
        op.u.order.place = pick(3);
        ws_window_id rel = 0;
        int c = (int)pick(8);
        if (op.u.order.place == WS_PLACE_OUT)
            rel = pick(20) == 0 ? id : 0;
        else if (m->no > 0 && c >= 4)
            rel = m->order[pick((uint32_t)m->no)];
        else if (m->nw > 0 && c >= 2)
            rel = m->w[pick((uint32_t)m->nw)].id;
        else if (c == 1)
            rel = 0x01000000u | (uint32_t)(1 + pick(20));
        op.u.order.relative = rel;
        if (pick(60) == 0) {
            op.u.order.place = 9;
            op.u.order.relative = 0;
        }
        return op;
    }
    case 4: {
        struct ws_op op = mkop(WS_OP_SET_ALPHA, id);
        static const float alphas[] = {0.0f, 0.5f, 1.0f, 1.5f, -1.0f, 1.0f, 1.0f, 1.0f};
        int k = (int)pick(60);
        if (k == 10)
            op.u.alpha = NAN;
        else if (k == 11)
            op.u.alpha = (pick(2) == 0 ? 1.0f : -1.0f) * INFINITY;
        else
            op.u.alpha = alphas[k % 8];
        return op;
    }
    case 5: {
        struct ws_op op = mkop(WS_OP_SET_FLAGS, id);
        uint32_t all = WS_WINDOW_FLAGS_ALL;
        op.u.flags = pick(16);
        if (pick(25) == 0)
            op.u.flags |= 1u << (4 + pick(8));
        (void)all;
        return op;
    }
    case 6:
    case 7:
    case 8:
    case 9:
    case 10: {
        struct ws_op op = mkop(WS_OP_SET_SURFACE, id);
        uint32_t surface = (uint32_t)pick(4);
        uint32_t sw = (uint32_t)(1 + pick(5)), sh = (uint32_t)(1 + pick(5));
        struct ws_rect dmg = {0, 0, 0, 0};
        int dm = pick(8) == 0 ? (int)pick(8) : (int)pick(4);
        if (dm < 4) {
            dmg.x = (int)pick(sw);
            dmg.y = (int)pick(sh);
            dmg.width = (int)pick(sw - (uint32_t)dmg.x + 1);
            dmg.height = (int)pick(sh - (uint32_t)dmg.y + 1);
        }
        else if (dm == 4) {
            dmg = (struct ws_rect){(int)sw + 1, 0, 1, 1};
        }
        else if (dm == 5) {
            dmg = (struct ws_rect){0, 0, -1, 1};
        }
        else if (dm == 6) {
            dmg = (struct ws_rect){0, 0, 0, 0};
        }
        else {
            dmg = (struct ws_rect){0, 0, (int)sw, (int)sh};
        }
        if (surface == 0 && pick(20) != 0) {
            sw = sh = 0;
            dmg = (struct ws_rect){0, 0, 0, 0};
        }
        else if (surface == 0 && pick(2) == 1) {
            // Invalid: surface 0 with other values.
        }
        if (surface != 0 && pick(60) == 0) {
            sw = 0;
            dmg = (struct ws_rect){0, 0, 0, 0};
        }
        op.u.contents.surface = surface;
        op.u.contents.width = sw;
        op.u.contents.height = sh;
        op.u.contents.damage = dmg;
        return op;
    }
    default: {
        if (pick(12) == 0) {
            struct ws_op op = mkop(WS_OP_DESTROY, id);
            op.kind = (uint16_t)(100 + pick(20)); // unknown kind
            return op;
        }
        return mkop(WS_OP_DESTROY, id);
    }
    }
}

static void run_rounds(uint32_t seed, int rounds)
{
    rng_state = seed ? seed : 1;
    struct ws_scene *s = ws_scene_create(1);
    REQUIRE(s != NULL);
    struct model m;
    memset(&m, 0, sizeof m);
    m.s = s;
    m.epoch = 1;
    m.next_count = 1;

    struct ws_rect disp[2] = {{0, 0, 4, 8}, {4, 0, 4, 8}};
    REQUIRE(ws_scene_set_displays(s, disp, 2) == WS_OK);
    memset(m.need, 0, sizeof m.need);
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++)
            m.need[y][x] = true;
    verify(&m, false);

    for (int round = 0; round < rounds; round++) {
        int action = (int)pick(100);
        cur_round = round;
        cur_what = action < 12   ? "create"
                   : action < 18 ? "displays"
                   : action < 21 ? "client_gone"
                   : action < 27 ? "restore"
                                 : "apply";
        if (action < 12) {
            // New window.
            if (m.nw < MAXW) {
                ws_client_id client = 1 + pick(3);
                ws_window_id id = 0;
                enum ws_status st = ws_scene_window_create(s, client, &id);
                REQUIRE(st == WS_OK);
                REQUIRE(id == ((m.epoch << WS_EPOCH_SHIFT) | m.next_count));
                m.w[m.nw++] = (struct mwin){id, client, {0, 0, 0, 0}, 0,     1.0f,  0,    0,
                                            0,  0,      false,        false, false, false};
                m.next_count++;
                verify(&m, true);
            }
        }
        else if (action < 18) {
            // Displays added, moved and taken away.
            struct ws_rect nd[2];
            size_t cnt;
            if (pick(5) == 0) {
                cnt = 0;
            }
            else {
                int x0 = (int)pick(4), y0 = (int)pick(6);
                nd[0] = (struct ws_rect){x0, y0, (int)(1 + pick(8 - (uint32_t)x0)),
                                         (int)(1 + pick(8 - (uint32_t)y0))};
                cnt = 1;
                if (pick(2) == 0) {
                    nd[1] = (struct ws_rect){(int)pick(8), (int)pick(8), (int)(1 + pick(4)),
                                             (int)(1 + pick(4))};
                    cnt = 2;
                }
            }
            verify(&m, false);
            for (size_t i = 0; i < cnt; i++)
                REQUIRE(nd[i].x + nd[i].width <= GW && nd[i].y + nd[i].height <= GH);
            REQUIRE(ws_scene_set_displays(s, nd, cnt) == WS_OK);
            memset(m.need, 0, sizeof m.need);
            for (int y = 0; y < GH; y++)
                for (int x = 0; x < GW; x++)
                    m.need[y][x] = cell_in_displays(s, x, y);
            verify(&m, true);
        }
        else if (action < 21) {
            ws_client_id client = 1 + pick(3);
            ws_scene_client_gone(s, client);
            model_gone(&m, client);
            verify(&m, true);
        }
        else if (action < 27 && m.nd > 0 && m.nw < MAXW) {
            // Restore a destroyed number of this epoch, or ask for one in use.
            ws_window_id id = m.dead[pick((uint32_t)m.nd)];
            ws_client_id client = 1 + pick(3);
            if (mfind(&m, id) >= 0) {
                struct ws_region before = {0};
                REQUIRE(ws_region_copy(&before, &s->damage) == WS_OK);
                REQUIRE(ws_scene_window_restore(s, client, id) == WS_ERR_NOT_OWNER);
                REQUIRE(damage_equal(&before, &s->damage));
                ws_region_free(&before);
                verify(&m, true);
            }
            else {
                REQUIRE(ws_scene_window_restore(s, client, id) == WS_OK);
                m.w[m.nw++] = (struct mwin){id, client, {0, 0, 0, 0}, 0,     1.0f,  0,    0,
                                            0,  0,      false,        false, false, false};
                verify(&m, true);
            }
        }
        else {
            ws_client_id client = 1 + pick(3);
            size_t n = 1 + pick(4);
            struct ws_op ops[4];
            for (size_t i = 0; i < n; i++)
                ops[i] = gen_op(&m, client);
            cur_n = n;
            memcpy(cur_ops, ops, n * sizeof ops[0]);
            struct model m2 = m;
            enum ws_status want = WS_OK;
            size_t want_failed = 0;
            bool ok = model_ops(&m2, client, ops, n, &want, &want_failed);
            size_t failed = 999;
            struct ws_region before = {0};
            REQUIRE(ws_region_copy(&before, &s->damage) == WS_OK);
            enum ws_status st = ws_scene_apply(s, client, ops, n, &failed);
            if (ok) {
                REQUIRE(st == WS_OK);
                m = m2;
                verify(&m, true);
            }
            else {
                if (st != want || failed != want_failed) {
                    fprintf(stderr, "round %d client %u ops %zu: want %d at %zu, got %d at %zu\n",
                            round, (unsigned)client, n, (int)want, want_failed, (int)st, failed);
                    for (size_t q = 0; q < n; q++)
                        fprintf(stderr,
                                "  op %zu kind %u window %u order %u/%u bounds %d,%d,%d,%d "
                                "surface %u %ux%u dmg %d,%d,%d,%d\n",
                                q, (unsigned)ops[q].kind, (unsigned)ops[q].window,
                                (unsigned)ops[q].u.order.place, (unsigned)ops[q].u.order.relative,
                                ops[q].u.bounds.x, ops[q].u.bounds.y, ops[q].u.bounds.width,
                                ops[q].u.bounds.height, (unsigned)ops[q].u.contents.surface,
                                (unsigned)ops[q].u.contents.width,
                                (unsigned)ops[q].u.contents.height, ops[q].u.contents.damage.x,
                                ops[q].u.contents.damage.y, ops[q].u.contents.damage.width,
                                ops[q].u.contents.damage.height);
                    exit(1);
                }
                if (!damage_equal(&before, &s->damage))
                    fail("failed commit changed damage", __LINE__);
                verify(&m, true);
            }
            ws_region_free(&before);
        }
    }
    verify(&m, false);
    ws_scene_destroy(s);
}

// Fixed checks the random rounds cannot reach: the 4096 limit, numbers never reused,
// at most 64 damage rectangles in one commit, and each allocation failing in turn.
static void fixed_checks(void)
{
    struct ws_scene *s = ws_scene_create(1);
    REQUIRE(s != NULL);
    struct ws_rect d = {0, 0, 64, 64};
    REQUIRE(ws_scene_set_displays(s, &d, 1) == WS_OK);
    ws_window_id id = 0;
    REQUIRE(ws_scene_window_create(s, 9, &id) == WS_OK);
    REQUIRE(id == 0x01000001u);
    struct ws_op ops[3] = {mkop(WS_OP_SET_BOUNDS, id), mkop(WS_OP_SET_FLAGS, id),
                           mkop(WS_OP_ORDER, id)};
    ops[0].u.bounds = (struct ws_rect){0, 0, 8, 8};
    ops[1].u.flags = WS_WINDOW_SHADOW;
    ops[2].u.order.place = WS_PLACE_ABOVE;
    REQUIRE(ws_scene_apply(s, 9, ops, 3, NULL) == WS_OK);
    REQUIRE(ws_scene_apply(s, 9, (struct ws_op[]){mkop(WS_OP_DESTROY, id)}, 1, NULL) == WS_OK);
    REQUIRE(ws_scene_window_create(s, 9, &id) == WS_OK);
    REQUIRE(id == 0x01000002u); // a destroyed number is never given again
    struct ws_scene *full = ws_scene_create(1);
    REQUIRE(full != NULL);
    for (unsigned i = 0; i < WS_SCENE_MAX_WINDOWS_PER_CLIENT; i++) {
        REQUIRE(ws_scene_window_create(full, 1, &id) == WS_OK);
    }
    REQUIRE(ws_scene_window_create(full, 1, &id) == WS_ERR_LIMIT);
    REQUIRE(ws_scene_window_restore(full, 1, 0x01000010u) == WS_ERR_NOT_OWNER);
    REQUIRE(ws_scene_window_restore(full, 1, (2u << WS_EPOCH_SHIFT) | 1u) == WS_ERR_INVALID);
    ws_scene_destroy(full);

    // Many overlapping changes in one commit still give at most 64 rectangles.
    struct ws_scene *many = ws_scene_create(1);
    REQUIRE(many != NULL);
    struct ws_rect big = {0, 0, 200, 200};
    REQUIRE(ws_scene_set_displays(many, &big, 1) == WS_OK);
    ws_window_id wins[12];
    for (int i = 0; i < 12; i++) {
        REQUIRE(ws_scene_window_create(many, 1, &wins[i]) == WS_OK);
        struct ws_op b = mkop(WS_OP_SET_BOUNDS, wins[i]);
        b.u.bounds = (struct ws_rect){i * 3, i * 2, 150, 150};
        REQUIRE(ws_scene_apply(many, 1, &b, 1, NULL) == WS_OK);
    }
    struct ws_op surfaces[12];
    for (int i = 0; i < 12; i++) {
        surfaces[i] = mkop(WS_OP_SET_SURFACE, wins[i]);
        surfaces[i].u.contents.surface = (uint32_t)(i + 1);
        surfaces[i].u.contents.width = 3;
        surfaces[i].u.contents.height = 3;
        surfaces[i].u.contents.damage = (struct ws_rect){0, 0, 1, 1};
    }
    REQUIRE(ws_scene_apply(many, 1, surfaces, 12, NULL) == WS_OK);
    struct ws_region r = {0};
    REQUIRE(ws_scene_take_damage(many, &r) == WS_OK);
    REQUIRE(r.count <= WS_DAMAGE_LIMIT);
    ws_region_free(&r);
    ws_scene_destroy(many);
    ws_scene_destroy(s);

    // Every allocation failing in turn: either the commit fails and nothing changes,
    // or it succeeds completely.
    struct ws_scene *probe = ws_scene_create(1);
    REQUIRE(probe != NULL);
    REQUIRE(ws_scene_set_displays(probe, &d, 1) == WS_OK);
    ws_window_id p1 = 0, p2 = 0;
    REQUIRE(ws_scene_window_create(probe, 1, &p1) == WS_OK);
    REQUIRE(ws_scene_window_create(probe, 1, &p2) == WS_OK);
    struct ws_op setup[4];
    setup[0] = mkop(WS_OP_SET_BOUNDS, p1);
    setup[0].u.bounds = (struct ws_rect){0, 0, 10, 10};
    setup[1] = mkop(WS_OP_SET_BOUNDS, p2);
    setup[1].u.bounds = (struct ws_rect){4, 4, 10, 10};
    setup[2] = mkop(WS_OP_SET_SURFACE, p1);
    setup[2].u.contents.surface = 1;
    setup[2].u.contents.width = 2;
    setup[2].u.contents.height = 2;
    setup[3] = mkop(WS_OP_ORDER, p1);
    setup[3].u.order.place = WS_PLACE_ABOVE;
    REQUIRE(ws_scene_apply(probe, 1, setup, 4, NULL) == WS_OK);
    struct ws_op commit[5];
    commit[0] = mkop(WS_OP_SET_BOUNDS, p1);
    commit[0].u.bounds = (struct ws_rect){2, 2, 12, 12};
    commit[1] = mkop(WS_OP_SET_SURFACE, p2);
    commit[1].u.contents.surface = 2;
    commit[1].u.contents.width = 2;
    commit[1].u.contents.height = 2;
    commit[2] = mkop(WS_OP_ORDER, p2);
    commit[2].u.order.place = WS_PLACE_BELOW;
    commit[3] = mkop(WS_OP_SET_SURFACE, p1);
    commit[3].u.contents.surface = 3;
    commit[3].u.contents.width = 2;
    commit[3].u.contents.height = 2;
    commit[4] = mkop(WS_OP_DESTROY, p2);
    alloc_calls = 0;
    alloc_fail_at = ~0UL;
    REQUIRE(ws_scene_apply(probe, 1, commit, 5, NULL) == WS_OK);
    unsigned long total = alloc_calls;
    REQUIRE(total > 0);
    bool saw_fail = false;
    for (unsigned long k = 0; k < total; k++) {
        struct ws_scene *a = ws_scene_create(1);
        struct ws_scene *b = ws_scene_create(1);
        REQUIRE(a != NULL && b != NULL);
        REQUIRE(ws_scene_set_displays(a, &d, 1) == WS_OK);
        REQUIRE(ws_scene_set_displays(b, &d, 1) == WS_OK);
        ws_window_id a1 = 0, a2 = 0, b1 = 0, b2 = 0;
        REQUIRE(ws_scene_window_create(a, 1, &a1) == WS_OK);
        REQUIRE(ws_scene_window_create(a, 1, &a2) == WS_OK);
        REQUIRE(ws_scene_window_create(b, 1, &b1) == WS_OK);
        REQUIRE(ws_scene_window_create(b, 1, &b2) == WS_OK);
        REQUIRE(ws_scene_apply(a, 1, setup, 4, NULL) == WS_OK);
        REQUIRE(ws_scene_apply(b, 1, setup, 4, NULL) == WS_OK);
        struct ws_region ra = {0}, rb = {0};
        REQUIRE(ws_scene_take_damage(a, &ra) == WS_OK);
        REQUIRE(ws_scene_take_damage(b, &rb) == WS_OK);
        ws_region_free(&ra);
        ws_region_free(&rb);
        alloc_calls = 0;
        alloc_fail_at = k;
        enum ws_status st = ws_scene_apply(a, 1, commit, 5, NULL);
        alloc_fail_at = ~0UL;
        if (st == WS_ERR_NO_MEMORY) {
            saw_fail = true;
            REQUIRE(a->window_count == b->window_count);
            REQUIRE(a->order_count == b->order_count);
            REQUIRE(ws_scene_find(a, a1) != NULL && ws_scene_find(a, a2) != NULL);
            REQUIRE(a->windows[find_index(a, a1)].window.bounds.width == 10);
            REQUIRE(a->windows[find_index(a, a1)].window.surface == 1);
            REQUIRE(a->release_count == 0);
            REQUIRE(a->damage.count == 0);
        }
        else {
            REQUIRE(st == WS_OK);
        }
        ws_scene_destroy(a);
        ws_scene_destroy(b);
    }
    REQUIRE(saw_fail);
    ws_scene_destroy(probe);
}

// ---- a book with anything in it (ADR-666) ----

#define BOOK_EPOCH 3u
#define BOOK_IDS 12u
#define BOOK_MOST (WS_BOOK_PLACES + 64u)

// The order as plainly as it can be kept: a list, front to back, also of what waits.
struct list {
    ws_window_id ids[BOOK_MOST];
    size_t count;
    ws_client_id owner[BOOK_IDS]; // of the windows that are there, 0 for none
    bool shown[BOOK_IDS];
    bool returned[BOOK_IDS]; // and not ordered since
    ws_window_id top[3];     // of the clients 1 and 2
};

static ws_window_id book_id(uint32_t i) // of two epochs
{
    return (1 + i % 2) << WS_EPOCH_SHIFT | (1 + i / 2);
}

static size_t book_index(ws_window_id id)
{
    for (uint32_t i = 0; i < BOOK_IDS; i++) {
        if (book_id(i) == id)
            return i;
    }
    return BOOK_IDS;
}

static size_t list_at(const struct list *l, ws_window_id id)
{
    size_t at = 0;
    while (at < l->count && l->ids[at] != id)
        at++;
    return at;
}

static void list_out(struct list *l, ws_window_id id)
{
    const size_t at = list_at(l, id);
    if (at == l->count)
        return;
    l->count--;
    memmove(&l->ids[at], &l->ids[at + 1], (l->count - at) * sizeof l->ids[0]);
}

static void list_in(struct list *l, ws_window_id id, size_t at)
{
    memmove(&l->ids[at + 1], &l->ids[at], (l->count - at) * sizeof l->ids[0]);
    l->ids[at] = id;
    l->count++;
}

// false: the commit is to be refused.
static bool list_order(struct list *l, ws_client_id client, const struct ws_op *op)
{
    const size_t i = book_index(op->window), beside = book_index(op->u.order.relative);
    const bool returned = l->returned[i];
    const bool above = op->u.order.place == WS_PLACE_ABOVE;
    // Beside one that is not there is as beside none.
    const bool alone = beside == BOOK_IDS || !l->shown[beside];
    if (beside != BOOK_IDS && l->owner[beside] == client && !l->shown[beside])
        return false;
    l->returned[i] = false;
    if (op->u.order.place == WS_PLACE_OUT) {
        list_out(l, op->window);
        l->shown[i] = false;
        return true;
    }
    if (returned && above && alone) {
        const ws_window_id top = l->top[client];
        const size_t t = book_index(top), at = list_at(l, op->window);
        l->top[client] = op->window;
        if (at == l->count) {
            list_in(l, op->window, 0);
        }
        else if (t != BOOK_IDS && l->owner[t] == client && l->shown[t] && at > list_at(l, top)) {
            list_out(l, op->window);
            list_in(l, op->window, list_at(l, top));
        }
    }
    else {
        list_out(l, op->window);
        const size_t at = alone ? 0 : list_at(l, op->u.order.relative);
        list_in(l, op->window, above ? at : alone ? l->count : at + 1);
    }
    l->shown[i] = true;
    return true;
}

static void list_destroy(struct list *l, ws_window_id id)
{
    const size_t i = book_index(id);
    list_out(l, id);
    l->owner[i] = 0;
    l->shown[i] = l->returned[i] = false;
}

static void list_limit(struct list *l)
{
    for (size_t at = l->count; l->count > WS_BOOK_PLACES && at > 0; at--) {
        const size_t i = book_index(l->ids[at - 1]);
        if (i == BOOK_IDS || !l->shown[i])
            list_out(l, l->ids[at - 1]);
    }
}

// What the book says to a server of BOOK_EPOCH, by the rules of ws_scene_keep_order.
static void list_read(struct list *l, const struct ws_book *book, bool same_round)
{
    static uint8_t seen[1u << 26]; // of the numbers that an earlier epoch may have given out
    const uint64_t state = book->state;
    const ws_window_id *places = book->places[state & 1];
    bool good = same_round && state >> 1 <= WS_BOOK_PLACES;
    size_t read = 0;
    while (good && read < state >> 1) {
        const ws_window_id id = places[read];
        good = id >> WS_EPOCH_SHIFT >= 1 && id >> WS_EPOCH_SHIFT < BOOK_EPOCH &&
               (id & WS_WINDOW_NUMBER_MAX) != 0 && seen[id] == 0;
        if (good)
            seen[id] = 1;
        read += good;
    }
    for (size_t i = 0; i < read; i++)
        seen[places[i]] = 0;
    l->count = good ? read : 0;
    memcpy(l->ids, places, l->count * sizeof l->ids[0]);
}

static void book_verify(const struct ws_scene *s, const struct list *l, const struct ws_book *book,
                        bool written)
{
    const struct ws_window *shown[BOOK_IDS];
    const size_t count = ws_scene_front_to_back(s, shown, BOOK_IDS);
    size_t n = 0;
    for (size_t i = 0; i < l->count; i++) {
        const size_t k = book_index(l->ids[i]);
        if (k != BOOK_IDS && l->shown[k])
            REQUIRE(n < count && shown[n++]->id == l->ids[i]);
    }
    REQUIRE(n == count);
    REQUIRE(s->order_count == l->count);
    REQUIRE(l->count == 0 || memcmp(s->order, l->ids, l->count * sizeof l->ids[0]) == 0);
    if (written) {
        const ws_window_id *places;
        REQUIRE(ws_book_read(book, &places) == l->count);
        REQUIRE(l->count == 0 || memcmp(places, l->ids, l->count * sizeof l->ids[0]) == 0);
    }
}

static void book_fill(struct ws_book *book, const uint8_t *data, size_t len)
{
    const uint32_t kind = pick(8);
    uint8_t *bytes = (uint8_t *)book;
    for (size_t i = 0; i < sizeof *book; i += 4) {
        const uint32_t word = kind == 0 ? rnd() : 0;
        memcpy(&bytes[i], &word, 4);
    }
    if (kind == 1) { // as the input has it
        memcpy(bytes, data, len < sizeof *book ? len : sizeof *book);
    }
    else if (kind > 1) { // nearly right, or right, for both banks
        const bool full = kind == 2;
        for (uint32_t bank = 0; bank < 2; bank++) {
            for (uint32_t i = 0; i < WS_BOOK_PLACES; i++)
                book->places[bank][i] =
                    full || i >= BOOK_IDS ? 1u << WS_EPOCH_SHIFT | (100 + i) : book_id(i);
            for (uint32_t i = 0; i < BOOK_IDS; i++) {
                const uint32_t other = pick(full ? WS_BOOK_PLACES : BOOK_IDS);
                const ws_window_id id = full ? book_id(i) : book->places[bank][i];
                if (!full)
                    book->places[bank][i] = book->places[bank][other];
                book->places[bank][other] = id;
            }
            if (pick(6) == 0)
                book->places[bank][pick(BOOK_IDS)] = pick(2) == 0 ? rnd() : book_id(pick(BOOK_IDS));
        }
        book->state =
            (uint64_t)(full ? WS_BOOK_PLACES - pick(3) : pick(BOOK_IDS + 1)) << 1 | pick(2);
    }
    if (pick(20) == 0)
        book->state = (uint64_t)rnd() << 32 | rnd();
}

static void book_rounds(const uint8_t *data, size_t len)
{
    static struct ws_book book;
    static struct list l, next;
    uint8_t round[WS_WIRE_TOKEN_SIZE];
    memset(&l, 0, sizeof l);
    book_fill(&book, data, len);
    memcpy(round, book.round, sizeof round);
    const bool same_round = pick(10) != 0;
    if (!same_round)
        round[pick(sizeof round)] ^= 1;
    list_read(&l, &book, same_round);

    struct ws_scene *s = ws_scene_create(BOOK_EPOCH);
    REQUIRE(s != NULL);
    REQUIRE(ws_scene_keep_order(s, ws_book_open(&book, round)) == WS_OK);
    book_verify(s, &l, &book, false);
    bool written = false;
    for (int step = 0; step < 40; step++) {
        const ws_client_id client = 1 + pick(2);
        const uint32_t i = pick(BOOK_IDS);
        if (pick(3) == 0) {
            const enum ws_status status = ws_scene_window_restore(s, client, book_id(i));
            REQUIRE(status == (l.owner[i] == 0 ? WS_OK : WS_ERR_NOT_OWNER));
            if (status == WS_OK) {
                l.owner[i] = client;
                l.returned[i] = true;
            }
        }
        else if (pick(20) == 0) {
            for (uint32_t k = 0; k < BOOK_IDS; k++) {
                if (l.owner[k] != client)
                    continue;
                if (!l.returned[k]) {
                    written = written || l.shown[k];
                    list_out(&l, book_id(k));
                }
                l.owner[k] = 0;
                l.shown[k] = l.returned[k] = false;
            }
            l.top[client] = 0;
            ws_scene_client_gone(s, client);
        }
        else {
            struct ws_op ops[4];
            size_t n = 0;
            bool good = true;
            bool orders = false;
            next = l;
            for (uint32_t k = 1 + pick(4); k > 0 && good; k--) {
                const uint32_t w = pick(BOOK_IDS);
                if (next.owner[w] != client)
                    continue;
                struct ws_op op = mkop(pick(9) == 0 ? WS_OP_DESTROY : WS_OP_ORDER, book_id(w));
                if (op.kind == WS_OP_DESTROY) {
                    orders = orders || next.shown[w] || next.returned[w];
                    list_destroy(&next, op.window);
                }
                else {
                    op.u.order.place = pick(8) == 0   ? WS_PLACE_OUT
                                       : pick(3) == 0 ? WS_PLACE_BELOW
                                                      : WS_PLACE_ABOVE;
                    op.u.order.relative = pick(3) == 0 ? book_id(pick(BOOK_IDS)) : 0;
                    if (op.u.order.relative == op.window || op.u.order.place == WS_PLACE_OUT)
                        op.u.order.relative = 0;
                    orders = true;
                    good = list_order(&next, client, &op);
                }
                ops[n++] = op;
            }
            if (n == 0)
                continue;
            size_t failed = 99;
            if (pick(6) == 0)
                alloc_fail_at = alloc_calls + pick(8);
            const enum ws_status status = ws_scene_apply(s, client, ops, n, &failed);
            alloc_fail_at = ~0UL;
            if (status == WS_ERR_NO_MEMORY)
                continue; // nothing changed, which is seen below and by what follows
            REQUIRE(status == (good ? WS_OK : WS_ERR_INVALID));
            REQUIRE(good || failed == n - 1);
            if (good) {
                list_limit(&next);
                l = next;
                written = written || orders;
            }
            // A client is forgotten with its last window, and what it ordered with it.
            bool any = false;
            for (uint32_t k = 0; k < BOOK_IDS; k++)
                any = any || l.owner[k] == client;
            if (!any)
                l.top[client] = 0;
        }
        book_verify(s, &l, &book, written);
    }
    ws_scene_destroy(s);
}

#if defined(SKYLIGHT_FUZZ_STANDALONE)
int main(void)
{
    fixed_checks();
    rng_state = 0x0b00c5u;
    for (int i = 0; i < 3000; i++)
        book_rounds((const uint8_t *)"", 0);
    run_rounds(0x5ce9e123u, 2000);
    for (int i = 0; i < 4; i++)
        run_rounds(0x13579bdu * (uint32_t)(i + 1), 250);
    printf("skylight_scene-fuzz: 3000 rounds, 0 failed\n");
    return 0;
}
#else
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t len);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t len)
{
    static bool once;
    if (!once) {
        once = true;
        fixed_checks();
    }
    uint32_t seed = 1;
    for (size_t i = 0; i < len && i < 4; i++)
        seed = (seed << 8) ^ data[i] ^ 0x9e3779b9u;
    run_rounds(seed, 60);
    for (int i = 0; i < 4; i++)
        book_rounds(data, len);
    return 0;
}
#endif
