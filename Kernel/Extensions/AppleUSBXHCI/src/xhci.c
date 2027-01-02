/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#include "xhci.h"

#define LINK (XHCI_SEGMENT_TRBS - 1u)
#define MAX_TD_BLOCKS 64u
#define COMMAND_MS 5000u
#define EVENTS_PER_POLL (4u * XHCI_SEGMENT_TRBS)
#define EVENTS_PER_NEWS (XHCI_SEGMENT_TRBS / 4u)
/* A page of blocks is plenty for an endpoint; the host suite also runs rings of several. */
#ifndef XHCI_ENDPOINT_SEGMENTS
#define XHCI_ENDPOINT_SEGMENTS 1u
#endif

#ifdef XHCI_OBSERVED
void XHCI_OBSERVED(void);
#endif

static uint32_t rd(struct xhci_controller *c, uint32_t offset)
{
    return c->host.read32(c->host.context, offset);
}

static void wr(struct xhci_controller *c, uint32_t offset, uint32_t value)
{
    c->host.write32(c->host.context, offset, value);
}

static void wr64(struct xhci_controller *c, uint32_t offset, uint64_t value)
{
    wr(c, offset, (uint32_t)value);
    wr(c, offset + 4, (uint32_t)(value >> 32));
}

/* What the CPU wrote is there for the device before it hears of it. */
static void publish(void)
{
#if defined(__aarch64__)
    __asm__ volatile("dmb oshst" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_RELEASE);
#endif
}

/* What was read before this was read before anything that comes after it. */
static void observe(void)
{
#if defined(XHCI_OBSERVED)
    XHCI_OBSERVED(); /* the host suite shows memory late, as a CPU may */
#elif defined(__aarch64__)
    __asm__ volatile("dmb oshld" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
}

/* A page the controller can address, or NULL. */
static void *page(struct xhci_controller *c, uint64_t *bus)
{
    void *memory = c->host.page_alloc(c->host.context, bus);
    if (memory == NULL) {
        return NULL;
    }
    if ((*bus & (XHCI_PAGE - 1)) != 0 || (!c->wide && (*bus >> 32) != 0)) {
        c->host.page_free(c->host.context, memory, *bus);
        return NULL;
    }
    return memory;
}

static void unpage(struct xhci_controller *c, void *memory, uint64_t bus)
{
    if (memory != NULL) {
        c->host.page_free(c->host.context, memory, bus);
    }
}

/* Waits until the bits of `mask` at `offset` read as `want`. */
static bool settle(struct xhci_controller *c, uint32_t offset, uint32_t mask, uint32_t want,
                   uint32_t limit_ms)
{
    for (uint32_t waited = 0;; waited++) {
        uint32_t value = rd(c, offset);
        if (value == UINT32_MAX) {
            return false; /* the controller is gone */
        }
        if ((value & mask) == want) {
            return true;
        }
        if (waited >= limit_ms) {
            return false;
        }
        c->host.wait_ms(c->host.context, 1);
    }
}

/* Rings. */

static struct xhci_trb *ring_trb(struct xhci_ring *r, uint32_t position)
{
    return &r->segment[position / XHCI_SEGMENT_TRBS].trbs[position % XHCI_SEGMENT_TRBS];
}

static uint64_t ring_bus(const struct xhci_ring *r, uint32_t position)
{
    return r->segment[position / XHCI_SEGMENT_TRBS].bus +
           (uint64_t)(position % XHCI_SEGMENT_TRBS) * sizeof(struct xhci_trb);
}

/* The position after `position`, which is never a link. */
static uint32_t ring_next(const struct xhci_ring *r, uint32_t position)
{
    position++;
    if (position % XHCI_SEGMENT_TRBS == LINK) {
        position = (position / XHCI_SEGMENT_TRBS + 1) % r->segments * XHCI_SEGMENT_TRBS;
    }
    return position;
}

static uint32_t ring_room(const struct xhci_ring *r)
{
    return r->segments * LINK - 1 - r->used;
}

static void ring_free(struct xhci_controller *c, struct xhci_ring *r)
{
    for (uint32_t s = 0; s < XHCI_MAX_SEGMENTS; s++) {
        unpage(c, r->segment[s].trbs, r->segment[s].bus);
        r->segment[s].trbs = NULL;
    }
    r->segments = 0;
}

static bool ring_make(struct xhci_controller *c, struct xhci_ring *r, uint32_t segments)
{
    for (uint32_t s = 0; s < segments; s++) {
        r->segment[s].trbs = page(c, &r->segment[s].bus);
        if (r->segment[s].trbs == NULL) {
            ring_free(c, r);
            return false;
        }
    }
    r->segments = segments;
    r->enqueue = 0;
    r->used = 0;
    r->cycle = 1;
    r->td_head = 0;
    r->td_count = 0;
    /* A link holds the bus address of the next segment; only the last one turns the cycle. */
    for (uint32_t s = 0; s < segments; s++) {
        struct xhci_trb *link = &r->segment[s].trbs[LINK];
        uint64_t next = r->segment[(s + 1) % segments].bus;
        link->parameter_lo = (uint32_t)next;
        link->parameter_hi = (uint32_t)(next >> 32);
        link->status = 0;
        link->control = XHCI_TRB_TYPE(XHCI_TRB_LINK) | (s + 1 == segments ? XHCI_TRB_TOGGLE : 0);
    }
    return true;
}

/*
 * Writes `count` blocks as one transfer descriptor. The controller owns a
 * block once its cycle bit matches, so the first block gets its bit last,
 * after every other block and every link on the way is in memory.
 */
static struct xhci_td *ring_put(struct xhci_ring *r, const struct xhci_trb *blocks, uint32_t count)
{
    if (count == 0 || count > ring_room(r) || r->td_count == XHCI_MAX_TDS) {
        return NULL;
    }
    struct xhci_td *td = &r->td[(r->td_head + r->td_count) % XHCI_MAX_TDS];
    td->number = ++r->taken;
    td->first = r->enqueue;
    td->blocks = count;
    td->cycle = r->cycle;
    td->short_by = 0;
    td->control = false;
    uint32_t first_control = 0;
    for (uint32_t i = 0; i < count; i++) {
        struct xhci_trb *trb = ring_trb(r, r->enqueue);
        uint32_t control = (blocks[i].control & ~XHCI_TRB_CYCLE) | r->cycle;
        trb->parameter_lo = blocks[i].parameter_lo;
        trb->parameter_hi = blocks[i].parameter_hi;
        trb->status = blocks[i].status;
        if (i == 0) {
            first_control = control;
            trb->control = control ^ XHCI_TRB_CYCLE;
        }
        else {
            trb->control = control;
        }
        uint32_t next = r->enqueue + 1;
        if (next % XHCI_SEGMENT_TRBS == LINK) {
            struct xhci_trb *link = ring_trb(r, next);
            uint32_t keep = link->control & (XHCI_TRB_TYPE(0x3f) | XHCI_TRB_TOGGLE);
            /* A link is chained where the descriptor goes on behind it; the stages of a
               control transfer are a descriptor each. */
            link->control = keep | (blocks[i].control & XHCI_TRB_CHAIN) | r->cycle;
            if (keep & XHCI_TRB_TOGGLE) {
                r->cycle ^= 1;
            }
        }
        r->enqueue = ring_next(r, r->enqueue);
    }
    publish();
    ring_trb(r, td->first)->control = first_control;
    publish();
    r->used += count;
    r->td_count++;
    return td;
}

static struct xhci_td *ring_head(struct xhci_ring *r)
{
    return r->td_count != 0 ? &r->td[r->td_head] : NULL;
}

static void ring_pop(struct xhci_ring *r)
{
    r->used -= r->td[r->td_head].blocks;
    r->td_head = (r->td_head + 1) % XHCI_MAX_TDS;
    r->td_count--;
}

/* Which block of `td` the bus address `bus` names: 0 for the first, -1 for none. */
static int td_block(const struct xhci_ring *r, const struct xhci_td *td, uint64_t bus)
{
    uint32_t position = td->first;
    for (uint32_t i = 0; i < td->blocks; i++) {
        if (ring_bus(r, position) == bus) {
            return (int)i;
        }
        position = ring_next(r, position);
    }
    return -1;
}

/* Contexts. */

static uint32_t *context(struct xhci_controller *c, void *base, uint32_t index)
{
    return (uint32_t *)(void *)((uint8_t *)base + (size_t)index * c->context_size);
}

static void context_clear(struct xhci_controller *c, void *base, uint32_t index)
{
    uint32_t *words = context(c, base, index);
    for (uint32_t i = 0; i < c->context_size / 4; i++) {
        words[i] = 0;
    }
}

static struct xhci_slot *slot_of(struct xhci_controller *c, uint32_t slot)
{
    if (c->slots == NULL || slot == 0 || slot > c->max_slots || !c->slots[slot].enabled) {
        return NULL;
    }
    return &c->slots[slot];
}

static struct xhci_endpoint *endpoint_of(struct xhci_controller *c, uint32_t slot, uint32_t index)
{
    struct xhci_slot *s = slot_of(c, slot);
    if (s == NULL || index == 0 || index >= XHCI_ENDPOINTS) {
        return NULL;
    }
    return s->endpoint[index];
}

static void doorbell(struct xhci_controller *c, uint32_t slot, uint32_t target)
{
    wr(c, c->doorbell + 4 * slot, target);
}

/* Events. */

static void finish(struct xhci_controller *c, struct xhci_ring *r, enum xhci_result result,
                   uint32_t done)
{
    void *cookie = r->td[r->td_head].cookie;
    ring_pop(r);
    c->host.transfer_done(c->host.context, cookie, result, done);
}

static void command_event(struct xhci_controller *c, const struct xhci_trb *event)
{
    uint64_t pointer = (uint64_t)event->parameter_hi << 32 | event->parameter_lo;
    uint32_t code = XHCI_EVENT_CODE(event->status);
    struct xhci_td *td = ring_head(&c->command);
    if (td == NULL || ring_bus(&c->command, td->first) != pointer) {
        /* A stopped ring tells so with a pointer of its own; anything else fits no command. */
        if (code != XHCI_CC_COMMAND_RING_STOPPED) {
            c->strays++;
        }
        return;
    }
    ring_pop(&c->command);
    c->command_done = true;
    c->command_code = code;
    c->command_slot = XHCI_TRB_SLOT(event->control);
}

static void transfer_event(struct xhci_controller *c, const struct xhci_trb *event)
{
    uint32_t code = XHCI_EVENT_CODE(event->status);
    uint32_t length = XHCI_EVENT_LENGTH(event->status);
    uint64_t parameter = (uint64_t)event->parameter_hi << 32 | event->parameter_lo;
    struct xhci_endpoint *e =
        endpoint_of(c, XHCI_TRB_SLOT(event->control), XHCI_TRB_ENDPOINT(event->control));
    if (e == NULL) {
        c->strays++;
        return;
    }
    if (code == XHCI_CC_STOPPED || code == XHCI_CC_STOPPED_LENGTH_INVALID ||
        code == XHCI_CC_STOPPED_SHORT_PACKET) {
        return; /* the abort that stopped it ends the transfers */
    }
    struct xhci_ring *r = &e->ring;
    struct xhci_td *td = ring_head(r);
    if (td == NULL || e->state == XHCI_ENDPOINT_HALTED) {
        c->strays++;
        return;
    }
    if (event->control & XHCI_TRB_EVENT_DATA) {
        if (td->control || parameter != td->serial ||
            (code != XHCI_CC_SUCCESS && code != XHCI_CC_SHORT_PACKET)) {
            c->strays++;
            return;
        }
        finish(c, r, XHCI_DONE, length < td->length ? length : td->length);
        return;
    }
    int block = td_block(r, td, parameter);
    if (block < 0) {
        c->strays++;
        return;
    }
    switch (code) {
    case XHCI_CC_SUCCESS:
        if (!td->control || (uint32_t)block + 1 != td->blocks) {
            c->strays++;
            return;
        }
        finish(c, r, XHCI_DONE, td->length - td->short_by);
        return;
    case XHCI_CC_SHORT_PACKET:
        /* Of a data stage: the status stage follows and ends the transfer. */
        if (!td->control || block == 0 || (uint32_t)block + 1 == td->blocks) {
            c->strays++;
            return;
        }
        /* The pieces after this one got nothing. */
        for (uint32_t i = 0, at = td->first; i + 1 < td->blocks; i++, at = ring_next(r, at)) {
            if (i > (uint32_t)block) {
                length += ring_trb(r, at)->status & XHCI_TRB_LENGTH;
            }
        }
        td->short_by = length < td->length ? length : td->length;
        return;
    case XHCI_CC_STALL:
        e->state = XHCI_ENDPOINT_HALTED;
        finish(c, r, XHCI_STALLED, 0);
        return;
    case XHCI_CC_BABBLE:
        e->state = XHCI_ENDPOINT_HALTED;
        finish(c, r, XHCI_BABBLED, 0);
        return;
    default:
        e->state = XHCI_ENDPOINT_HALTED;
        finish(c, r, XHCI_FAILED, 0);
        return;
    }
}

static uint64_t event_place(const struct xhci_controller *c)
{
    return c->events_bus + (uint64_t)c->event_dequeue * sizeof(struct xhci_trb);
}

void xhci_poll(struct xhci_controller *c)
{
    if (!c->running || c->failed) {
        return;
    }
    uint32_t status = rd(c, c->op + XHCI_USBSTS);
    if (status == UINT32_MAX || (status & (XHCI_STS_HSE | XHCI_STS_HCE)) != 0) {
        c->failed = true;
        return;
    }
    if (status & XHCI_STS_EINT) {
        wr(c, c->op + XHCI_USBSTS, XHCI_STS_EINT);
    }
    uint32_t iman = rd(c, c->runtime + XHCI_IMAN);
    bool pending = (iman & XHCI_IMAN_PENDING) != 0;
    if (pending) {
        wr(c, c->runtime + XHCI_IMAN, XHCI_IMAN_ENABLE | XHCI_IMAN_PENDING);
    }
    /*
     * The event ring is one segment that the segment table names, with no link:
     * every block in it is an event, and the controller's cycle bit says which
     * are new. A controller that never stops writing is left after a while.
     */
    uint32_t handled = 0;
    observe();
    for (; handled < EVENTS_PER_POLL && !c->failed; handled++) {
        volatile struct xhci_trb *at = (volatile struct xhci_trb *)&c->events[c->event_dequeue];
        struct xhci_trb event;
        event.control = at->control;
        if ((event.control & XHCI_TRB_CYCLE) != c->event_cycle) {
            break;
        }
        /* The cycle bit says that the rest is there, and the data too: read it after the bit. */
        observe();
        event.parameter_lo = at->parameter_lo;
        event.parameter_hi = at->parameter_hi;
        event.status = at->status;
        if (++c->event_dequeue == XHCI_SEGMENT_TRBS) {
            c->event_dequeue = 0;
            c->event_cycle ^= 1;
        }
        switch (XHCI_TRB_TYPE_OF(event.control)) {
        case XHCI_TRB_COMMAND_EVENT:
            command_event(c, &event);
            break;
        case XHCI_TRB_TRANSFER_EVENT:
            transfer_event(c, &event);
            break;
        case XHCI_TRB_PORT_EVENT: {
            uint32_t port = event.parameter_lo >> 24;
            if (port >= 1 && port <= c->max_ports) {
                c->host.port_changed(c->host.context, port);
            }
            else {
                c->strays++;
            }
            break;
        }
        default:
            break;
        }
        if (!c->running) {
            return; /* a callback stopped the controller */
        }
        if (handled % EVENTS_PER_NEWS == EVENTS_PER_NEWS - 1) {
            /* The controller may write these places again; it is not to find the ring full. */
            wr64(c, c->runtime + XHCI_ERDP, event_place(c));
        }
    }
    if (handled != 0 || pending) {
        wr64(c, c->runtime + XHCI_ERDP, event_place(c) | XHCI_ERDP_BUSY);
    }
}

/* Commands. One is under way at a time, and its caller waits for it. */

static int command(struct xhci_controller *c, uint32_t lo, uint32_t hi, uint32_t control,
                   uint32_t *slot)
{
    if (!c->running || c->failed || c->command.td_count != 0) {
        return -1;
    }
    struct xhci_trb block = {lo, hi, 0, control};
    if (ring_put(&c->command, &block, 1) == NULL) {
        return -1;
    }
    c->command_done = false;
    doorbell(c, 0, 0);
    bool aborting = false;
    for (uint32_t waited = 0;; waited++) {
        xhci_poll(c);
        if (c->command_done) {
            /* After an abort the ring stands still first; a doorbell before that is lost. */
            if (aborting && !settle(c, c->op + XHCI_CRCR, XHCI_CRCR_RUNNING, 0, COMMAND_MS)) {
                c->failed = true;
                return -1;
            }
            if (slot != NULL) {
                *slot = c->command_slot;
            }
            return (int)c->command_code;
        }
        if (c->failed || !c->running) {
            return -1;
        }
        if (waited >= COMMAND_MS) {
            if (aborting) {
                c->failed = true; /* it neither answers nor lets go */
                return -1;
            }
            aborting = true;
            waited = COMMAND_MS - 1000;
            /* This half alone: the other one is an address, and is taken as such once the ring
               stands still. */
            wr(c, c->op + XHCI_CRCR, XHCI_CRCR_ABORT);
        }
        c->host.wait_ms(c->host.context, 1);
    }
}

/*
 * True when a command can be sent. A callback of xhci_poll meets the other
 * case while a command waits; the calls below then change nothing and return -1.
 */
static bool idle(const struct xhci_controller *c)
{
    return c->running && !c->failed && c->command.td_count == 0;
}

/* Ends the transfers of a ring up to the one with that number. */
static void drop(struct xhci_controller *c, struct xhci_ring *r, uint32_t last,
                 enum xhci_result result)
{
    while (r->td_count != 0 && (int32_t)(last - ring_head(r)->number) >= 0) {
        finish(c, r, result, 0);
    }
}

/* Where the controller goes on with a ring: its oldest transfer, or the end. */
static uint64_t resume_at(struct xhci_ring *r)
{
    struct xhci_td *td = ring_head(r);
    return ring_bus(r, td != NULL ? td->first : r->enqueue) | (td != NULL ? td->cycle : r->cycle);
}

static int set_dequeue(struct xhci_controller *c, uint32_t slot, uint32_t index,
                       struct xhci_endpoint *e)
{
    uint64_t place = resume_at(&e->ring);
    return command(c, (uint32_t)place, (uint32_t)(place >> 32),
                   XHCI_TRB_TYPE(XHCI_TRB_SET_DEQUEUE) | index << 16 | slot << 24, NULL);
}

/*
 * True when the answer to a command that stops an endpoint means that the controller
 * uses no memory for it any more: it stopped, or was not running, or is not there.
 * Any other answer, or none, leaves that open. Nothing may be given back then before
 * the controller itself is stopped, which is what `failed` asks for.
 */
static bool at_rest(struct xhci_controller *c, int code)
{
    if (code == XHCI_CC_SUCCESS || code == XHCI_CC_CONTEXT_STATE ||
        code == XHCI_CC_SLOT_NOT_ENABLED || code == XHCI_CC_ENDPOINT_NOT_ENABLED) {
        return true;
    }
    c->failed = true;
    return false;
}

static int stop_endpoint(struct xhci_controller *c, uint32_t slot, uint32_t index)
{
    return command(c, 0, 0, XHCI_TRB_TYPE(XHCI_TRB_STOP_ENDPOINT) | index << 16 | slot << 24, NULL);
}

static int reset_endpoint(struct xhci_controller *c, uint32_t slot, uint32_t index)
{
    return command(c, 0, 0, XHCI_TRB_TYPE(XHCI_TRB_RESET_ENDPOINT) | index << 16 | slot << 24,
                   NULL);
}

static struct xhci_endpoint *endpoint_make(struct xhci_controller *c)
{
    struct xhci_endpoint *e = c->host.alloc(c->host.context, sizeof(*e));
    if (e == NULL) {
        return NULL;
    }
    if (!ring_make(c, &e->ring, XHCI_ENDPOINT_SEGMENTS)) {
        c->host.free(c->host.context, e, sizeof(*e));
        return NULL;
    }
    e->state = XHCI_ENDPOINT_RUNNING;
    return e;
}

static void endpoint_free(struct xhci_controller *c, struct xhci_endpoint *e)
{
    ring_free(c, &e->ring);
    c->host.free(c->host.context, e, sizeof(*e));
}

static void endpoint_context(struct xhci_controller *c, struct xhci_slot *s, uint32_t index,
                             const struct xhci_endpoint_info *info)
{
    struct xhci_endpoint *e = s->endpoint[index];
    uint32_t *words = context(c, s->input_context, index + 1);
    uint64_t place = resume_at(&e->ring);
    context_clear(c, s->input_context, index + 1);
    words[0] = (uint32_t)info->interval << 16;
    words[1] = 3u << 1 | (uint32_t)info->type << 3 | (uint32_t)info->max_burst << 8 |
               (uint32_t)info->max_packet << 16;
    words[2] = (uint32_t)place;
    words[3] = (uint32_t)(place >> 32);
    /* Average block length, and for an interrupt endpoint what one interval carries. */
    words[4] = info->type == XHCI_EP_CONTROL ? 8u : info->max_packet;
    if (info->type == XHCI_EP_INTERRUPT_IN || info->type == XHCI_EP_INTERRUPT_OUT) {
        words[4] |= (uint32_t)info->max_packet * (info->max_burst + 1u) << 16;
    }
    e->max_packet = info->max_packet;
    e->info = *info;
}

/* The input control context and the slot context, for a command that changes endpoints. */
static void input_control(struct xhci_controller *c, struct xhci_slot *s, uint32_t drop_flags,
                          uint32_t add_flags)
{
    uint32_t *control = context(c, s->input_context, 0);
    uint32_t *words = context(c, s->input_context, 1);
    uint32_t entries = 1;
    context_clear(c, s->input_context, 0);
    context_clear(c, s->input_context, 1);
    control[0] = drop_flags;
    control[1] = add_flags;
    for (uint32_t index = 1; index < XHCI_ENDPOINTS; index++) {
        if (s->endpoint[index] != NULL && (drop_flags & 1u << index) == 0) {
            entries = index;
        }
    }
    words[0] = (s->context[0] & 0x07ffffffu) | entries << 27;
    words[1] = s->context[1];
    words[2] = s->context[2];
}

static int configure(struct xhci_controller *c, struct xhci_slot *s, uint32_t slot)
{
    publish();
    int code = command(c, (uint32_t)s->input_bus, (uint32_t)(s->input_bus >> 32),
                       XHCI_TRB_TYPE(XHCI_TRB_CONFIGURE_ENDPOINT) | slot << 24, NULL);
    if (code == XHCI_CC_COMMAND_ABORTED) {
        c->failed = true; /* which endpoints there are now nobody knows */
    }
    return code;
}

int xhci_slot_enable(struct xhci_controller *c, uint32_t *slot)
{
    uint32_t id = 0;
    int code = command(c, 0, 0, XHCI_TRB_TYPE(XHCI_TRB_ENABLE_SLOT), &id);
    if (code != XHCI_CC_SUCCESS) {
        return code;
    }
    if (id == 0 || id > c->max_slots || c->slots[id].enabled) {
        c->failed = true; /* a slot that is not there, or one we have */
        return -1;
    }
    struct xhci_slot *s = &c->slots[id];
    s->device_context = page(c, &s->device_bus);
    s->input_context = page(c, &s->input_bus);
    if (s->device_context == NULL || s->input_context == NULL) {
        unpage(c, s->device_context, s->device_bus);
        unpage(c, s->input_context, s->input_bus);
        s->device_context = NULL;
        s->input_context = NULL;
        command(c, 0, 0, XHCI_TRB_TYPE(XHCI_TRB_DISABLE_SLOT) | id << 24, NULL);
        return -1;
    }
    c->dcbaa[id] = s->device_bus;
    publish();
    s->enabled = true;
    *slot = id;
    return XHCI_CC_SUCCESS;
}

int xhci_slot_address(struct xhci_controller *c, uint32_t slot, const struct xhci_device_info *info)
{
    struct xhci_slot *s = slot_of(c, slot);
    if (s == NULL || s->closing || !idle(c) || s->endpoint[1] != NULL || info->root_port == 0 ||
        info->root_port > c->max_ports || info->max_packet == 0) {
        return -1;
    }
    s->endpoint[1] = endpoint_make(c);
    if (s->endpoint[1] == NULL) {
        return -1;
    }
    s->context[0] = (info->route & 0xfffffu) | (uint32_t)(info->speed & 0xfu) << 20;
    s->context[1] = (uint32_t)info->root_port << 16;
    s->context[2] = (uint32_t)info->hub_slot | (uint32_t)info->hub_port << 8;
    input_control(c, s, 0, 3);
    struct xhci_endpoint_info zero = {XHCI_EP_CONTROL, 0, 0, info->max_packet};
    endpoint_context(c, s, 1, &zero);
    publish();
    int code = command(c, (uint32_t)s->input_bus, (uint32_t)(s->input_bus >> 32),
                       XHCI_TRB_TYPE(XHCI_TRB_ADDRESS_DEVICE) | slot << 24, NULL);
    if (code != XHCI_CC_SUCCESS) {
        /* The controller may know the ring: it goes with the slot, which is of no use now. */
        s->endpoint[1]->state = XHCI_ENDPOINT_CLOSING;
    }
    return code;
}

int xhci_slot_set_max_packet(struct xhci_controller *c, uint32_t slot, uint16_t max_packet)
{
    struct xhci_slot *s = slot_of(c, slot);
    if (s == NULL || s->closing || !idle(c) || s->endpoint[1] == NULL || max_packet == 0) {
        return -1;
    }
    uint32_t *control = context(c, s->input_context, 0);
    uint32_t *words = context(c, s->input_context, 2);
    context_clear(c, s->input_context, 0);
    context_clear(c, s->input_context, 2);
    control[1] = 1u << 1;
    words[1] = 3u << 1 | (uint32_t)XHCI_EP_CONTROL << 3 | (uint32_t)max_packet << 16;
    publish();
    int code = command(c, (uint32_t)s->input_bus, (uint32_t)(s->input_bus >> 32),
                       XHCI_TRB_TYPE(XHCI_TRB_EVALUATE_CONTEXT) | slot << 24, NULL);
    if (code == XHCI_CC_SUCCESS) {
        s->endpoint[1]->max_packet = max_packet;
    }
    return code;
}

int xhci_slot_set_hub(struct xhci_controller *c, uint32_t slot, uint8_t ports, uint8_t think_time,
                      bool several_translators)
{
    struct xhci_slot *s = slot_of(c, slot);
    if (s == NULL || s->closing || !idle(c) || s->endpoint[1] == NULL || ports == 0) {
        return -1;
    }
    const uint32_t before[3] = {s->context[0], s->context[1], s->context[2]};
    s->context[0] =
        (before[0] & ~XHCI_SLOT_MTT) | XHCI_SLOT_HUB | (several_translators ? XHCI_SLOT_MTT : 0);
    s->context[1] = (before[1] & 0x00ffffffu) | (uint32_t)ports << 24;
    s->context[2] = (before[2] & ~(3u << 16)) | (uint32_t)(think_time & 3u) << 16;
    input_control(c, s, 0, 1);
    int code = configure(c, s, slot);
    if (code != XHCI_CC_SUCCESS && slot_of(c, slot) == s) {
        s->context[0] = before[0];
        s->context[1] = before[1];
        s->context[2] = before[2];
    }
    return code;
}

int xhci_endpoint_open(struct xhci_controller *c, uint32_t slot, uint32_t index,
                       const struct xhci_endpoint_info *info)
{
    struct xhci_slot *s = slot_of(c, slot);
    /* Bulk and interrupt only: there is no way here to queue what the other kinds need. */
    const bool known = info->type == XHCI_EP_BULK_OUT || info->type == XHCI_EP_BULK_IN ||
                       info->type == XHCI_EP_INTERRUPT_OUT || info->type == XHCI_EP_INTERRUPT_IN;
    if (s == NULL || s->closing || !idle(c) || index < 2 || index >= XHCI_ENDPOINTS || !known ||
        s->endpoint[1] == NULL || s->endpoint[index] != NULL || info->max_packet == 0) {
        return -1;
    }
    s->endpoint[index] = endpoint_make(c);
    if (s->endpoint[index] == NULL) {
        return -1;
    }
    input_control(c, s, 0, 1u | 1u << index);
    endpoint_context(c, s, index, info);
    int code = configure(c, s, slot);
    if (c->failed) {
        s->endpoint[index]->state = XHCI_ENDPOINT_CLOSING; /* it goes with the controller */
    }
    else if (code != XHCI_CC_SUCCESS) {
        endpoint_free(c, s->endpoint[index]);
        s->endpoint[index] = NULL;
    }
    return code;
}

/* What a call that stopped an endpoint leaves behind; transfers that came meanwhile begin. */
static int go_on(struct xhci_controller *c, uint32_t slot, uint32_t index, struct xhci_endpoint *e,
                 int code)
{
    if (code != XHCI_CC_SUCCESS) {
        e->state = XHCI_ENDPOINT_HALTED;
        return code;
    }
    e->state = XHCI_ENDPOINT_RUNNING;
    if (e->ring.td_count != 0) {
        doorbell(c, slot, index);
    }
    return code;
}

/* Ends what the endpoint has. `anew`: and both sides count its packets from the start. */
static int end_transfers(struct xhci_controller *c, uint32_t slot, uint32_t index, bool anew)
{
    struct xhci_endpoint *e = endpoint_of(c, slot, index);
    if (e == NULL || e->state == XHCI_ENDPOINT_STOPPING || e->state == XHCI_ENDPOINT_CLOSING ||
        !idle(c)) {
        return -1;
    }
    /* While it is STOPPING nothing else takes the endpoint or its slot away. */
    const uint32_t last = e->ring.taken;
    bool halted = e->state == XHCI_ENDPOINT_HALTED;
    e->state = XHCI_ENDPOINT_STOPPING;
    int code = halted ? reset_endpoint(c, slot, index) : stop_endpoint(c, slot, index);
    bool counts_anew = halted && code == XHCI_CC_SUCCESS;
    if (code == XHCI_CC_CONTEXT_STATE) {
        /* It is not as we thought: a stall came first, or what halted it did not stop it. */
        code = halted ? stop_endpoint(c, slot, index) : reset_endpoint(c, slot, index);
        counts_anew = !halted && code == XHCI_CC_SUCCESS;
    }
    if (!at_rest(c, code)) {
        return -1;
    }
    e->state = XHCI_ENDPOINT_STOPPING; /* an event may have said HALTED */
    drop(c, &e->ring, last, XHCI_ABORTED);
    if (anew && !counts_anew && index != 1) {
        /* Only an endpoint that is taken out and put back begins at DATA0 (4.6.6). */
        struct xhci_slot *s = &c->slots[slot];
        const struct xhci_endpoint_info info = e->info;
        input_control(c, s, 1u << index, 1u | 1u << index);
        endpoint_context(c, s, index, &info);
        code = configure(c, s, slot);
    }
    else {
        code = set_dequeue(c, slot, index, e);
    }
    code = go_on(c, slot, index, e, code);
    if (code != XHCI_CC_SUCCESS && !c->failed) {
        drop(c, &e->ring, e->ring.taken, XHCI_FAILED); /* they came meanwhile, for nothing */
    }
    return code;
}

int xhci_endpoint_abort(struct xhci_controller *c, uint32_t slot, uint32_t index)
{
    return end_transfers(c, slot, index, false);
}

int xhci_endpoint_clear(struct xhci_controller *c, uint32_t slot, uint32_t index)
{
    return end_transfers(c, slot, index, true);
}

int xhci_endpoint_expire(struct xhci_controller *c, uint32_t slot, uint32_t index, void *cookie)
{
    struct xhci_endpoint *e = endpoint_of(c, slot, index);
    if (e == NULL || (e->state != XHCI_ENDPOINT_RUNNING && e->state != XHCI_ENDPOINT_HALTED) ||
        !idle(c) || e->ring.td_count == 0 || ring_head(&e->ring)->cookie != cookie) {
        return -1;
    }
    const uint32_t last = ring_head(&e->ring)->number;
    if (e->state == XHCI_ENDPOINT_HALTED) {
        /* The controller does nothing here, and goes on behind it after a reset. */
        drop(c, &e->ring, last, XHCI_ABORTED);
        return index == 1 ? xhci_endpoint_reset(c, slot, index) : XHCI_CC_SUCCESS;
    }
    e->state = XHCI_ENDPOINT_STOPPING;
    int code = stop_endpoint(c, slot, index);
    if (!at_rest(c, code)) {
        return -1;
    }
    if (e->state == XHCI_ENDPOINT_HALTED) {
        return XHCI_CC_SUCCESS; /* it ended by itself, with a stall */
    }
    drop(c, &e->ring, last, XHCI_ABORTED);
    return go_on(c, slot, index, e, set_dequeue(c, slot, index, e));
}

int xhci_endpoint_reset(struct xhci_controller *c, uint32_t slot, uint32_t index)
{
    struct xhci_endpoint *e = endpoint_of(c, slot, index);
    if (e == NULL || e->state != XHCI_ENDPOINT_HALTED || !idle(c)) {
        return -1;
    }
    e->state = XHCI_ENDPOINT_STOPPING;
    int code = reset_endpoint(c, slot, index);
    if (code == XHCI_CC_CONTEXT_STATE) {
        code = stop_endpoint(c, slot, index); /* what halted it did not stop it */
    }
    if (!at_rest(c, code)) {
        return -1;
    }
    e->state = XHCI_ENDPOINT_STOPPING;
    return go_on(c, slot, index, e, set_dequeue(c, slot, index, e));
}

bool xhci_endpoint_halted(struct xhci_controller *c, uint32_t slot, uint32_t index)
{
    struct xhci_endpoint *e = endpoint_of(c, slot, index);
    return e != NULL && e->state == XHCI_ENDPOINT_HALTED;
}

int xhci_endpoint_close(struct xhci_controller *c, uint32_t slot, uint32_t index)
{
    struct xhci_slot *s = slot_of(c, slot);
    if (s == NULL || index < 2 || index >= XHCI_ENDPOINTS || s->endpoint[index] == NULL ||
        s->endpoint[index]->state == XHCI_ENDPOINT_STOPPING ||
        s->endpoint[index]->state == XHCI_ENDPOINT_CLOSING || !idle(c)) {
        return -1;
    }
    struct xhci_endpoint *e = s->endpoint[index];
    /* From here the endpoint takes no transfer. */
    const bool halted = e->state == XHCI_ENDPOINT_HALTED;
    e->state = XHCI_ENDPOINT_CLOSING;
    if (!halted && !at_rest(c, stop_endpoint(c, slot, index))) {
        return -1;
    }
    e->state = XHCI_ENDPOINT_CLOSING;
    input_control(c, s, 1u << index, 1u);
    int code = configure(c, s, slot);
    if (code != XHCI_CC_SUCCESS) {
        c->failed = true; /* it may still read the ring */
        return -1;
    }
    s->endpoint[index] = NULL;
    drop(c, &e->ring, e->ring.taken, XHCI_ABORTED);
    endpoint_free(c, e);
    return code;
}

/* Gives back what a slot holds; its transfers end as `result`. */
static void slot_release(struct xhci_controller *c, uint32_t slot, enum xhci_result result)
{
    struct xhci_slot *s = &c->slots[slot];
    s->enabled = false; /* no transfer and no event finds it from here on */
    s->closing = false;
    for (uint32_t index = 1; index < XHCI_ENDPOINTS; index++) {
        struct xhci_endpoint *e = s->endpoint[index];
        if (e != NULL) {
            s->endpoint[index] = NULL;
            drop(c, &e->ring, e->ring.taken, result);
            endpoint_free(c, e);
        }
    }
    if (c->dcbaa != NULL) {
        c->dcbaa[slot] = 0;
    }
    unpage(c, s->device_context, s->device_bus);
    unpage(c, s->input_context, s->input_bus);
    s->device_context = NULL;
    s->input_context = NULL;
}

int xhci_slot_disable(struct xhci_controller *c, uint32_t slot)
{
    struct xhci_slot *s = slot_of(c, slot);
    if (s == NULL || s->closing || !idle(c)) {
        return -1;
    }
    for (uint32_t index = 1; index < XHCI_ENDPOINTS; index++) {
        if (s->endpoint[index] != NULL && s->endpoint[index]->state == XHCI_ENDPOINT_STOPPING) {
            return -1;
        }
    }
    /* New transfers and other calls for the slot are refused while the command is under way. */
    s->closing = true;
    for (uint32_t index = 1; index < XHCI_ENDPOINTS; index++) {
        if (s->endpoint[index] != NULL) {
            s->endpoint[index]->state = XHCI_ENDPOINT_CLOSING;
        }
    }
    int code = command(c, 0, 0, XHCI_TRB_TYPE(XHCI_TRB_DISABLE_SLOT) | slot << 24, NULL);
    if (code != XHCI_CC_SUCCESS && code != XHCI_CC_SLOT_NOT_ENABLED) {
        c->failed = true; /* the device may go on writing */
        return -1;
    }
    slot_release(c, slot, XHCI_ABORTED);
    return code;
}

/* Transfers. */

static bool submit(struct xhci_controller *c, uint32_t slot, uint32_t index,
                   struct xhci_endpoint *e, const struct xhci_trb *blocks, uint32_t count,
                   uint32_t length, bool control, uint64_t serial, void *cookie)
{
    struct xhci_td *td = ring_put(&e->ring, blocks, count);
    if (td == NULL) {
        return false;
    }
    td->cookie = cookie;
    td->length = length;
    td->control = control;
    td->serial = serial;
    if (e->state == XHCI_ENDPOINT_RUNNING) {
        doorbell(c, slot, index);
    }
    return true;
}

/*
 * Writes the blocks for the data in `ranges`, all but the last one chained. Each
 * says how many packets come after it. At least one block, of no length when there
 * is no data. 0 when `room` blocks are too few.
 */
static uint32_t data_blocks(const struct xhci_range *ranges, uint32_t count, uint32_t total,
                            uint32_t max_packet, struct xhci_trb *blocks, uint32_t room)
{
    uint32_t used = 0;
    uint32_t moved = 0;
    uint32_t packets = (total + max_packet - 1) / max_packet;
    for (uint32_t i = 0; i < count || used == 0; i++) {
        uint64_t bus = i < count ? ranges[i].bus : 0;
        uint32_t left = i < count ? ranges[i].length : 0;
        if (left == 0 && count != 0 && !(i + 1 >= count && used == 0)) {
            continue; /* an empty piece adds nothing, unless nothing is all there is */
        }
        do {
            /* A block's data stays inside 64 KiB of addresses. */
            uint32_t edge = XHCI_MAX_TRB_BYTES - (uint32_t)(bus & (XHCI_MAX_TRB_BYTES - 1));
            uint32_t piece = left < edge ? left : edge;
            if (used == room) {
                return 0;
            }
            moved += piece;
            uint32_t after = moved == total ? 0 : packets - moved / max_packet;
            blocks[used++] = (struct xhci_trb){(uint32_t)bus, (uint32_t)(bus >> 32),
                                               piece | (after > 31 ? 31 : after) << 17,
                                               XHCI_TRB_TYPE(XHCI_TRB_NORMAL) | XHCI_TRB_CHAIN};
            bus += piece;
            left -= piece;
        } while (left != 0);
    }
    blocks[used - 1].control &= ~XHCI_TRB_CHAIN;
    return used;
}

/* What the ranges hold together, or more than any transfer may. */
static uint32_t total_of(const struct xhci_range *ranges, uint32_t count)
{
    uint64_t total = 0;
    for (uint32_t i = 0; i < count; i++) {
        total += ranges[i].length;
    }
    return total > XHCI_MAX_TRANSFER ? UINT32_MAX : (uint32_t)total;
}

bool xhci_control(struct xhci_controller *c, uint32_t slot, const uint8_t setup[8],
                  const struct xhci_range *data, uint32_t count, bool in, void *cookie)
{
    struct xhci_endpoint *e = endpoint_of(c, slot, 1);
    uint32_t length = total_of(data, count);
    /* After a stall of endpoint 0 the next request needs no help of the device (USB 2 8.5.3.4),
       so it waits in the ring for xhci_endpoint_reset. */
    if (c->failed || !c->running || e == NULL || e->state == XHCI_ENDPOINT_CLOSING ||
        length != ((uint32_t)setup[6] | (uint32_t)setup[7] << 8)) {
        return false;
    }
    struct xhci_trb blocks[MAX_TD_BLOCKS];
    uint32_t used = 0;
    blocks[used++] = (struct xhci_trb){(uint32_t)setup[0] | (uint32_t)setup[1] << 8 |
                                           (uint32_t)setup[2] << 16 | (uint32_t)setup[3] << 24,
                                       (uint32_t)setup[4] | (uint32_t)setup[5] << 8 |
                                           (uint32_t)setup[6] << 16 | (uint32_t)setup[7] << 24,
                                       8,
                                       XHCI_TRB_TYPE(XHCI_TRB_SETUP) | XHCI_TRB_IDT |
                                           (length == 0 ? 0
                                            : in        ? 3u << 16
                                                        : 2u << 16)};
    if (length != 0) {
        uint32_t pieces =
            data_blocks(data, count, length, e->max_packet, blocks + used, MAX_TD_BLOCKS - 2);
        if (pieces == 0) {
            return false;
        }
        /* The first block of the data stage names the stage and its direction. */
        blocks[used].control = (blocks[used].control & XHCI_TRB_CHAIN) |
                               XHCI_TRB_TYPE(XHCI_TRB_DATA) | (in ? XHCI_TRB_IN : 0);
        for (uint32_t i = 0; i < pieces; i++) {
            blocks[used++].control |= XHCI_TRB_ISP;
        }
    }
    /* The status stage goes the other way than the data, and in without data. */
    blocks[used++] = (struct xhci_trb){0, 0, 0,
                                       XHCI_TRB_TYPE(XHCI_TRB_STATUS) | XHCI_TRB_IOC |
                                           (length != 0 && in ? 0 : XHCI_TRB_IN)};
    return submit(c, slot, 1, e, blocks, used, length, true, 0, cookie);
}

bool xhci_transfer(struct xhci_controller *c, uint32_t slot, uint32_t index,
                   const struct xhci_range *ranges, uint32_t count, void *cookie)
{
    struct xhci_endpoint *e = index >= 2 ? endpoint_of(c, slot, index) : NULL;
    uint32_t total = total_of(ranges, count);
    if (c->failed || !c->running || e == NULL ||
        (e->state != XHCI_ENDPOINT_RUNNING && e->state != XHCI_ENDPOINT_STOPPING) ||
        total > XHCI_MAX_TRANSFER) {
        return false;
    }
    struct xhci_trb blocks[MAX_TD_BLOCKS];
    uint32_t used = data_blocks(ranges, count, total, e->max_packet, blocks, MAX_TD_BLOCKS - 1);
    if (used == 0) {
        return false;
    }
    /* The event data block ends the descriptor and says how much moved in all of it. */
    uint64_t serial = ++c->serial;
    blocks[used - 1].control |= XHCI_TRB_CHAIN | XHCI_TRB_ENT;
    blocks[used++] = (struct xhci_trb){(uint32_t)serial, (uint32_t)(serial >> 32), 0,
                                       XHCI_TRB_TYPE(XHCI_TRB_EVENT_DATA_TRB) | XHCI_TRB_IOC};
    return submit(c, slot, index, e, blocks, used, total, false, serial, cookie);
}

/* The controller. */

bool xhci_failed(const struct xhci_controller *c)
{
    return c->failed;
}

/* The extended capability with `id` after `from` (0 for the first), or 0 (7). */
static uint32_t capability(struct xhci_controller *c, uint32_t id, uint32_t from)
{
    uint32_t offset = from == 0 ? c->extended : 0;
    uint32_t seen = 0;
    if (from != 0) {
        uint32_t next = (rd(c, from) >> 8) & 0xffu;
        offset = next != 0 ? from + next * 4 : 0;
    }
    /* A list that goes round, or out of the registers, ends here. */
    while (offset != 0 && offset <= c->mmio_size - 4 && seen++ < 64) {
        uint32_t header = rd(c, offset);
        if (header == UINT32_MAX) {
            return 0;
        }
        if ((header & 0xffu) == id) {
            return offset;
        }
        uint32_t next = (header >> 8) & 0xffu;
        offset = next != 0 ? offset + next * 4 : 0;
    }
    return 0;
}

bool xhci_init(struct xhci_controller *c, const struct xhci_host *host, uint32_t mmio_size)
{
    uint8_t *bytes = (uint8_t *)c;
    for (size_t i = 0; i < sizeof(*c); i++) {
        bytes[i] = 0;
    }
    c->host = *host;
    c->mmio_size = mmio_size;
    if (mmio_size < 0x40) {
        return false;
    }
    uint32_t first = rd(c, XHCI_CAPLENGTH);
    uint32_t structural1 = rd(c, XHCI_HCSPARAMS1);
    uint32_t structural2 = rd(c, XHCI_HCSPARAMS2);
    uint32_t capabilities = rd(c, XHCI_HCCPARAMS1);
    if (first == UINT32_MAX) {
        return false;
    }
    c->op = first & 0xffu;
    c->doorbell = rd(c, XHCI_DBOFF) & ~3u;
    c->runtime = rd(c, XHCI_RTSOFF) & ~0x1fu;
    c->max_slots = structural1 & 0xffu;
    c->max_ports = structural1 >> 24;
    c->wide = (capabilities & XHCI_HCC_AC64) != 0;
    c->context_size = (capabilities & XHCI_HCC_CSZ) != 0 ? 64 : 32;
    c->scratchpads = ((structural2 >> 21) & 0x1fu) << 5 | structural2 >> 27;
    c->extended = (capabilities >> 16) * 4;
    /* Every register block lies inside what is mapped. */
    uint64_t size = mmio_size;
    if (c->op < 0x20 || (c->op & 3u) != 0 || c->max_slots == 0 || c->max_ports == 0 ||
        (uint64_t)c->op + XHCI_PORTSC(c->max_ports) + 0x10 > size ||
        (uint64_t)c->runtime + 0x40 > size || c->runtime < 0x20 || c->doorbell < 0x20 ||
        (uint64_t)c->doorbell + 4 * ((uint64_t)c->max_slots + 1) > size ||
        c->extended > mmio_size - 4) {
        return false;
    }
    /* One page names the scratchpad pages; 4 KiB pages are a must. */
    if (c->scratchpads > XHCI_PAGE / 8 || (rd(c, c->op + XHCI_PAGESIZE) & 1u) == 0) {
        return false;
    }
    /* Which ports speak which protocol (7.2). */
    for (uint32_t at = capability(c, 2, 0); at != 0 && c->protocols < 8;
         at = capability(c, 2, at)) {
        if (at > mmio_size - 12) {
            break;
        }
        uint32_t ports = rd(c, at + 8);
        struct xhci_protocol *p = &c->protocol[c->protocols];
        p->major = (uint8_t)(rd(c, at) >> 24);
        p->first = (uint8_t)ports;
        p->count = (uint8_t)(ports >> 8);
        if (p->first != 0 && p->count != 0 && (uint32_t)p->first + p->count - 1 <= c->max_ports) {
            c->protocols++;
        }
    }
    /* A controller that went in between answered with ones, and the list may be cut. One that names
     * no ports at all is of no use, and the hubs would lose theirs. */
    return c->protocols != 0 && rd(c, XHCI_CAPLENGTH) != UINT32_MAX;
}

bool xhci_start(struct xhci_controller *c)
{
    if (c->running || c->failed) {
        return false;
    }
    /* The firmware gives the controller up when asked (7.1.1); one that does not loses it anyway.
     */
    uint32_t legacy = capability(c, 1, 0);
    if (legacy != 0) {
        wr(c, legacy, rd(c, legacy) | 1u << 24);
        settle(c, legacy, 1u << 16, 0, 1000);
        /* Nor does the controller call it any more: the enables go, and 1 clears what it was to be
         * called for (7.1.2). */
        if (legacy <= c->mmio_size - 8) {
            wr(c, legacy + 4, (rd(c, legacy + 4) & ~0xe011u) | 7u << 29);
        }
    }
    /* Before it is ready no register of this block may be written (5.4.2). */
    if (!settle(c, c->op + XHCI_USBSTS, XHCI_STS_CNR, 0, 1000)) {
        goto fail;
    }
    wr(c, c->op + XHCI_USBCMD, rd(c, c->op + XHCI_USBCMD) & ~XHCI_CMD_RUN);
    if (!settle(c, c->op + XHCI_USBSTS, XHCI_STS_HALTED, XHCI_STS_HALTED, 100)) {
        goto fail;
    }
    /* The firmware may have left the way to memory open. Until here the controller was its own. */
    c->host.reach_memory(c->host.context, false);
    wr(c, c->op + XHCI_USBCMD, XHCI_CMD_RESET);
    if (!settle(c, c->op + XHCI_USBCMD, XHCI_CMD_RESET, 0, 1000) ||
        !settle(c, c->op + XHCI_USBSTS, XHCI_STS_CNR, 0, 1000)) {
        goto fail;
    }
    /* It has forgotten every address it was given before. */
    c->host.reach_memory(c->host.context, true);

    c->slots = c->host.alloc(c->host.context, ((size_t)c->max_slots + 1) * sizeof(*c->slots));
    c->dcbaa = page(c, &c->dcbaa_bus);
    c->events = page(c, &c->events_bus);
    c->event_table = page(c, &c->event_table_bus);
    if (c->slots == NULL || c->dcbaa == NULL || c->events == NULL || c->event_table == NULL ||
        !ring_make(c, &c->command, 1)) {
        goto fail;
    }
    if (c->scratchpads != 0) {
        c->scratchpad = c->host.alloc(c->host.context, c->scratchpads * sizeof(*c->scratchpad));
        c->scratchpad_array = page(c, &c->scratchpad_array_bus);
        if (c->scratchpad == NULL || c->scratchpad_array == NULL) {
            goto fail;
        }
        for (uint32_t i = 0; i < c->scratchpads; i++) {
            c->scratchpad[i].trbs = page(c, &c->scratchpad[i].bus);
            if (c->scratchpad[i].trbs == NULL) {
                goto fail;
            }
            c->scratchpad_array[i] = c->scratchpad[i].bus;
        }
        c->dcbaa[0] = c->scratchpad_array_bus;
    }
    c->event_table[0] = c->events_bus;
    c->event_table[1] = XHCI_SEGMENT_TRBS;
    c->event_dequeue = 0;
    c->event_cycle = 1;
    publish();

    wr(c, c->op + XHCI_CONFIG, c->max_slots);
    wr64(c, c->op + XHCI_DCBAAP, c->dcbaa_bus);
    wr64(c, c->op + XHCI_CRCR, c->command.segment[0].bus | XHCI_CRCR_RCS);
    wr(c, c->runtime + XHCI_ERSTSZ, 1);
    wr64(c, c->runtime + XHCI_ERDP, c->events_bus);
    wr64(c, c->runtime + XHCI_ERSTBA, c->event_table_bus);
    wr(c, c->runtime + XHCI_IMOD, 200); /* at most one interrupt in 50 microseconds */
    wr(c, c->runtime + XHCI_IMAN, XHCI_IMAN_ENABLE | XHCI_IMAN_PENDING);
    wr(c, c->op + XHCI_USBCMD, XHCI_CMD_RUN | XHCI_CMD_INTE);
    if (!settle(c, c->op + XHCI_USBSTS, XHCI_STS_HALTED, 0, 100)) {
        goto fail;
    }
    c->running = true;
    return true;

fail:
    xhci_stop(c);
    c->failed = true;
    return false;
}

void xhci_stop(struct xhci_controller *c)
{
    c->running = false;
    /* One that is gone reads as all ones, and one that is not ready has nothing of ours. */
    if (c->op != 0 && (rd(c, c->op + XHCI_USBSTS) & XHCI_STS_CNR) == 0) {
        wr(c, c->op + XHCI_USBCMD, 0);
        if (!settle(c, c->op + XHCI_USBSTS, XHCI_STS_HALTED, XHCI_STS_HALTED, 100)) {
            wr(c, c->op + XHCI_USBCMD, XHCI_CMD_RESET);
            settle(c, c->op + XHCI_USBCMD, XHCI_CMD_RESET, 0, 1000);
        }
    }
    /* Whatever it said: from here it writes nowhere, so the memory can be given back. */
    if (c->op != 0) {
        c->host.reach_memory(c->host.context, false);
    }
    if (c->slots != NULL) {
        for (uint32_t slot = 1; slot <= c->max_slots; slot++) {
            if (c->slots[slot].enabled) {
                slot_release(c, slot, XHCI_LOST);
            }
        }
        c->host.free(c->host.context, c->slots, ((size_t)c->max_slots + 1) * sizeof(*c->slots));
        c->slots = NULL;
    }
    if (c->scratchpad != NULL) {
        for (uint32_t i = 0; i < c->scratchpads; i++) {
            unpage(c, c->scratchpad[i].trbs, c->scratchpad[i].bus);
        }
        c->host.free(c->host.context, c->scratchpad, c->scratchpads * sizeof(*c->scratchpad));
        c->scratchpad = NULL;
    }
    unpage(c, c->scratchpad_array, c->scratchpad_array_bus);
    unpage(c, c->dcbaa, c->dcbaa_bus);
    unpage(c, c->events, c->events_bus);
    unpage(c, c->event_table, c->event_table_bus);
    c->scratchpad_array = NULL;
    c->dcbaa = NULL;
    c->events = NULL;
    c->event_table = NULL;
    ring_free(c, &c->command);
    c->command.td_count = 0;
    c->command.used = 0;
}

/* Ports. */

static bool port_ok(const struct xhci_controller *c, uint32_t port)
{
    return c->running && !c->failed && port >= 1 && port <= c->max_ports;
}

uint32_t xhci_port_status(struct xhci_controller *c, uint32_t port)
{
    if (!port_ok(c, port)) {
        return 0;
    }
    uint32_t value = rd(c, c->op + XHCI_PORTSC(port));
    return value == UINT32_MAX ? 0 : value;
}

void xhci_port_acknowledge(struct xhci_controller *c, uint32_t port, uint32_t changes)
{
    if (port_ok(c, port)) {
        uint32_t keep = xhci_port_status(c, port) & XHCI_PORT_KEEP;
        wr(c, c->op + XHCI_PORTSC(port), keep | (changes & XHCI_PORT_CHANGES));
    }
}

void xhci_port_reset(struct xhci_controller *c, uint32_t port, bool warm)
{
    if (port_ok(c, port)) {
        uint32_t keep = xhci_port_status(c, port) & XHCI_PORT_KEEP;
        wr(c, c->op + XHCI_PORTSC(port), keep | (warm ? XHCI_PORT_WARM_RESET : XHCI_PORT_RESET));
    }
}

void xhci_port_disable(struct xhci_controller *c, uint32_t port)
{
    if (port_ok(c, port)) {
        uint32_t keep = xhci_port_status(c, port) & XHCI_PORT_KEEP;
        wr(c, c->op + XHCI_PORTSC(port), keep | XHCI_PORT_ENABLED);
    }
}

void xhci_port_power(struct xhci_controller *c, uint32_t port, bool on)
{
    if (port_ok(c, port)) {
        uint32_t keep = xhci_port_status(c, port) & XHCI_PORT_KEEP & ~XHCI_PORT_POWER;
        wr(c, c->op + XHCI_PORTSC(port), keep | (on ? XHCI_PORT_POWER : 0));
    }
}

uint32_t xhci_port_protocol(const struct xhci_controller *c, uint32_t port)
{
    for (uint32_t i = 0; i < c->protocols; i++) {
        if (port >= c->protocol[i].first && port - c->protocol[i].first < c->protocol[i].count) {
            return c->protocol[i].major;
        }
    }
    return 0;
}
