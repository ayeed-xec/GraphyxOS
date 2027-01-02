/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The xHCI core against a model of a controller. The model does what the
 * specification says until a test tells it to lie: events that name no
 * transfer, commands that never answer, slots that are not there, registers
 * that read as all ones. Whatever it does, every transfer that was taken ends
 * exactly once, nothing is read or written outside what was allocated (the
 * sanitizers watch), and nothing allocated is left after xhci_stop.
 */
#include "devices.h"
#include "roothub.h"
#include "xhci.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long checks, failures;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(x)) {                                                                                \
            failures++;                                                                            \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);                                    \
        }                                                                                          \
    } while (0)

/* What the driver leaves for a controller that answers truly. fuzz.c, whose controller lies about
   commands, asks for it only until then. */
#ifndef CHECK_LEFT
#define CHECK_LEFT(x) CHECK(x)
#endif

/* Memory the controller can reach: the model finds a page by its bus address. */
#define PAGES 4096
static struct {
    void *memory;
    uint64_t bus;
} pages[PAGES];
static unsigned long live_pages, live_allocs, allocations, fail_at;
static unsigned long held; /* pages the test itself holds */
static bool high_memory;

static bool refuse(void)
{
    allocations++;
    return fail_at != 0 && allocations == fail_at;
}

static void *page_alloc(void *context, uint64_t *bus)
{
    (void)context;
    if (refuse()) {
        return NULL;
    }
    for (unsigned i = 0; i < PAGES; i++) {
        if (pages[i].memory == NULL) {
            pages[i].memory = aligned_alloc(XHCI_PAGE, XHCI_PAGE);
            memset(pages[i].memory, 0, XHCI_PAGE);
            pages[i].bus = (high_memory ? 0x100000000ull : 0x10000000ull) + (uint64_t)i * XHCI_PAGE;
            *bus = pages[i].bus;
            live_pages++;
            return pages[i].memory;
        }
    }
    return NULL;
}

static void page_free(void *context, void *memory, uint64_t bus)
{
    (void)context;
    for (unsigned i = 0; i < PAGES; i++) {
        if (pages[i].memory == memory) {
            CHECK(pages[i].bus == bus);
            free(memory);
            pages[i].memory = NULL;
            live_pages--;
            return;
        }
    }
    CHECK(memory == NULL); /* a page that was not allocated is freed */
}

/* `length` bytes at a bus address, or NULL: the model never leaves a page. */
static void *mem(uint64_t bus, uint32_t length)
{
    for (unsigned i = 0; i < PAGES; i++) {
        if (pages[i].memory != NULL && bus >= pages[i].bus &&
            bus + length <= pages[i].bus + XHCI_PAGE) {
            return (uint8_t *)pages[i].memory + (bus - pages[i].bus);
        }
    }
    return NULL;
}

static void *plain_alloc(void *context, size_t size)
{
    (void)context;
    if (refuse()) {
        return NULL;
    }
    live_allocs++;
    return calloc(1, size);
}

static void plain_free(void *context, void *memory, size_t size)
{
    (void)context;
    (void)size;
    live_allocs--;
    free(memory);
}

/* The model. */
#define OP 0x20u
#define RUNTIME 0x1000u
#define DOORBELL 0x2000u
#define EXTENDED 0x800u
#define MMIO 0x3000u
#define SLOTS 8u
#define PORTS 8u

static void (*on_wait)(void);

enum { EP_OFF, EP_RUNNING, EP_HALTED, EP_STOPPED };

static struct model {
    uint32_t usbcmd, usbsts, config, iman, erstsz, context_size, scratchpads;
    uint32_t portsc[PORTS + 1];
    uint64_t crcr, dcbaap, erstba, erdp, command, events;
    uint32_t command_cycle, event_enqueue, event_cycle, event_size;
    bool slot[SLOTS + 1], addressed[SLOTS + 1];
    uint32_t packet[SLOTS + 1];     /* of endpoint 0 */
    uint32_t payload;               /* of the endpoint read last, in one interval */
    uint32_t context[SLOTS + 1][3]; /* of a slot, as the driver gave it last */
    struct {
        uint32_t state, cycle;
        uint64_t dequeue;
        uint32_t ready; /* reports an interrupt endpoint has to give */
        uint32_t count; /* packets since DATA0, which the controller keeps for it */
    } ep[SLOTS + 1][XHCI_ENDPOINTS];
    uint32_t sequence; /* the next report's number */
    bool reach;        /* it may use memory */
    uint32_t news;     /* events posted since the driver said how far it read */
    /* How it lies. */
    bool gone, hang, deaf, never_ready, never_halts, loop_capabilities, no_page, wild_links;
    bool no_protocols, no_ports;
    uint32_t firmware;   /* what it is to be called for */
    uint32_t goes_after; /* so many reads, when it is not 0 */
    bool refuse_address, may_disable, late, never_lets_go;
    bool slow, owed;     /* it answers a command only once time has passed */
    uint32_t hang_on;    /* the type of command it hangs on, when not 0 */
    uint32_t not_ready;  /* so many times it says so, and may not be written to */
    uint32_t first;      /* the length of the capability registers, when not OP */
    uint32_t still_runs; /* so many reads of CRCR say that the ring still runs */
    uint32_t warm_resets;
    uint32_t stall_control; /* control transfers to stall */
    uint32_t short_by;      /* bytes a control data stage stays short */
    uint32_t short_lie;     /* what it says it stayed short by, when not 0 */
    uint32_t give_slot;     /* the slot Enable Slot names, when not 0 */
    uint32_t command_code;  /* the code commands get, when not 0 */
    uint32_t ports;
    unsigned long commands, doorbells;
    /* The data blocks of the last transfer that an interrupt endpoint answered. */
    uint32_t blocks, block_length[8], block_after[8];
    uint64_t block_bus[8];
} m;

/*
 * Memory as a CPU may see it that reads ahead: of an event the word with the cycle bit
 * comes first, and the others only after the next barrier.
 */
static struct {
    struct xhci_trb *place, event;
    uint32_t seen;
} late[XHCI_SEGMENT_TRBS];
static uint32_t lates;

void model_observed(void);
void model_observed(void)
{
    uint32_t kept = 0;
    for (uint32_t i = 0; i < lates; i++) {
        if (late[i].seen++ == 0) {
            late[i].place->control = late[i].event.control;
            late[kept++] = late[i];
        }
        else {
            *late[i].place = late[i].event;
        }
    }
    lates = kept;
}

static void post(uint32_t lo, uint32_t hi, uint32_t status, uint32_t control)
{
    struct xhci_trb *ring = mem(m.events, XHCI_PAGE);
    if (ring == NULL || m.event_size == 0) {
        return;
    }
    CHECK(++m.news < m.event_size); /* else the ring is full */
    struct xhci_trb *e = &ring[m.event_enqueue];
    struct xhci_trb event = {lo, hi, status, (control & ~1u) | m.event_cycle};
    if (m.late && lates < XHCI_SEGMENT_TRBS) {
        late[lates].place = e;
        late[lates].event = event;
        late[lates++].seen = 0;
    }
    else {
        *e = event;
    }
    if (++m.event_enqueue == m.event_size) {
        m.event_enqueue = 0;
        m.event_cycle ^= 1;
    }
    m.iman |= XHCI_IMAN_PENDING;
    m.usbsts |= XHCI_STS_EINT;
}

/* The block at `*at` that is the controller's, links followed; NULL for none. */
static struct xhci_trb *take(uint64_t *at, uint32_t *cycle, uint64_t *where)
{
    for (int hops = 0; hops < 8; hops++) {
        struct xhci_trb *trb = mem(*at, sizeof(*trb));
        if (trb == NULL || (trb->control & 1u) != *cycle) {
            return NULL;
        }
        if (XHCI_TRB_TYPE_OF(trb->control) == XHCI_TRB_LINK) {
            /* It belongs to the descriptor of the block before it, or to none. */
            CHECK_LEFT((trb->control & XHCI_TRB_CHAIN) == (trb[-1].control & XHCI_TRB_CHAIN));
        }
        else {
            *where = *at;
            *at += sizeof(*trb);
            return trb;
        }
        *at = (uint64_t)trb->parameter_hi << 32 | (trb->parameter_lo & ~0xfu);
        if (trb->control & XHCI_TRB_TOGGLE) {
            *cycle ^= 1;
        }
    }
    return NULL;
}

static void read_endpoint(uint32_t slot, uint32_t index, uint64_t input)
{
    uint32_t *words = mem(input + (uint64_t)(index + 1) * m.context_size, 20);
    if (words != NULL) {
        m.ep[slot][index].state = EP_RUNNING;
        m.ep[slot][index].dequeue = (uint64_t)words[3] << 32 | (words[2] & ~0xfu);
        m.ep[slot][index].cycle = words[2] & 1u;
        m.ep[slot][index].ready = 0;
        m.ep[slot][index].count = 0;
        m.payload = words[4] >> 16;
    }
}

static void read_slot(uint32_t slot, uint64_t input)
{
    uint32_t *words = mem(input + m.context_size, 12);
    CHECK_LEFT(words != NULL);
    if (words != NULL) {
        memcpy(m.context[slot], words, sizeof(m.context[slot]));
    }
}

/* A device with a route hangs on a port of a hub that said it is one (4.5.2). */
static bool behind_a_hub(uint32_t slot)
{
    uint32_t route = m.context[slot][0] & 0xfffffu, above = 0, port = route;
    for (uint32_t shift = 0; shift < 20; shift += 4) {
        if (route >> shift != 0) {
            above = route & ((1u << shift) - 1);
            port = route >> shift;
        }
    }
    for (uint32_t i = 1; i <= SLOTS && route != 0; i++) {
        if (i != slot && m.addressed[i] && (m.context[i][0] & 0xfffffu) == above &&
            ((m.context[i][1] ^ m.context[slot][1]) & 0xff0000u) == 0) {
            return (m.context[i][0] & XHCI_SLOT_HUB) != 0 && m.context[i][1] >> 24 >= port;
        }
    }
    return route == 0;
}

static void run_commands(void)
{
    uint64_t where = 0;
    struct xhci_trb *trb;
    while (!m.hang) {
        uint64_t before = m.command;
        uint32_t cycle = m.command_cycle;
        if ((trb = take(&m.command, &m.command_cycle, &where)) == NULL) {
            return;
        }
        uint32_t type = XHCI_TRB_TYPE_OF(trb->control);
        if (m.hang_on != 0 && type == m.hang_on) {
            m.command = before;
            m.command_cycle = cycle;
            m.hang_on = 0;
            m.hang = true;
            return;
        }
        uint32_t slot = XHCI_TRB_SLOT(trb->control);
        uint32_t index = XHCI_TRB_ENDPOINT(trb->control);
        uint64_t parameter = (uint64_t)trb->parameter_hi << 32 | trb->parameter_lo;
        uint32_t code = XHCI_CC_SUCCESS;
        bool known = slot >= 1 && slot <= SLOTS && m.slot[slot];
        m.commands++;
        switch (type) {
        case XHCI_TRB_ENABLE_SLOT:
            slot = 0;
            for (uint32_t i = 1; i <= SLOTS && slot == 0; i++) {
                if (!m.slot[i]) {
                    slot = i;
                }
            }
            if (slot == 0) {
                code = 9; /* no slots */
            }
            else {
                m.slot[slot] = true;
            }
            if (m.give_slot != 0) {
                slot = m.give_slot;
            }
            break;
        case XHCI_TRB_DISABLE_SLOT:
            if (known) {
                m.slot[slot] = false;
                m.addressed[slot] = false;
                memset(m.context[slot], 0, sizeof(m.context[slot]));
                memset(m.ep[slot], 0, sizeof(m.ep[slot]));
            }
            break;
        case XHCI_TRB_ADDRESS_DEVICE:
            if (known) {
                read_slot(slot, parameter);
                uint32_t *zero = mem(parameter + 2 * m.context_size, 8);
                m.packet[slot] = zero != NULL ? zero[1] >> 16 : 0;
                /* One device at a place (4.6.5). */
                for (uint32_t i = 1; i <= SLOTS; i++) {
                    if (i != slot && m.slot[i] && m.addressed[i] &&
                        ((m.context[i][0] ^ m.context[slot][0]) & 0xfffffu) == 0 &&
                        ((m.context[i][1] ^ m.context[slot][1]) & 0xff0000u) == 0) {
                        code = XHCI_CC_TRB;
                    }
                }
                if (m.refuse_address) {
                    code = XHCI_CC_TRANSACTION;
                }
                m.addressed[slot] = code == XHCI_CC_SUCCESS;
                CHECK_LEFT(behind_a_hub(slot));
                read_endpoint(slot, 1, parameter);
            }
            break;
        case XHCI_TRB_CONFIGURE_ENDPOINT: {
            uint32_t *flags = mem(parameter, 8);
            if (known && flags != NULL && (flags[1] & 1u)) {
                read_slot(slot, parameter);
            }
            for (uint32_t i = 2; known && flags != NULL && i < XHCI_ENDPOINTS; i++) {
                if (flags[0] & 1u << i) {
                    m.ep[slot][i].state = EP_OFF;
                }
                if (flags[1] & 1u << i) {
                    read_endpoint(slot, i, parameter);
                }
            }
            break;
        }
        case XHCI_TRB_EVALUATE_CONTEXT: {
            uint32_t *zero = mem(parameter + 2 * m.context_size, 8);
            if (known && zero != NULL) {
                m.packet[slot] = zero[1] >> 16;
            }
            break;
        }
        case XHCI_TRB_RESET_ENDPOINT:
            if (known && m.ep[slot][index].state == EP_HALTED) {
                m.ep[slot][index].state = EP_STOPPED;
                m.ep[slot][index].count = 0;
            }
            else {
                code = XHCI_CC_CONTEXT_STATE;
            }
            break;
        case XHCI_TRB_STOP_ENDPOINT:
            if (known && m.ep[slot][index].state == EP_RUNNING) {
                m.ep[slot][index].state = EP_STOPPED;
                post(0, 0, XHCI_CC_STOPPED_LENGTH_INVALID << 24,
                     XHCI_TRB_TYPE(XHCI_TRB_TRANSFER_EVENT) | index << 16 | slot << 24);
            }
            else {
                code = XHCI_CC_CONTEXT_STATE;
            }
            break;
        case XHCI_TRB_SET_DEQUEUE:
            if (known && m.ep[slot][index].state == EP_STOPPED) {
                m.ep[slot][index].dequeue = parameter & ~0xfull;
                m.ep[slot][index].cycle = (uint32_t)parameter & 1u;
            }
            else {
                code = XHCI_CC_CONTEXT_STATE;
            }
            break;
        default:
            break;
        }
        if (m.command_code != 0) {
            code = m.command_code;
        }
        post((uint32_t)where, (uint32_t)(where >> 32), code << 24,
             XHCI_TRB_TYPE(XHCI_TRB_COMMAND_EVENT) | slot << 24);
    }
}

/* Works off an endpoint's ring: one descriptor after another while the device answers. */
static void run_endpoint(uint32_t slot, uint32_t index)
{
    if (!m.reach) {
        return;
    }
    if (slot < 1 || slot > SLOTS || index < 1 || index >= XHCI_ENDPOINTS || !m.slot[slot]) {
        return;
    }
    if (m.ep[slot][index].state == EP_STOPPED) {
        m.ep[slot][index].state = EP_RUNNING;
    }
    uint32_t target = index << 16 | slot << 24;
    while (m.ep[slot][index].state == EP_RUNNING) {
        uint64_t at = m.ep[slot][index].dequeue, where = 0, last = 0;
        uint32_t cycle = m.ep[slot][index].cycle;
        struct xhci_trb *trb = take(&at, &cycle, &where);
        if (trb == NULL) {
            return;
        }
        if (index == 1) {
            CHECK_LEFT(XHCI_TRB_TYPE_OF(trb->control) == XHCI_TRB_SETUP);
            CHECK_LEFT((trb->control & XHCI_TRB_IDT) != 0 && trb->status == 8);
            uint32_t asked = trb->parameter_hi >> 16;
            if (m.stall_control != 0) {
                m.stall_control--;
                m.ep[slot][index].state = EP_HALTED;
                post((uint32_t)where, (uint32_t)(where >> 32), XHCI_CC_STALL << 24,
                     XHCI_TRB_TYPE(XHCI_TRB_TRANSFER_EVENT) | target);
                return;
            }
            trb = take(&at, &cycle, &where);
            if (trb != NULL && XHCI_TRB_TYPE_OF(trb->control) == XHCI_TRB_DATA) {
                bool in = (trb->control & XHCI_TRB_IN) != 0, more = true, over = false;
                uint32_t gives = asked - (m.short_by < asked ? m.short_by : asked), sum = 0;
                for (uint32_t i = 0; more && trb != NULL; i++) {
                    uint32_t length = trb->status & 0x1ffffu;
                    uint64_t bus = (uint64_t)trb->parameter_hi << 32 | trb->parameter_lo;
                    uint8_t *data = mem(bus, length);
                    CHECK_LEFT(data != NULL && (trb->control & XHCI_TRB_ISP) != 0);
                    CHECK_LEFT(i == 0 || XHCI_TRB_TYPE_OF(trb->control) == XHCI_TRB_NORMAL);
                    sum += length;
                    uint32_t moves = over ? 0 : gives < length ? gives : length;
                    if (data != NULL && in) {
                        memset(data, 0x5a, moves);
                    }
                    gives -= moves;
                    if (moves != length && !over) {
                        over = true; /* a short packet: the rest of the stage is left out */
                        post((uint32_t)where, (uint32_t)(where >> 32),
                             XHCI_CC_SHORT_PACKET << 24 |
                                 (m.short_lie ? m.short_lie : length - moves),
                             XHCI_TRB_TYPE(XHCI_TRB_TRANSFER_EVENT) | target);
                    }
                    more = (trb->control & XHCI_TRB_CHAIN) != 0;
                    trb = take(&at, &cycle, &where);
                }
                CHECK_LEFT(!more && sum == asked);
            }
            CHECK_LEFT(trb != NULL && XHCI_TRB_TYPE_OF(trb->control) == XHCI_TRB_STATUS);
            post((uint32_t)where, (uint32_t)(where >> 32), XHCI_CC_SUCCESS << 24,
                 XHCI_TRB_TYPE(XHCI_TRB_TRANSFER_EVENT) | target);
        }
        else {
            /* An interrupt endpoint answers when it has a report, else not yet. */
            if (m.ep[slot][index].ready == 0) {
                return;
            }
            m.ep[slot][index].ready--;
            m.ep[slot][index].count++;
            uint32_t report = m.sequence++, moved = 0;
            bool gave = false;
            m.blocks = 0;
            while (trb != NULL && XHCI_TRB_TYPE_OF(trb->control) == XHCI_TRB_NORMAL) {
                uint32_t length = trb->status & 0x1ffffu;
                if (m.blocks < 8) {
                    m.block_bus[m.blocks] = (uint64_t)trb->parameter_hi << 32 | trb->parameter_lo;
                    m.block_length[m.blocks] = length;
                    m.block_after[m.blocks] = trb->status >> 17 & 0x1fu;
                }
                m.blocks++;
                uint8_t *data = mem((uint64_t)trb->parameter_hi << 32 | trb->parameter_lo, length);
                CHECK_LEFT((trb->control & XHCI_TRB_CHAIN) != 0 && (length == 0 || data != NULL));
                if (!gave && data != NULL && length >= 4) {
                    memcpy(data, &report, 4);
                    moved = 4;
                    gave = true;
                }
                last = where;
                trb = take(&at, &cycle, &where);
            }
            (void)last;
            CHECK_LEFT(trb != NULL && XHCI_TRB_TYPE_OF(trb->control) == XHCI_TRB_EVENT_DATA_TRB);
            if (trb == NULL) {
                return;
            }
            post(trb->parameter_lo, trb->parameter_hi, XHCI_CC_SHORT_PACKET << 24 | moved,
                 XHCI_TRB_TYPE(XHCI_TRB_TRANSFER_EVENT) | XHCI_TRB_EVENT_DATA | target);
        }
        m.ep[slot][index].dequeue = at;
        m.ep[slot][index].cycle = cycle;
    }
}

static bool firmware_called; /* whether the controller may still call the firmware */
static bool open_at_reset;   /* whether it could reach memory when it was last reset */

static uint32_t model_read(void *context, uint32_t offset)
{
    (void)context;
    CHECK(offset <= MMIO - 4 && offset % 4 == 0);
    if (m.gone || (m.goes_after != 0 && --m.goes_after == 0)) {
        m.gone = true;
        return UINT32_MAX;
    }
    if (offset >= OP + 0x400 && offset < OP + 0x400 + 0x10 * PORTS && (offset - OP) % 0x10 == 0) {
        return m.portsc[(offset - OP - 0x400) / 0x10 + 1];
    }
    switch (offset) {
    case XHCI_CAPLENGTH:
        return (m.first != 0 ? m.first : OP) | 0x0120u << 16;
    case XHCI_HCSPARAMS1:
        return SLOTS | 1u << 8 | m.ports << 24;
    case XHCI_HCSPARAMS2:
        return (m.scratchpads & 0x1fu) << 27 | (m.scratchpads >> 5) << 21;
    case XHCI_HCCPARAMS1:
        return (high_memory ? XHCI_HCC_AC64 : 0) | (m.context_size == 64 ? XHCI_HCC_CSZ : 0) |
               (EXTENDED / 4) << 16;
    case XHCI_DBOFF:
        return DOORBELL;
    case XHCI_RTSOFF:
        return RUNTIME;
    case OP + XHCI_USBCMD:
        return m.usbcmd;
    case OP + XHCI_USBSTS:
        if (m.not_ready != 0) {
            m.not_ready--;
            return m.usbsts | XHCI_STS_CNR;
        }
        return m.usbsts | (m.never_ready ? XHCI_STS_CNR : 0);
    case OP + XHCI_CRCR:
        if (m.still_runs != 0) {
            m.still_runs--;
            return XHCI_CRCR_RUNNING;
        }
        return 0;
    case OP + XHCI_PAGESIZE:
        return m.no_page ? 2 : 1;
    case OP + XHCI_CONFIG:
        return m.config;
    case RUNTIME + XHCI_IMAN:
        return m.iman;
    /* The firmware's capability, then one protocol for each half of the ports. */
    case EXTENDED:
        return 1u | 4u << 8 | 1u << 24;
    case EXTENDED + 16:
        if (m.no_protocols) {
            return 0;
        }
        return 2u | 4u << 8 | 2u << 24;
    case EXTENDED + 4:
        return m.firmware;
    case EXTENDED + 24:
        if (m.no_ports) {
            return 1;
        }
        return 1u | 4u << 8;
    case EXTENDED + 32:
        return 2u | (m.loop_capabilities ? 0xf8u : 0u) << 8 | 3u << 24;
    case EXTENDED + 40:
        if (m.no_ports) {
            return 5;
        }
        return 5u | 4u << 8;
    default:
        return 0;
    }
}

static void model_write(void *context, uint32_t offset, uint32_t value)
{
    (void)context;
    CHECK(offset <= MMIO - 4 && offset % 4 == 0);
    if (m.gone) {
        return;
    }
    /* 5.4.2: none of these before it is ready. */
    CHECK((m.not_ready == 0 && !m.never_ready) || offset < OP || offset >= EXTENDED);
    if (offset >= OP + 0x400 && offset < OP + 0x400 + 0x10 * PORTS && (offset - OP) % 0x10 == 0) {
        uint32_t *port = &m.portsc[(offset - OP - 0x400) / 0x10 + 1];
        /* Enabled and the change bits go when 1 is written; reset enables a connected port. */
        CHECK((value & XHCI_PORT_ENABLED) == 0 || m.may_disable);
        if (value & XHCI_PORT_ENABLED) {
            *port &= ~XHCI_PORT_ENABLED;
        }
        m.warm_resets += (value & XHCI_PORT_WARM_RESET) != 0;
        *port &= ~(value & XHCI_PORT_CHANGES);
        *port = (*port & ~XHCI_PORT_POWER) | (value & XHCI_PORT_POWER);
        if ((value & XHCI_PORT_RESET) && (*port & XHCI_PORT_CONNECTED)) {
            *port |= XHCI_PORT_ENABLED | XHCI_PORT_RESET_CHANGE;
            post((uint32_t)((offset - OP - 0x400) / 0x10 + 1) << 24, 0, XHCI_CC_SUCCESS << 24,
                 XHCI_TRB_TYPE(XHCI_TRB_PORT_EVENT));
        }
        return;
    }
    if (offset >= DOORBELL && offset < DOORBELL + 4 * (SLOTS + 1)) {
        m.doorbells++;
        CHECK_LEFT(offset != DOORBELL || m.still_runs == 0); /* it would be lost */
        if (m.deaf || (m.usbcmd & XHCI_CMD_RUN) == 0) {
            return;
        }
        if (offset == DOORBELL && m.slow) {
            m.owed = true;
        }
        else if (offset == DOORBELL) {
            run_commands();
        }
        else {
            run_endpoint((offset - DOORBELL) / 4, value & 0xffu);
        }
        return;
    }
    switch (offset) {
    case OP + XHCI_USBCMD:
        if (value & XHCI_CMD_RESET) {
            open_at_reset = m.reach;
            if (m.never_lets_go) {
                break; /* not even this stops it */
            }
            bool never = m.never_ready;
            uint32_t ports = m.ports, size = m.context_size, pads = m.scratchpads;
            uint32_t saved[PORTS + 1];
            memcpy(saved, m.portsc, sizeof(saved));
            memset(&m, 0, sizeof(m));
            memcpy(m.portsc, saved, sizeof(saved));
            m.never_ready = never;
            m.ports = ports;
            m.context_size = size;
            m.scratchpads = pads;
            m.usbsts = XHCI_STS_HALTED;
            return;
        }
        m.usbcmd = value;
        if (!m.never_halts) {
            m.usbsts = (m.usbsts & ~XHCI_STS_HALTED) | (value & XHCI_CMD_RUN ? 0 : XHCI_STS_HALTED);
        }
        break;
    case OP + XHCI_USBSTS:
        m.usbsts &= ~(value & (XHCI_STS_EINT | XHCI_STS_PCD));
        break;
    case OP + XHCI_CONFIG:
        m.config = value;
        break;
    case OP + XHCI_CRCR:
        if (m.usbsts & XHCI_STS_HALTED) {
            m.command = value & ~0x3fu;
            m.command_cycle = value & 1u;
        }
        else if ((value & XHCI_CRCR_ABORT) && !m.deaf) {
            /* The command under way ends as aborted, then the ring says it stopped. */
            uint64_t where = 0;
            bool hung = m.hang;
            m.hang = false;
            m.still_runs = 3;
            if (hung && take(&m.command, &m.command_cycle, &where) != NULL) {
                post((uint32_t)where, (uint32_t)(where >> 32), XHCI_CC_COMMAND_ABORTED << 24,
                     XHCI_TRB_TYPE(XHCI_TRB_COMMAND_EVENT));
            }
            post((uint32_t)m.command, (uint32_t)(m.command >> 32),
                 XHCI_CC_COMMAND_RING_STOPPED << 24, XHCI_TRB_TYPE(XHCI_TRB_COMMAND_EVENT));
        }
        break;
    case OP + XHCI_CRCR + 4:
        /* Of a ring that stands still it is the address, whatever is there. */
        CHECK((m.usbsts & XHCI_STS_HALTED) != 0);
        m.command |= (uint64_t)value << 32;
        break;
    case OP + XHCI_DCBAAP:
        m.dcbaap = value;
        break;
    case OP + XHCI_DCBAAP + 4:
        m.dcbaap |= (uint64_t)value << 32;
        break;
    case RUNTIME + XHCI_IMAN:
        m.iman = (m.iman & ~(value & XHCI_IMAN_PENDING)) | (value & 2u);
        break;
    case RUNTIME + XHCI_ERSTSZ:
        m.erstsz = value;
        break;
    case RUNTIME + XHCI_ERSTBA:
        m.erstba = value;
        break;
    case RUNTIME + XHCI_ERSTBA + 4: {
        m.erstba |= (uint64_t)value << 32;
        uint64_t *table = mem(m.erstba, 16);
        CHECK(table != NULL && m.erstsz == 1);
        if (table != NULL) {
            m.events = table[0];
            m.event_size = (uint32_t)table[1];
            m.event_enqueue = 0;
            m.event_cycle = 1;
        }
        break;
    }
    case RUNTIME + XHCI_ERDP:
        m.erdp = value & ~0xfu;
        m.news = m.event_size == 0
                     ? 0
                     : (m.event_enqueue + m.event_size -
                        ((uint32_t)(m.erdp - (uint32_t)m.events) / 16) % m.event_size) %
                           m.event_size;
        break;
    case RUNTIME + XHCI_ERDP + 4:
        m.erdp |= (uint64_t)value << 32;
        break;
    case EXTENDED + 4:
        /* What is reserved stays as it was, and the causes go when 1 is written. */
        CHECK((value & 0x1fff1feeu) == (m.firmware & 0x1fff1feeu));
        m.firmware = (value & 0x1fffffffu) | (m.firmware & ~value & 0xe0000000u);
        firmware_called = (m.firmware & 0xe000e011u) != 0;
        break;
    default:
        break;
    }
}

static void wait_ms(void *context, uint32_t ms)
{
    (void)context;
    (void)ms;
    if (on_wait != NULL) {
        on_wait();
    }
    if (m.owed) {
        m.owed = false;
        run_commands();
    }
}

static void reach_memory(void *context, bool on)
{
    (void)context;
    CHECK(!on || (m.usbsts & XHCI_STS_HALTED) != 0); /* it still knows old addresses otherwise */
    m.reach = on;
}

/* No endpoint of a device that may still be written for. */
static bool still(void)
{
    for (uint32_t slot = 1; slot <= SLOTS; slot++) {
        for (uint32_t index = 2; index < XHCI_ENDPOINTS; index++) {
            if (m.reach && !(m.usbsts & XHCI_STS_HALTED) && m.ep[slot][index].state == EP_RUNNING) {
                return false;
            }
        }
    }
    return true;
}

static uint32_t callback_slot, callback_mode, callback_results[4];
/* What the driver was told. */
#define COOKIES 40000u
static uint8_t ended[COOKIES];
static uint8_t result_of[COOKIES];
static uint32_t bytes_of[COOKIES];
static unsigned long completions, port_events;
static bool port_storm; /* every port event brings the next */
static uint32_t last_port;
static struct xhci_controller c;
static void (*on_done)(uint32_t id);

static void transfer_done(void *context, void *cookie, enum xhci_result result, uint32_t done)
{
    (void)context;
    uint32_t id = (uint32_t)(uintptr_t)cookie;
    CHECK(id < COOKIES && ended[id] == 0);
    CHECK(result != XHCI_LOST || still()); /* its memory is given back now */
    if (id < COOKIES) {
        ended[id]++;
        result_of[id] = (uint8_t)result;
        bytes_of[id] = done;
    }
    completions++;
    if (on_done != NULL) {
        on_done(id);
    }
}

static void port_changed(void *context, uint32_t port)
{
    (void)context;
    CHECK(port >= 1 && port <= PORTS);
    port_events++;
    last_port = port;
    if (port_storm) {
        post(port << 24, 0, 1u << 24, XHCI_TRB_TYPE(XHCI_TRB_PORT_EVENT));
    }
}

static const struct xhci_host host = {
    .read32 = model_read,
    .write32 = model_write,
    .wait_ms = wait_ms,
    .reach_memory = reach_memory,
    .page_alloc = page_alloc,
    .page_free = page_free,
    .alloc = plain_alloc,
    .free = plain_free,
    .transfer_done = transfer_done,
    .port_changed = port_changed,
};

static void fresh(void)
{
    memset(&m, 0, sizeof(m));
    m.usbsts = XHCI_STS_HALTED;
    m.context_size = 32;
    m.ports = PORTS;
    memset(ended, 0, sizeof(ended));
    completions = port_events = 0;
    on_done = NULL;
    on_wait = NULL;
    lates = 0;
    allocations = 0;
    fail_at = 0;
}

static bool up(void)
{
    return xhci_init(&c, &host, MMIO) && xhci_start(&c);
}

static void down(void)
{
    xhci_stop(&c);
    CHECK(live_pages == held);
    CHECK(live_allocs == 0);
}

/* A device on port 1 with its control endpoint and an interrupt endpoint (index 3). */
static bool device(uint32_t *slot)
{
    struct xhci_device_info info = {0, 1, XHCI_SPEED_HIGH, 0, 0, 64};
    struct xhci_endpoint_info in = {XHCI_EP_INTERRUPT_IN, 3, 0, 8};
    return xhci_slot_enable(&c, slot) == XHCI_CC_SUCCESS &&
           xhci_slot_address(&c, *slot, &info) == XHCI_CC_SUCCESS &&
           xhci_endpoint_open(&c, *slot, 3, &in) == XHCI_CC_SUCCESS;
}

static void *buffer;
static uint64_t buffer_bus;

static bool get(uint32_t slot, uint16_t length, uint32_t id)
{
    uint8_t setup[8] = {0x80, 6, 0, 1, 0, 0, (uint8_t)length, (uint8_t)(length >> 8)};
    struct xhci_range data = {buffer_bus, length};
    return xhci_control(&c, slot, setup, &data, length != 0 ? 1 : 0, true, (void *)(uintptr_t)id);
}

static bool listen(uint32_t slot, uint32_t id)
{
    struct xhci_range data = {buffer_bus + 256 + (id % 64) * 8, 8};
    return xhci_transfer(&c, slot, 3, &data, 1, (void *)(uintptr_t)id);
}

static void test_init(void)
{
    fresh();
    CHECK(!xhci_init(&c, &host, 0x20));
    m.first = OP + 1; /* registers that are not at an address of four */
    CHECK(!xhci_init(&c, &host, MMIO));
    m.first = 0;
    CHECK(!xhci_init(&c, &host, OP + 0x400));           /* the ports lie outside */
    CHECK(!xhci_init(&c, &host, DOORBELL + 4 * SLOTS)); /* the last doorbell does */
    m.no_page = true;
    CHECK(!xhci_init(&c, &host, MMIO));
    m.no_page = false;
    m.scratchpads = 600;
    CHECK(!xhci_init(&c, &host, MMIO));
    m.scratchpads = 0;
    m.gone = true;
    CHECK(!xhci_init(&c, &host, MMIO));
    m.gone = false;
    m.no_protocols = true; /* then it has no ports that can be used */
    CHECK(!xhci_init(&c, &host, MMIO));
    m.no_protocols = false;
    m.no_ports = true; /* it has them, and they name none */
    CHECK(!xhci_init(&c, &host, MMIO));
    m.no_ports = false;
    m.loop_capabilities = true; /* a list that never ends is left */
    CHECK(xhci_init(&c, &host, MMIO));
    m.loop_capabilities = false;
    CHECK(xhci_init(&c, &host, MMIO));
    CHECK(c.max_slots == SLOTS && c.max_ports == PORTS && c.context_size == 32);
    CHECK(xhci_port_protocol(&c, 1) == 2 && xhci_port_protocol(&c, 4) == 2);
    CHECK(xhci_port_protocol(&c, 5) == 3 && xhci_port_protocol(&c, 8) == 3);
    CHECK(xhci_port_protocol(&c, 0) == 0 && xhci_port_protocol(&c, 9) == 0);
    down();
}

static void test_start(void)
{
    fresh();
    m.scratchpads = 3;
    CHECK(up());
    CHECK((m.usbcmd & (XHCI_CMD_RUN | XHCI_CMD_INTE)) == (XHCI_CMD_RUN | XHCI_CMD_INTE));
    CHECK(m.config == SLOTS && m.dcbaap == c.dcbaa_bus && m.event_size == XHCI_SEGMENT_TRBS);
    uint64_t *table = mem(m.dcbaap, 8);
    uint64_t *pads = table != NULL ? mem(table[0], 24) : NULL;
    CHECK(pads != NULL && mem(pads[0], XHCI_PAGE) != NULL && mem(pads[2], XHCI_PAGE) != NULL);
    CHECK(!xhci_start(&c)); /* not twice */
    down();
    down(); /* and stopping twice is safe */

    fresh();
    CHECK(xhci_init(&c, &host, MMIO));
    m.not_ready = 5; /* nothing is written to it before */
    m.reach = true;  /* as the firmware may leave it */
    m.firmware = 0xe0000000u | 0xe011u | 0x100000u;
    firmware_called = true;
    CHECK(xhci_start(&c) && m.reach && !open_at_reset && !firmware_called);
    down();
    CHECK(!m.reach);

    /* A controller that never gets ready, one that never halts, memory it cannot address. */
    fresh();
    m.never_ready = true;
    CHECK(!up() && xhci_failed(&c));
    down();
    fresh();
    m.usbsts = 0;
    m.never_halts = true;
    CHECK(!up());
    down();
    fresh();
    high_memory = true;
    CHECK(up()); /* it says it takes 64-bit addresses */
    down();
    fresh();
    CHECK(xhci_init(&c, &host, MMIO));
    c.wide = false;
    CHECK(!xhci_start(&c)); /* it does not, and all memory is high */
    down();
    high_memory = false;
}

static void test_ports(void)
{
    fresh();
    CHECK(up());
    m.portsc[2] = XHCI_PORT_CONNECTED | XHCI_PORT_POWER | XHCI_PORT_CONNECT_CHANGE |
                  XHCI_PORT_ENABLE_CHANGE | 3u << 14;
    CHECK(xhci_port_status(&c, 0) == 0 && xhci_port_status(&c, PORTS + 1) == 0);
    xhci_port_acknowledge(&c, 2, XHCI_PORT_CONNECT_CHANGE);
    /* Only the change that was named goes; power and the indicator stay. */
    CHECK(xhci_port_status(&c, 2) ==
          (XHCI_PORT_CONNECTED | XHCI_PORT_POWER | XHCI_PORT_ENABLE_CHANGE | 3u << 14));
    xhci_port_reset(&c, 2, false);
    xhci_poll(&c);
    CHECK(port_events == 1 && last_port == 2);
    CHECK((xhci_port_status(&c, 2) & XHCI_PORT_ENABLED) != 0);
    m.may_disable = true;
    xhci_port_disable(&c, 2);
    m.may_disable = false;
    CHECK((xhci_port_status(&c, 2) & XHCI_PORT_ENABLED) == 0);
    CHECK((xhci_port_status(&c, 2) & XHCI_PORT_POWER) != 0 && m.warm_resets == 0);
    xhci_port_reset(&c, 6, true);
    CHECK(m.warm_resets == 1);
    xhci_port_power(&c, 2, false);
    CHECK((xhci_port_status(&c, 2) & XHCI_PORT_POWER) == 0);
    /* Port events for ports that are not there reach nobody. */
    post(0, 0, 1u << 24, XHCI_TRB_TYPE(XHCI_TRB_PORT_EVENT));
    post(0xffu << 24, 0, 1u << 24, XHCI_TRB_TYPE(XHCI_TRB_PORT_EVENT));
    xhci_poll(&c);
    CHECK(port_events == 1 && c.strays == 2);
    /* A controller that has a new event each time one is taken: one call ends all the same. */
    port_storm = true;
    post(3u << 24, 0, 1u << 24, XHCI_TRB_TYPE(XHCI_TRB_PORT_EVENT));
    xhci_poll(&c);
    CHECK(port_events == 1 + 4 * XHCI_SEGMENT_TRBS);
    xhci_poll(&c);
    CHECK(port_events == 1 + 8 * XHCI_SEGMENT_TRBS);
    port_storm = false;
    xhci_poll(&c);
    CHECK(port_events == 2 + 8 * XHCI_SEGMENT_TRBS);
    down();
}

static void test_control(void)
{
    uint32_t slot = 0;
    fresh();
    CHECK(up() && device(&slot));
    CHECK(get(slot, 18, 1));
    xhci_poll(&c);
    CHECK(ended[1] == 1 && result_of[1] == XHCI_DONE && bytes_of[1] == 18);
    CHECK(((uint8_t *)buffer)[17] == 0x5a);
    m.short_by = 10;
    CHECK(get(slot, 18, 2));
    xhci_poll(&c);
    CHECK(ended[2] == 1 && result_of[2] == XHCI_DONE && bytes_of[2] == 8);
    /* A data stage that says it left more than was asked for moved nothing, not less than that. */
    m.short_lie = 0xffffff;
    CHECK(get(slot, 18, 8));
    xhci_poll(&c);
    CHECK(ended[8] == 1 && bytes_of[8] == 0);
    m.short_lie = 0;
    m.short_by = 0;
    CHECK(get(slot, 0, 3));
    xhci_poll(&c);
    CHECK(ended[3] == 1 && bytes_of[3] == 0);
    /* What does not fit is not taken: a length the setup does not name, more pieces than a
       descriptor has blocks. */
    uint8_t setup[8] = {0x80, 6, 0, 1, 0, 0, 18, 0};
    struct xhci_range wrong = {buffer_bus, 17}, many[100];
    for (uint32_t i = 0; i < 100; i++) {
        many[i] = (struct xhci_range){buffer_bus + i, 1};
    }
    CHECK(!xhci_control(&c, slot, setup, &wrong, 1, true, (void *)4));
    setup[6] = 100;
    CHECK(!xhci_control(&c, slot, setup, many, 100, true, (void *)4));
    setup[6] = 0;
    CHECK(!xhci_control(&c, slot + 1, setup, NULL, 0, true, (void *)4));
    CHECK(!xhci_control(&c, 0, setup, NULL, 0, true, (void *)4));
    CHECK(!xhci_control(&c, 255, setup, NULL, 0, true, (void *)4));
    /* A stall halts the endpoint; what was queued behind it goes on after the reset. */
    m.stall_control = 1;
    CHECK(get(slot, 18, 5) && get(slot, 18, 6));
    xhci_poll(&c);
    CHECK(ended[5] == 1 && result_of[5] == XHCI_STALLED && ended[6] == 0);
    CHECK(get(slot, 18, 7) && ended[7] == 0); /* one more waits behind it */
    CHECK(xhci_endpoint_reset(&c, slot, 1) == XHCI_CC_SUCCESS);
    xhci_poll(&c);
    CHECK(ended[6] == 1 && result_of[6] == XHCI_DONE && bytes_of[6] == 18);
    CHECK(ended[7] == 1 && result_of[7] == XHCI_DONE);
    CHECK(xhci_endpoint_reset(&c, slot, 1) == -1); /* it is not halted */
    /* Enough transfers to go round the ring many times. */
    for (uint32_t id = 100; id < 3100; id++) {
        CHECK(get(slot, (uint16_t)(id % 3 == 0 ? 0 : 18), id));
        xhci_poll(&c);
        CHECK(ended[id] == 1 && result_of[id] == XHCI_DONE);
    }
    CHECK(c.strays == 0);
    down();
}

static void test_interrupt(void)
{
    uint32_t slot = 0, id = 0;
    fresh();
    CHECK(up() && device(&slot));
    /* Nothing moves until the device has a report; then they arrive in order, none lost. */
    for (id = 0; id < 8; id++) {
        CHECK(listen(slot, id));
    }
    xhci_poll(&c);
    CHECK(completions == 0);
    uint32_t next = 0;
    for (uint32_t round = 0; round < 10000; round++) {
        m.ep[slot][3].ready = 1 + round % 5;
        uint32_t expect = m.ep[slot][3].ready;
        run_endpoint(slot, 3);
        xhci_poll(&c);
        for (uint32_t i = 0; i < expect; i++, next++) {
            uint32_t number = 0;
            memcpy(&number, (uint8_t *)buffer + 256 + (next % 64) * 8, 4);
            CHECK(ended[next] == 1 && bytes_of[next] == 4 && number == next);
            CHECK(listen(slot, id++));
        }
    }
    CHECK(next > 29000 && completions == next && c.strays == 0);
    /* The ring takes only so many; the next one is refused and nothing is owed for it. */
    uint32_t taken = 0;
    while (listen(slot, id + taken)) {
        taken++;
    }
    CHECK(taken == XHCI_MAX_TDS - 8);
    /* Pieces that cross 64 KiB of addresses are split; an empty transfer is one block. */
    struct xhci_range none = {0, 0};
    CHECK(xhci_endpoint_abort(&c, slot, 3) == XHCI_CC_SUCCESS);
    CHECK(completions == next + XHCI_MAX_TDS);
    CHECK(xhci_transfer(&c, slot, 3, &none, 1, (void *)39000));
    CHECK(xhci_transfer(&c, slot, 3, NULL, 0, (void *)39001));
    CHECK(!xhci_transfer(&c, slot, 1, &none, 1, (void *)39002)); /* not the control endpoint */
    CHECK(!xhci_transfer(&c, slot, 2, &none, 1, (void *)39002)); /* not open */
    CHECK(!xhci_transfer(&c, slot, 40, &none, 1, (void *)39002));
    struct xhci_range huge = {0x20000000, 0x1000000};
    CHECK(!xhci_transfer(&c, slot, 3, &huge, 1, (void *)39002));
    CHECK(xhci_endpoint_close(&c, slot, 3) == XHCI_CC_SUCCESS);
    CHECK(ended[39000] == 1 && result_of[39000] == XHCI_ABORTED && ended[39001] == 1);
    CHECK(!listen(slot, 39003));
    down();
}

/* A page of the test's own at this place among the pages, so that its address is known. */
static uint64_t hold_page(unsigned i)
{
    CHECK(pages[i].memory == NULL);
    pages[i].memory = aligned_alloc(XHCI_PAGE, XHCI_PAGE);
    memset(pages[i].memory, 0, XHCI_PAGE);
    pages[i].bus = 0x10000000ull + (uint64_t)i * XHCI_PAGE;
    live_pages++;
    held++;
    return pages[i].bus;
}

static void release_page(unsigned i)
{
    free(pages[i].memory);
    pages[i].memory = NULL;
    live_pages--;
    held--;
}

/* A piece that crosses 64 KiB of addresses goes in two blocks, and each block says how many
   packets of the transfer come after it. Only bulk and interrupt endpoints open. */
static void test_split(void)
{
    uint32_t slot = 0;
    fresh();
    (void)hold_page(15);
    const uint64_t edge = hold_page(16);
    CHECK(edge % XHCI_MAX_TRB_BYTES == 0);
    CHECK(up() && device(&slot));
    /* 52 bytes in packets of 8: seven packets. */
    struct xhci_range pieces[3] = {{edge - 20, 44}, {edge + 200, 0}, {edge + 100, 8}};
    CHECK(xhci_transfer(&c, slot, 3, pieces, 3, (void *)(uintptr_t)39500));
    m.ep[slot][3].ready = 1;
    run_endpoint(slot, 3);
    xhci_poll(&c);
    CHECK(m.blocks == 3);
    CHECK(m.block_bus[0] == edge - 20 && m.block_length[0] == 20 && m.block_after[0] == 5);
    CHECK(m.block_bus[1] == edge && m.block_length[1] == 24 && m.block_after[1] == 2);
    CHECK(m.block_bus[2] == edge + 100 && m.block_length[2] == 8 && m.block_after[2] == 0);
    CHECK(ended[39500] == 1 && result_of[39500] == XHCI_DONE && bytes_of[39500] == 4);
    /* A piece that ends at the edge is one block, and one that starts there too. */
    struct xhci_range before = {edge - 8, 8}, after = {edge, 8};
    CHECK(xhci_transfer(&c, slot, 3, &before, 1, (void *)(uintptr_t)39501));
    m.ep[slot][3].ready = 1;
    run_endpoint(slot, 3);
    CHECK(m.blocks == 1 && m.block_bus[0] == edge - 8 && m.block_length[0] == 8);
    CHECK(xhci_transfer(&c, slot, 3, &after, 1, (void *)(uintptr_t)39502));
    m.ep[slot][3].ready = 1;
    run_endpoint(slot, 3);
    CHECK(m.blocks == 1 && m.block_bus[0] == edge && m.block_length[0] == 8);
    xhci_poll(&c);
    CHECK(ended[39501] == 1 && ended[39502] == 1);
    /* More packets to come than the field can say is said as 31. */
    struct xhci_range many[2] = {{edge - 8, 8}, {edge, 2048}};
    CHECK(xhci_transfer(&c, slot, 3, many, 2, (void *)(uintptr_t)39503));
    m.ep[slot][3].ready = 1;
    run_endpoint(slot, 3);
    xhci_poll(&c);
    CHECK(m.blocks == 2 && m.block_after[0] == 31 && m.block_after[1] == 0);
    CHECK(ended[39503] == 1);

    static const uint8_t others[] = {0, 1, XHCI_EP_CONTROL, 5, 8, 255};
    const unsigned long pages_before = live_pages, allocs_before = live_allocs;
    for (unsigned i = 0; i < sizeof(others); i++) {
        struct xhci_endpoint_info info = {others[i], 3, 0, 8};
        CHECK(xhci_endpoint_open(&c, slot, 4, &info) == -1);
    }
    CHECK(live_pages == pages_before && live_allocs == allocs_before);
    struct xhci_endpoint_info bulk = {XHCI_EP_BULK_OUT, 0, 0, 512};
    CHECK(xhci_endpoint_open(&c, slot, 4, &bulk) == XHCI_CC_SUCCESS);
    release_page(15);
    release_page(16);
    down();
}

/* A data stage in several pieces: what came is counted wherever the device stops. */
static void test_control_pieces(void)
{
    uint32_t slot = 0;
    fresh();
    (void)hold_page(15);
    const uint64_t edge = hold_page(16);
    CHECK(up() && device(&slot));
    uint8_t setup[8] = {0x80, 6, 0, 2, 0, 0, 100, 0};
    /* The second piece crosses 64 KiB of addresses: four blocks. */
    struct xhci_range pieces[3] = {{buffer_bus, 30}, {edge - 20, 50}, {edge + 200, 20}};
    for (uint32_t less = 0; less <= 100; less++) {
        uint32_t id = 39600 + less;
        m.short_by = less;
        memset((uint8_t *)buffer, 0, 64);
        CHECK(xhci_control(&c, slot, setup, pieces, 3, true, (void *)(uintptr_t)id));
        xhci_poll(&c);
        CHECK(ended[id] == 1 && result_of[id] == XHCI_DONE && bytes_of[id] == 100 - less);
        uint32_t here = 100 - less < 30 ? 100 - less : 30;
        CHECK(here == 0 || ((uint8_t *)buffer)[here - 1] == 0x5a);
        CHECK(((uint8_t *)buffer)[here] == 0);
    }
    m.short_by = 0;
    CHECK(xhci_control(&c, slot, setup, pieces, 3, false, (void *)(uintptr_t)39710));
    xhci_poll(&c);
    CHECK(ended[39710] == 1 && bytes_of[39710] == 100 && c.strays == 0);
    release_page(15);
    release_page(16);
    down();
}

/* A hub says what it is in its slot, and what it was told before stays. */
static void test_hub(void)
{
    uint32_t slot = 0;
    fresh();
    CHECK(up() && device(&slot));
    const uint32_t place = m.context[slot][1] & 0x00ffffffu;
    CHECK((m.context[slot][0] & (XHCI_SLOT_HUB | XHCI_SLOT_MTT)) == 0);
    CHECK(xhci_slot_set_hub(&c, slot, 4, 2, true) == XHCI_CC_SUCCESS);
    CHECK((m.context[slot][0] & (XHCI_SLOT_HUB | XHCI_SLOT_MTT)) ==
          (XHCI_SLOT_HUB | XHCI_SLOT_MTT));
    CHECK(m.context[slot][1] == (place | 4u << 24) && (m.context[slot][2] >> 16 & 3u) == 2);
    /* An endpoint that opens later says it again, and its number of contexts. */
    struct xhci_endpoint_info bulk = {XHCI_EP_BULK_OUT, 0, 0, 512};
    CHECK(xhci_endpoint_open(&c, slot, 4, &bulk) == XHCI_CC_SUCCESS);
    CHECK((m.context[slot][0] & XHCI_SLOT_HUB) != 0 && m.context[slot][0] >> 27 == 4);
    CHECK(xhci_slot_set_hub(&c, slot, 7, 0, false) == XHCI_CC_SUCCESS);
    CHECK((m.context[slot][0] & XHCI_SLOT_MTT) == 0 && m.context[slot][1] >> 24 == 7);
    /* What the controller refuses is not said again. */
    m.command_code = XHCI_CC_TRB;
    CHECK(xhci_slot_set_hub(&c, slot, 9, 1, true) == XHCI_CC_TRB);
    m.command_code = 0;
    CHECK(xhci_endpoint_close(&c, slot, 4) == XHCI_CC_SUCCESS);
    CHECK((m.context[slot][0] & XHCI_SLOT_MTT) == 0 && m.context[slot][1] >> 24 == 7);
    CHECK(xhci_slot_set_hub(&c, slot, 0, 0, false) == -1);
    CHECK(xhci_slot_set_hub(&c, slot + 1, 4, 0, false) == -1);
    down();
}

/* Transfers under way end once when their endpoint, their slot or the controller goes. */
static void test_endings(void)
{
    uint32_t slot = 0;
    fresh();
    CHECK(up() && device(&slot));
    CHECK(listen(slot, 1) && listen(slot, 2) && get(slot, 18, 3));
    CHECK(xhci_slot_disable(&c, slot) == XHCI_CC_SUCCESS);
    CHECK(ended[1] == 1 && ended[2] == 1 && result_of[1] == XHCI_ABORTED);
    CHECK(ended[3] == 1); /* done before the slot went, or aborted with it; once */
    CHECK(xhci_slot_disable(&c, slot) == -1 && !listen(slot, 4));
    CHECK(device(&slot) && listen(slot, 5) && listen(slot, 6));
    m.gone = true; /* pulled out of the machine */
    xhci_poll(&c);
    CHECK(xhci_failed(&c) && !listen(slot, 7) && completions == 3);
    uint32_t other = 0;
    CHECK(xhci_slot_enable(&c, &other) == -1 && xhci_endpoint_abort(&c, slot, 3) == -1);
    down();
    CHECK(ended[5] == 1 && ended[6] == 1 && result_of[5] == XHCI_LOST && completions == 5);
}

/* Commands that get no answer, and answers that fit no command. */
static void test_commands(void)
{
    uint32_t slot = 0, other = 0;
    fresh();
    CHECK(up() && device(&slot));
    m.hang = true; /* the controller lets go when told to */
    CHECK(xhci_slot_enable(&c, &other) == XHCI_CC_COMMAND_ABORTED && !xhci_failed(&c));
    CHECK(xhci_slot_enable(&c, &other) == XHCI_CC_SUCCESS && other != slot);
    /* An answer at another address is not the answer: the command still waits, and is aborted. */
    m.hang = true;
    post(0x1230, 0, 1u << 24, XHCI_TRB_TYPE(XHCI_TRB_COMMAND_EVENT) | 6u << 24);
    uint32_t none = 0;
    CHECK(xhci_slot_enable(&c, &none) == XHCI_CC_COMMAND_ABORTED && none == 0 && c.strays == 1);
    m.give_slot = slot; /* a slot we have */
    uint32_t third = 0;
    CHECK(xhci_slot_enable(&c, &third) == -1 && xhci_failed(&c));
    down();

    fresh();
    CHECK(up());
    m.give_slot = 200; /* a slot that is not there */
    CHECK(xhci_slot_enable(&c, &slot) == -1 && xhci_failed(&c));
    down();

    fresh();
    CHECK(up());
    m.deaf = true; /* neither answers nor lets go */
    CHECK(xhci_slot_enable(&c, &slot) == -1 && xhci_failed(&c));
    down();

    fresh();
    CHECK(up() && device(&slot));
    m.command_code = XHCI_CC_TRB; /* every command is refused */
    struct xhci_endpoint_info out = {XHCI_EP_INTERRUPT_OUT, 3, 0, 8};
    CHECK(xhci_endpoint_open(&c, slot, 2, &out) == XHCI_CC_TRB);
    CHECK(c.slots[slot].endpoint[2] == NULL);
    CHECK(listen(slot, 1));
    /* It did not say that it let go of the transfer: that ends with the controller alone. */
    CHECK(xhci_endpoint_abort(&c, slot, 3) == -1 && ended[1] == 0 && xhci_failed(&c));
    CHECK(!listen(slot, 2));
    down();
    CHECK(ended[1] == 1 && result_of[1] == XHCI_LOST);

    fresh();
    CHECK(up() && device(&slot));
    /* Answers to nothing, and to a command at another address. */
    post(0x1234, 0, 1u << 24, XHCI_TRB_TYPE(XHCI_TRB_COMMAND_EVENT) | 3u << 24);
    post((uint32_t)c.command.segment[0].bus, 0, 1u << 24, XHCI_TRB_TYPE(XHCI_TRB_COMMAND_EVENT));
    xhci_poll(&c);
    CHECK(c.strays == 2 && !xhci_failed(&c));
    down();
}

static void finish_late(void)
{
    for (uint32_t i = 0; i < 4; i++) {
        xhci_poll(&c);
    }
}

/* What an event says is read after the bit that says it is there, and never before. */
static void test_late_memory(void)
{
    uint32_t slot = 0;
    fresh();
    CHECK(up());
    m.late = true;
    CHECK(device(&slot));
    for (uint32_t id = 1; id <= 300; id++) {
        CHECK(listen(slot, id) && get(slot, 18, 1000 + id));
        m.ep[slot][3].ready = 1;
        run_endpoint(slot, 3);
        finish_late();
        CHECK(ended[id] == 1 && bytes_of[id] == 4 && ended[1000 + id] == 1);
    }
    CHECK(c.strays == 0);
    down();
}

/*
 * The controller hangs on one kind of command. What it may still use is given back only
 * after it was stopped, or cut off from memory where it does not even stop.
 */
static void test_unconfirmed(void)
{
    static const uint32_t kinds[] = {XHCI_TRB_STOP_ENDPOINT, XHCI_TRB_DISABLE_SLOT,
                                     XHCI_TRB_CONFIGURE_ENDPOINT};
    for (uint32_t i = 0; i < 6 * 3; i++) {
        uint32_t slot = 0;
        fresh();
        CHECK(up() && device(&slot) && listen(slot, 1) && listen(slot, 2));
        unsigned long had = live_pages;
        m.hang_on = kinds[i % 3];
        int code = i % 3 == 0   ? (i % 2 ? xhci_endpoint_abort(&c, slot, 3)
                                         : xhci_endpoint_expire(&c, slot, 3, (void *)1))
                   : i % 3 == 1 ? xhci_slot_disable(&c, slot)
                   : i % 2      ? xhci_endpoint_close(&c, slot, 3)
                                : xhci_endpoint_clear(&c, slot, 3);
        CHECK(code != XHCI_CC_SUCCESS && xhci_failed(&c));
        CHECK(live_pages == had && (still() || completions == 0));
        m.never_halts = i >= 6;
        m.never_lets_go = i >= 12;
        down();
        CHECK(!m.reach && completions == 2 && ended[1] == 1 && ended[2] == 1);
    }
    /* A device that could not be given its address leaves its ring to the slot. */
    uint32_t slot = 0;
    struct xhci_device_info info = {
        .root_port = 2, .speed = XHCI_SPEED_LOW, .max_packet = 8, .route = 0};
    fresh();
    CHECK(up() && xhci_slot_enable(&c, &slot) == XHCI_CC_SUCCESS);
    const unsigned long before = live_pages;
    m.hang_on = XHCI_TRB_ADDRESS_DEVICE;
    CHECK(xhci_slot_address(&c, slot, &info) == XHCI_CC_COMMAND_ABORTED && !xhci_failed(&c));
    CHECK(live_pages == before + XHCI_ENDPOINT_SEGMENTS);
    CHECK(!get(slot, 18, 1) && xhci_slot_disable(&c, slot) == XHCI_CC_SUCCESS);
    CHECK(device(&slot) && get(slot, 18, 2));
    xhci_poll(&c);
    CHECK(ended[2] == 1);
    down();
}

/* Both sides count packets; a cleared endpoint starts anew and an aborted one goes on. */
static void test_counts(void)
{
    uint32_t slot = 0;
    fresh();
    CHECK(up() && device(&slot));
    for (uint32_t id = 1; id <= 3; id++) {
        CHECK(listen(slot, id));
    }
    m.ep[slot][3].ready = 3;
    run_endpoint(slot, 3);
    xhci_poll(&c);
    CHECK(listen(slot, 4) && m.ep[slot][3].count == 3);
    CHECK(xhci_endpoint_abort(&c, slot, 3) == XHCI_CC_SUCCESS && m.ep[slot][3].count == 3);
    CHECK(listen(slot, 5));
    CHECK(xhci_endpoint_clear(&c, slot, 3) == XHCI_CC_SUCCESS && m.ep[slot][3].count == 0);
    CHECK(ended[5] == 1 && result_of[5] == XHCI_ABORTED && listen(slot, 6));
    m.ep[slot][3].ready = 1;
    run_endpoint(slot, 3);
    xhci_poll(&c);
    CHECK(ended[6] == 1 && result_of[6] == XHCI_DONE);
    /* A stall came first and is not known yet. */
    CHECK(listen(slot, 7) && listen(slot, 8));
    struct xhci_ring *ring = &c.slots[slot].endpoint[3]->ring;
    uint64_t at = ring->segment[0].bus + 16ull * ring->td[ring->td_head].first;
    m.ep[slot][3].state = EP_HALTED;
    post((uint32_t)at, (uint32_t)(at >> 32), XHCI_CC_STALL << 24,
         XHCI_TRB_TYPE(XHCI_TRB_TRANSFER_EVENT) | 3u << 16 | slot << 24);
    CHECK(xhci_endpoint_clear(&c, slot, 3) == XHCI_CC_SUCCESS);
    CHECK(result_of[7] == XHCI_STALLED && ended[8] == 1 && result_of[8] == XHCI_ABORTED);
    CHECK(m.ep[slot][3].state == EP_STOPPED && !xhci_endpoint_halted(&c, slot, 3));
    down();
}

/* Transfers that come while an endpoint is stopped, and time that runs out on a halted one. */
static uint32_t waits;
static void come_meanwhile(void)
{
    if (waits++ == 0) {
        CHECK(listen(callback_slot, 11) && xhci_endpoint_close(&c, callback_slot, 3) == -1);
    }
}

static void test_held(void)
{
    uint32_t slot = 0;
    fresh();
    CHECK(up() && device(&slot) && listen(slot, 10));
    callback_slot = slot;
    waits = 0;
    on_wait = come_meanwhile;
    m.slow = true;
    CHECK(xhci_endpoint_abort(&c, slot, 3) == XHCI_CC_SUCCESS && waits != 0);
    on_wait = NULL;
    CHECK(ended[10] == 1 && result_of[10] == XHCI_ABORTED && ended[11] == 0);
    m.ep[slot][3].ready = 1;
    run_endpoint(slot, 3);
    xhci_poll(&c);
    CHECK(ended[11] == 1 && result_of[11] == XHCI_DONE);
    m.slow = false;

    /* The first stalls, and the one behind it runs out of time before anybody clears. */
    CHECK(listen(slot, 12) && listen(slot, 13) && listen(slot, 14));
    struct xhci_ring *ring = &c.slots[slot].endpoint[3]->ring;
    uint64_t at = ring->segment[0].bus + 16ull * ring->td[ring->td_head].first;
    m.ep[slot][3].state = EP_HALTED;
    post((uint32_t)at, (uint32_t)(at >> 32), XHCI_CC_STALL << 24,
         XHCI_TRB_TYPE(XHCI_TRB_TRANSFER_EVENT) | 3u << 16 | slot << 24);
    xhci_poll(&c);
    CHECK(result_of[12] == XHCI_STALLED && xhci_endpoint_halted(&c, slot, 3) && !listen(slot, 15));
    CHECK(xhci_endpoint_expire(&c, slot, 3, (void *)14) == -1); /* it is not first in line */
    CHECK(xhci_endpoint_expire(&c, slot, 3, (void *)13) == XHCI_CC_SUCCESS && ended[13] == 1);
    CHECK(xhci_endpoint_reset(&c, slot, 3) == XHCI_CC_SUCCESS && ended[14] == 0);
    m.ep[slot][3].ready = 1;
    run_endpoint(slot, 3);
    xhci_poll(&c);
    CHECK(ended[14] == 1 && result_of[14] == XHCI_DONE);
    /* Of endpoint 0 the same call takes it back into use: nobody else has to. */
    m.stall_control = 1;
    CHECK(get(slot, 18, 20) && get(slot, 18, 21) && get(slot, 18, 22));
    xhci_poll(&c);
    CHECK(result_of[20] == XHCI_STALLED && ended[21] == 0);
    CHECK(xhci_endpoint_expire(&c, slot, 1, (void *)21) == XHCI_CC_SUCCESS);
    xhci_poll(&c);
    CHECK(ended[21] == 1 && result_of[21] == XHCI_ABORTED);
    CHECK(ended[22] == 1 && result_of[22] == XHCI_DONE && c.strays == 0);
    down();
}

/* Transfer events that name nothing the driver has under way. */
static void test_hostile_events(void)
{
    uint32_t slot = 0;
    fresh();
    CHECK(up() && device(&slot));
    CHECK(listen(slot, 1) && get(slot, 18, 2) == true);
    xhci_poll(&c);
    CHECK(ended[2] == 1 && completions == 1);
    uint32_t type = XHCI_TRB_TYPE(XHCI_TRB_TRANSFER_EVENT);
    uint64_t ring = c.slots[slot].endpoint[3]->ring.segment[0].bus;
    uint64_t serial =
        c.slots[slot].endpoint[3]->ring.td[c.slots[slot].endpoint[3]->ring.td_head].serial;
    uint64_t before = c.strays;
    post(0, 0, 1u << 24, type | 3u << 16);                    /* slot 0 */
    post(0, 0, 1u << 24, type | 3u << 16 | 255u << 24);       /* no such slot */
    post(0, 0, 1u << 24, type | 3u << 16 | (slot + 1) << 24); /* not enabled */
    post(0, 0, 1u << 24, type | 9u << 16 | slot << 24);       /* not open */
    post(0, 0, 1u << 24, type | slot << 24);                  /* endpoint 0 */
    post((uint32_t)serial + 1, 0, 1u << 24 | 4,
         type | 4u | 3u << 16 | slot << 24); /* another serial */
    post((uint32_t)serial, 1, 1u << 24 | 4, type | 4u | 3u << 16 | slot << 24);
    post((uint32_t)serial, 0, 6u << 24, type | 4u | 3u << 16 | slot << 24); /* a stall with data */
    post(0xdeadbee0, 0, 6u << 24, type | 3u << 16 | slot << 24); /* a block outside the ring */
    post((uint32_t)ring + 16 * 200, 0, 6u << 24,
         type | 3u << 16 | slot << 24);                                  /* not of this transfer */
    post((uint32_t)ring + 8, 0, 6u << 24, type | 3u << 16 | slot << 24); /* between two blocks */
    post((uint32_t)ring, 0, 1u << 24,
         type | 3u << 16 | slot << 24); /* success without event data */
    post((uint32_t)ring, 0, 13u << 24 | 3, type | 3u << 16 | slot << 24);
    post(0, 0, 1u << 24, type | 1u << 16 | slot << 24); /* nothing under way there */
    xhci_poll(&c);
    CHECK(c.strays == before + 14 && completions == 1 && !xhci_failed(&c));
    /* More bytes than were asked for count as what was asked for. */
    post((uint32_t)serial, 0, 1u << 24 | 0xffffff, type | 4u | 3u << 16 | slot << 24);
    xhci_poll(&c);
    CHECK(ended[1] == 1 && bytes_of[1] == 8);
    /* The same answer again is an answer to nothing. */
    post((uint32_t)serial, 0, 1u << 24 | 4, type | 4u | 3u << 16 | slot << 24);
    xhci_poll(&c);
    CHECK(completions == 2 && c.strays == before + 15);
    /* An error names its block; the endpoint is halted, and events for it wait for the reset. */
    CHECK(listen(slot, 3) && listen(slot, 4));
    uint64_t at =
        c.slots[slot].endpoint[3]->ring.segment[0].bus +
        16ull * c.slots[slot].endpoint[3]->ring.td[c.slots[slot].endpoint[3]->ring.td_head].first;
    post((uint32_t)at, 0, 4u << 24, type | 3u << 16 | slot << 24);
    post((uint32_t)at + 32, 0, 4u << 24, type | 3u << 16 | slot << 24);
    xhci_poll(&c);
    CHECK(ended[3] == 1 && result_of[3] == XHCI_FAILED && ended[4] == 0);
    /* Success of a control transfer's first two stages is not the end of it; that of the last is.
     */
    m.deaf = true;
    CHECK(get(slot, 18, 5));
    m.deaf = false;
    const struct xhci_ring *zero = &c.slots[slot].endpoint[1]->ring;
    at = zero->segment[0].bus + 16ull * zero->td[zero->td_head].first;
    before = c.strays;
    post((uint32_t)at, 0, 1u << 24, type | 1u << 16 | slot << 24);
    post((uint32_t)at + 16, 0, 1u << 24, type | 1u << 16 | slot << 24);
    xhci_poll(&c);
    CHECK(ended[5] == 0 && c.strays == before + 2);
    post((uint32_t)at + 32, 0, 1u << 24, type | 1u << 16 | slot << 24);
    xhci_poll(&c);
    CHECK(ended[5] == 1 && result_of[5] == XHCI_DONE && bytes_of[5] == 18);
    /* A flood of events ends: one call takes only so many. */
    for (unsigned i = 0; i < 3; i++) {
        for (unsigned n = 0; n < XHCI_SEGMENT_TRBS - 1; n++) {
            post(0, 0, 0, XHCI_TRB_TYPE(XHCI_TRB_WRAP_EVENT));
        }
        xhci_poll(&c);
    }
    CHECK(!xhci_failed(&c));
    down();
    CHECK(ended[4] == 1 && result_of[4] == XHCI_LOST);
}

/* A transfer's owner acts from the callback: it asks again, and it takes things away. */

static void act(uint32_t id)
{
    if (callback_mode == 1 && id < 20000) {
        CHECK(listen(callback_slot, id + 1));
    }
    else if (callback_mode == 2 && id == 30001) {
        /* During an abort: the endpoint and its slot cannot be taken away under it. */
        callback_results[0] = (uint32_t)xhci_endpoint_close(&c, callback_slot, 3);
        callback_results[1] = (uint32_t)xhci_slot_disable(&c, callback_slot);
        callback_results[2] = (uint32_t)xhci_endpoint_abort(&c, callback_slot, 3);
        callback_results[3] = listen(callback_slot, 30050);
    }
}

static void test_callbacks(void)
{
    uint32_t slot = 0;
    fresh();
    CHECK(up() && device(&slot));
    callback_slot = slot;
    callback_mode = 1;
    on_done = act;
    CHECK(listen(slot, 0));
    for (uint32_t round = 0; round < 5000; round++) {
        m.ep[slot][3].ready = 4;
        run_endpoint(slot, 3);
        xhci_poll(&c);
    }
    CHECK(completions == 20000 && ended[19999] == 1 && ended[20000] == 0);
    callback_mode = 2;
    CHECK(xhci_endpoint_abort(&c, slot, 3) == XHCI_CC_SUCCESS); /* 20000 ends */
    CHECK(listen(slot, 30001) && listen(slot, 30002));
    CHECK(xhci_endpoint_abort(&c, slot, 3) == XHCI_CC_SUCCESS);
    CHECK(callback_results[0] == (uint32_t)-1 && callback_results[1] == (uint32_t)-1 &&
          callback_results[2] == (uint32_t)-1 && callback_results[3] == 1);
    /* A transfer that came during the abort is not one of those it ends. */
    CHECK(ended[30001] == 1 && ended[30002] == 1 && ended[30050] == 0);
    CHECK(listen(slot, 30003));
    m.ep[slot][3].ready = 2;
    run_endpoint(slot, 3);
    xhci_poll(&c);
    CHECK(ended[30050] == 1 && result_of[30050] == XHCI_DONE);
    CHECK(ended[30003] == 1 && result_of[30003] == XHCI_DONE);
    on_done = NULL;
    down();
}

/* Events of any shape while transfers are under way. */
static uint64_t seed = 0x243f6a8885a308d3ull;
static uint32_t random32(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (uint32_t)(seed >> 16);
}

static void test_fuzz(uint32_t context_size)
{
    uint32_t slot = 0, id = 0, taken = 0;
    static const uint32_t types[] = {XHCI_TRB_TRANSFER_EVENT,
                                     XHCI_TRB_TRANSFER_EVENT,
                                     XHCI_TRB_COMMAND_EVENT,
                                     XHCI_TRB_PORT_EVENT,
                                     0,
                                     63};
    for (uint32_t round = 0; round < 300; round++) {
        fresh();
        m.context_size = context_size;
        CHECK(up() && device(&slot));
        id = 0;
        taken = 0;
        for (uint32_t step = 0; step < 400 && !xhci_failed(&c); step++) {
            uint32_t what = random32() % 8;
            if (what < 2) {
                taken += listen(slot, id) ? 1 : 0;
                id++;
            }
            else if (what == 2) {
                taken += get(slot, (uint16_t)(random32() % 3 * 9), id) ? 1 : 0;
                id++;
            }
            else if (what == 3) {
                m.ep[slot][3].ready = random32() % 3;
                run_endpoint(slot, 3);
            }
            else if (what == 4) {
                uint32_t pick = random32();
                uint32_t index = pick % 2 ? 3 : 1;
                if (pick / 2 % 2) {
                    xhci_endpoint_abort(&c, slot, index);
                }
                else {
                    xhci_endpoint_reset(&c, slot, index);
                }
            }
            else {
                /* Near misses: real ring addresses and real serials, a little off. */
                uint32_t r[12];
                for (unsigned i = 0; i < 12; i++) {
                    r[i] = random32();
                }
                struct xhci_ring *ring = &c.slots[slot].endpoint[r[0] % 2 ? 3 : 1]->ring;
                uint32_t lo = r[1], hi = r[2] % 4 == 0 ? r[3] : 0;
                if (r[4] % 2) {
                    lo = (uint32_t)ring->segment[0].bus + (r[5] % 260) * (r[6] % 8 ? 16 : 1);
                }
                else if (r[4] % 4 == 0) {
                    lo = (uint32_t)(c.serial - r[5] % 3);
                }
                uint32_t control = XHCI_TRB_TYPE(types[r[7] % 6]) | (r[8] % 2 ? 4u : 0) |
                                   (r[9] % 4 ? (r[9] % 8 < 4 ? 3u : 1u) : r[9] / 8 % 32) << 16 |
                                   (r[10] % 4 ? slot : r[10] / 4 % 256) << 24;
                post(lo, hi, r[11] % 40 << 24 | ((r[11] / 64) & 0xffffff) >> (r[3] % 24), control);
            }
            xhci_poll(&c);
        }
        xhci_stop(&c);
        CHECK(live_pages == held && live_allocs == 0);
        unsigned long once = 0;
        for (uint32_t i = 0; i < id; i++) {
            once += ended[i];
        }
        CHECK(once == taken && completions == taken);
    }
}

/* Every allocation fails in turn: nothing is left, nothing is owed, and what came up works. */
static void test_allocations(void)
{
    unsigned long refused = 0;
    for (unsigned long turn = 1;; turn++) {
        uint32_t slot = 0;
        fresh();
        m.scratchpads = 2;
        fail_at = turn;
        bool whole = up() && device(&slot) && listen(slot, 1);
        bool hit = allocations >= turn;
        if (whole) {
            m.ep[slot][3].ready = 1;
            run_endpoint(slot, 3);
            xhci_poll(&c);
            CHECK(ended[1] == 1);
        }
        CHECK(whole == !hit);
        xhci_stop(&c);
        CHECK(live_pages == held && live_allocs == 0);
        if (!hit) {
            break;
        }
        refused++;
    }
    CHECK(refused >= 12);
    printf("xhci: %lu allocations refused in turn\n", refused);
}

static struct xhci_devices devices;

/* How many slots the table, the core and the controller have: the same. */
static uint32_t slots_held(void)
{
    uint32_t table = 0, core = 0, model = 0;
    for (uint32_t i = 0; i < XHCI_ADDRESSES; i++) {
        table += devices.device[i].slot != 0;
    }
    for (uint32_t i = 1; i <= SLOTS; i++) {
        core += c.slots[i].enabled;
        model += m.slot[i];
    }
    CHECK(table == core && core == model);
    return table;
}

/* A new device at a place gets an address. */
static bool enter(uint32_t hub, uint32_t port, uint32_t speed, uint32_t address)
{
    return xhci_devices_begin(&devices, hub, port, speed, 8) &&
           xhci_devices_bind(&devices, address);
}

static void test_devices(void)
{
    const uint32_t high = XHCI_ROOT_HUB_HIGH, super = XHCI_ROOT_HUB_SUPER;
    fresh();
    CHECK(up());
    xhci_devices_init(&devices, &c);
    CHECK(xhci_devices_root_ports(&devices, high) == 4);
    CHECK(xhci_devices_root_ports(&devices, super) == 4);
    CHECK(xhci_devices_root_ports(&devices, 1) == 0);
    CHECK(xhci_devices_root_port(&devices, high, 1) == 1);
    CHECK(xhci_devices_root_port(&devices, super, 1) == 5);
    CHECK(xhci_devices_root_port(&devices, super, 4) == 8);
    CHECK(xhci_devices_root_port(&devices, super, 5) == 0);
    CHECK(xhci_devices_root_port(&devices, high, 0) == 0);

    /* The hubs keep their ports when the controller is gone and another start finds nothing. */
    m.gone = true;
    struct xhci_controller nobody;
    CHECK(!xhci_init(&nobody, &host, MMIO));
    /* It may also go at any read while it is asked for what it can do. */
    for (uint32_t reads = 1;; reads++) {
        m.gone = false;
        m.goes_after = reads;
        const bool there = xhci_init(&nobody, &host, MMIO);
        CHECK(there == !m.gone);
        if (!m.gone) {
            CHECK(reads > 10 && nobody.protocols == 2);
            break;
        }
    }
    m.goes_after = 0;
    m.gone = true;
    devices.controller = &nobody;
    CHECK(xhci_devices_root_ports(&devices, high) == 4);
    CHECK(xhci_devices_root_port(&devices, super, 4) == 8);
    devices.controller = &c;
    m.gone = false;

    /* A high speed hub at root port 2, a full speed hub on its port 3, a mouse on port 2 there. */
    CHECK(xhci_devices_begin(&devices, high, 2, XHCI_SPEED_HIGH, 64));
    uint32_t hub = xhci_devices_slot(&devices, 0);
    CHECK(hub != 0 && m.packet[hub] == 64 && m.context[hub][1] >> 16 == 2);
    CHECK(get(hub, 18, 1));
    xhci_poll(&c);
    CHECK(xhci_devices_bind(&devices, 10));
    CHECK(xhci_devices_slot(&devices, 0) == 0 && xhci_devices_slot(&devices, 10) == hub);
    CHECK(xhci_devices_set_hub(&devices, 10, 4, 1, true));
    CHECK(m.context[hub][1] >> 24 == 4 && (m.context[hub][0] & XHCI_SLOT_MTT) != 0);
    CHECK(enter(10, 3, XHCI_SPEED_FULL, 11));
    uint32_t slow = xhci_devices_slot(&devices, 11);
    CHECK((m.context[slow][0] & 0xfffff) == 3 && m.context[slow][2] == (hub | 3u << 8));
    CHECK(enter(11, 2, XHCI_SPEED_LOW, 12));
    uint32_t mouse = xhci_devices_slot(&devices, 12);
    CHECK((m.context[mouse][0] & 0xffffff) == (0x23u | XHCI_SPEED_LOW << 20));
    CHECK(m.context[mouse][2] == (hub | 3u << 8)); /* the translator is where the speed changes */
    CHECK(m.context[slow][1] >> 24 == 2);          /* it was told of when it was needed */
    CHECK((m.context[hub][0] & XHCI_SLOT_MTT) != 0 && m.context[hub][1] >> 24 == 4);

    /* The packet size, once it is known. */
    CHECK(xhci_devices_set_max_packet(&devices, 11, 64) && m.packet[slow] == 64);
    unsigned long sent = m.commands;
    CHECK(xhci_devices_set_max_packet(&devices, 11, 64) && m.commands == sent);
    CHECK(!xhci_devices_set_max_packet(&devices, 11, 0));
    CHECK(!xhci_devices_set_max_packet(&devices, 13, 8));

    /* The device at a place is reset: a new slot, the same address, and the old one is gone. */
    CHECK(get(mouse, 18, 2));
    uint32_t held_now = slots_held();
    CHECK(xhci_devices_begin(&devices, 11, 2, XHCI_SPEED_LOW, 8));
    CHECK(ended[2] == 1 && slots_held() == held_now);
    CHECK(xhci_devices_slot(&devices, 12) == 0 && xhci_devices_bind(&devices, 12));
    /* A second device at address 0 puts out the first, which was never given an address. */
    CHECK(xhci_devices_begin(&devices, high, 1, XHCI_SPEED_LOW, 8));
    CHECK(xhci_devices_begin(&devices, high, 3, XHCI_SPEED_LOW, 8));
    CHECK(slots_held() == held_now + 1);
    CHECK(!xhci_devices_bind(&devices, 12) && !xhci_devices_bind(&devices, 0));
    CHECK(!xhci_devices_bind(&devices, 128) && xhci_devices_bind(&devices, 127));
    CHECK(!xhci_devices_bind(&devices, 20)); /* nobody waits for an address */

    /* Places that cannot be. */
    CHECK(!xhci_devices_begin(&devices, high, 5, XHCI_SPEED_HIGH, 64));
    CHECK(!xhci_devices_begin(&devices, high, 0, XHCI_SPEED_HIGH, 64));
    CHECK(!xhci_devices_begin(&devices, high, 4, XHCI_SPEED_SUPER, 512));
    CHECK(!xhci_devices_begin(&devices, super, 1, XHCI_SPEED_HIGH, 64));
    CHECK(!xhci_devices_begin(&devices, 50, 1, XHCI_SPEED_HIGH, 64));
    CHECK(!xhci_devices_begin(&devices, 0, 1, XHCI_SPEED_HIGH, 64));
    CHECK(!xhci_devices_begin(&devices, 130, 1, XHCI_SPEED_HIGH, 64));
    CHECK(!xhci_devices_begin(&devices, UINT32_MAX, 1, XHCI_SPEED_HIGH, 64));
    CHECK(!xhci_devices_begin(&devices, 11, 1, XHCI_SPEED_HIGH, 64)); /* behind full speed */
    CHECK(!xhci_devices_begin(&devices, 12, 1, XHCI_SPEED_LOW, 8));   /* behind low speed */
    CHECK(!xhci_devices_begin(&devices, 10, 1, XHCI_SPEED_SUPER, 512));
    CHECK(!xhci_devices_begin(&devices, 10, 0, XHCI_SPEED_HIGH, 64));
    CHECK(!xhci_devices_begin(&devices, 10, 256, XHCI_SPEED_HIGH, 64));
    CHECK(!xhci_devices_begin(&devices, high, 4, 0, 64));
    CHECK(!xhci_devices_begin(&devices, high, 4, 5, 64));
    CHECK(!xhci_devices_begin(&devices, high, 4, XHCI_SPEED_HIGH, 0));
    CHECK(!xhci_devices_begin(&devices, high, 4, XHCI_SPEED_HIGH, 1024));
    CHECK(!xhci_devices_set_hub(&devices, 11, 4, 0, false)); /* not of high speed */
    CHECK(!xhci_devices_set_hub(&devices, 10, 0, 0, false));
    CHECK(!xhci_devices_set_hub(&devices, 10, 256, 0, false));
    CHECK(!xhci_devices_set_hub(&devices, 0, 4, 0, false));
    CHECK(slots_held() == 4);

    /* A hub goes and takes along what is behind it, also the one without an address. */
    CHECK(xhci_devices_begin(&devices, 11, 7, XHCI_SPEED_LOW, 8));
    CHECK(slots_held() == 5);
    xhci_devices_remove(&devices, 10);
    CHECK(slots_held() == 1 && xhci_devices_slot(&devices, 127) != 0);
    xhci_devices_remove(&devices, 10);
    xhci_devices_remove(&devices, 1000);

    /* Five hubs one behind the other, and no sixth. A port above 15 is 15 in the route. */
    uint32_t at = high;
    for (uint32_t tier = 0; tier <= XHCI_MAX_TIER; tier++) {
        CHECK(enter(at, tier == 2 ? 20 : 1, XHCI_SPEED_HIGH, 30 + tier));
        at = 30 + tier;
    }
    CHECK((m.context[xhci_devices_slot(&devices, at)][0] & 0xfffff) == 0x111f1);
    sent = m.commands;
    CHECK(!xhci_devices_begin(&devices, at, 1, XHCI_SPEED_HIGH, 64));
    CHECK(m.commands == sent); /* the controller was not even asked */
    /* The controller has one slot more; then it has none, and what is there stays. */
    CHECK(enter(super, 1, XHCI_SPEED_SUPER, 40) && slots_held() == SLOTS);
    CHECK(!xhci_devices_begin(&devices, high, 4, XHCI_SPEED_HIGH, 64));
    CHECK(slots_held() == SLOTS);
    xhci_devices_remove(&devices, 30);
    CHECK(slots_held() == 2);
    /* A device that does not take its address leaves no slot behind. */
    m.refuse_address = true;
    CHECK(!xhci_devices_begin(&devices, high, 4, XHCI_SPEED_HIGH, 64));
    CHECK(slots_held() == 2 && xhci_devices_slot(&devices, 0) == 0);
    m.refuse_address = false;
    CHECK(xhci_devices_begin(&devices, high, 4, XHCI_SPEED_HIGH, 64));
    CHECK(!xhci_failed(&c));
    down();
    xhci_devices_forget(&devices);
    CHECK(xhci_devices_slot(&devices, 0) == 0 && xhci_devices_slot(&devices, 40) == 0);
}

/* Devices come, go and are reset in any order; the three sides never differ. */
static void test_devices_random(void)
{
    uint32_t id = 0, came = 0;
    fresh();
    CHECK(up());
    xhci_devices_init(&devices, &c);
    for (uint32_t step = 0; step < 40000; step++) {
        uint32_t what = random32() % 8, address = random32() % 12;
        uint32_t hub = random32() % 3 == 0 ? 128 + step % 2 : address;
        uint32_t some = random32(), other = random32();
        if (what < 3) {
            came += xhci_devices_begin(&devices, hub, some % 4, other % 5, 8);
        }
        else if (what < 5) {
            xhci_devices_bind(&devices, some % 12);
        }
        else if (what == 5) {
            xhci_devices_remove(&devices, address);
        }
        else if (what == 6) {
            xhci_devices_set_hub(&devices, address, some % 5, other % 4, step % 2);
        }
        else {
            uint32_t slot = xhci_devices_slot(&devices, address);
            id = (id + 1) % 30000;
            ended[id] = 0;
            CHECK(get(slot, 18, id) == (slot != 0));
            xhci_poll(&c);
            CHECK(ended[id] == (slot != 0));
        }
        slots_held();
        for (uint32_t i = 0; i < 12; i++) {
            const struct xhci_device *one = &devices.device[i];
            CHECK(one->slot == 0 || one->parent >= 128 || devices.device[one->parent].slot != 0);
        }
    }
    CHECK(!xhci_failed(&c));
    CHECK(came > 1000);
    printf("xhci: %u devices came and went\n", came);
    down();
    /* Every allocation of a device behind a hub fails in turn. */
    for (unsigned long turn = 1;; turn++) {
        fresh();
        CHECK(up());
        xhci_devices_init(&devices, &c);
        allocations = 0;
        fail_at = turn;
        bool whole =
            enter(XHCI_ROOT_HUB_HIGH, 1, XHCI_SPEED_HIGH, 1) && enter(1, 1, XHCI_SPEED_LOW, 2);
        bool hit = allocations >= turn;
        CHECK(whole == !hit && slots_held() <= 2);
        down();
        if (!hit) {
            CHECK(turn > 8);
            break;
        }
    }
}

static void test_describe(void)
{
    struct xhci_endpoint_info info;
    CHECK(xhci_endpoint_index(0, true) == 1 && xhci_endpoint_index(0, false) == 1);
    CHECK(xhci_endpoint_index(1, false) == 2 && xhci_endpoint_index(1, true) == 3);
    CHECK(xhci_endpoint_index(15, true) == 31 && xhci_endpoint_index(16, false) == 0);
    /* A keyboard of each speed. */
    CHECK(xhci_endpoint_describe(XHCI_SPEED_LOW, true, true, 8, 10, 0, &info));
    CHECK(info.type == XHCI_EP_INTERRUPT_IN && info.interval == 6 && info.max_packet == 8);
    CHECK(xhci_endpoint_describe(XHCI_SPEED_HIGH, true, true, 8, 7, 0, &info));
    CHECK(info.interval == 6 && info.max_burst == 0);
    /* The period is never longer than what the device asked for, nor half as long or less. */
    for (uint32_t ms = 1; ms <= 255; ms++) {
        CHECK(xhci_endpoint_describe(XHCI_SPEED_FULL, true, true, 64, ms, 0, &info));
        CHECK(1u << info.interval <= ms * 8 && 2u << info.interval > ms * 8);
    }
    CHECK(xhci_endpoint_describe(XHCI_SPEED_FULL, true, true, 64, 0, 0, &info));
    CHECK(info.interval == 3);
    CHECK(xhci_endpoint_describe(XHCI_SPEED_HIGH, true, false, 64, 0, 0, &info));
    CHECK(info.interval == 0 && info.type == XHCI_EP_INTERRUPT_OUT);
    CHECK(xhci_endpoint_describe(XHCI_SPEED_HIGH, true, true, 64, 255, 0, &info));
    CHECK(info.interval == 15);
    /* High speed says its additional packets in the packet size. */
    CHECK(xhci_endpoint_describe(XHCI_SPEED_HIGH, true, true, 1024 | 2u << 11, 1, 0, &info));
    CHECK(info.max_burst == 2 && info.max_packet == 1024);
    CHECK(!xhci_endpoint_describe(XHCI_SPEED_HIGH, true, true, 1024 | 3u << 11, 1, 0, &info));
    CHECK(xhci_endpoint_describe(XHCI_SPEED_SUPER, false, false, 1024, 0, 15, &info));
    CHECK(info.type == XHCI_EP_BULK_OUT && info.max_burst == 15 && info.interval == 0);
    CHECK(!xhci_endpoint_describe(XHCI_SPEED_SUPER, false, true, 1024, 0, 16, &info));
    CHECK(xhci_endpoint_describe(XHCI_SPEED_FULL, false, true, 64, 0, 9, &info));
    CHECK(info.type == XHCI_EP_BULK_IN && info.max_burst == 0);
    /* What no device may have. */
    CHECK(!xhci_endpoint_describe(XHCI_SPEED_LOW, false, true, 8, 0, 0, &info));
    CHECK(!xhci_endpoint_describe(XHCI_SPEED_LOW, true, true, 9, 1, 0, &info));
    CHECK(!xhci_endpoint_describe(XHCI_SPEED_FULL, true, true, 65, 1, 0, &info));
    CHECK(!xhci_endpoint_describe(XHCI_SPEED_HIGH, false, true, 513, 0, 0, &info));
    CHECK(!xhci_endpoint_describe(XHCI_SPEED_SUPER, true, true, 1025, 1, 0, &info));
    CHECK(!xhci_endpoint_describe(XHCI_SPEED_HIGH, true, true, 0, 1, 0, &info));
    CHECK(!xhci_endpoint_describe(0, true, true, 8, 1, 0, &info));
    CHECK(!xhci_endpoint_describe(5, true, true, 8, 1, 0, &info));
    /* The controller is told what one interval carries: the packet and the additional ones. */
    uint32_t slot = 0;
    fresh();
    CHECK(up() && device(&slot));
    struct xhci_endpoint_info wide = {XHCI_EP_INTERRUPT_IN, 0, 2, 1024};
    CHECK(xhci_endpoint_open(&c, slot, 5, &wide) == XHCI_CC_SUCCESS && m.payload == 3072);
    struct xhci_endpoint_info bulk = {XHCI_EP_BULK_IN, 0, 0, 512};
    CHECK(xhci_endpoint_open(&c, slot, 7, &bulk) == XHCI_CC_SUCCESS && m.payload == 0);
    down();
}

/* One transfer that takes too long is taken back; the ones behind it are not. */
static void test_expire(void)
{
    uint32_t slot = 0;
    fresh();
    CHECK(up() && device(&slot));
    CHECK(listen(slot, 1) && listen(slot, 2) && listen(slot, 3));
    CHECK(xhci_endpoint_expire(&c, slot, 3, (void *)2) == -1); /* not the oldest */
    CHECK(xhci_endpoint_expire(&c, slot, 1, (void *)1) == -1); /* nothing there */
    CHECK(xhci_endpoint_expire(&c, slot, 3, (void *)1) == XHCI_CC_SUCCESS);
    CHECK(ended[1] == 1 && result_of[1] == XHCI_ABORTED && ended[2] == 0 && ended[3] == 0);
    CHECK(m.ep[slot][3].state == EP_RUNNING); /* the doorbell was rung for the next one */
    m.ep[slot][3].ready = 1;
    run_endpoint(slot, 3);
    xhci_poll(&c);
    CHECK(ended[2] == 1 && result_of[2] == XHCI_DONE && ended[3] == 0);
    /* It answers at the last moment: then it is done, and the next one is not touched. */
    CHECK(listen(slot, 4));
    m.ep[slot][3].ready = 1;
    run_endpoint(slot, 3);
    CHECK(xhci_endpoint_expire(&c, slot, 3, (void *)3) == XHCI_CC_SUCCESS);
    CHECK(ended[3] == 1 && result_of[3] == XHCI_DONE && ended[4] == 0);
    m.ep[slot][3].ready = 1;
    run_endpoint(slot, 3);
    xhci_poll(&c);
    CHECK(ended[4] == 1 && result_of[4] == XHCI_DONE && bytes_of[4] == 4);
    CHECK(c.strays == 0);
    down();
}

/* The descriptors are as long as they say, and every one in a chain too. */
static void test_root_hubs(void)
{
    uint8_t out[XHCI_HUB_DESCRIPTOR_BYTES + 1];
    for (uint32_t super = 0; super < 2; super++) {
        out[XHCI_HUB_DESCRIPTOR_BYTES] = 0x77;
        CHECK(xhci_hub_device(super, out) == 18 && out[0] == 18 && out[1] == 1);
        CHECK(out[3] == (super ? 3 : 2) && out[7] == (super ? 9 : 64) && out[17] == 1);
        for (uint32_t ports = 1; ports <= XHCI_ROOT_HUB_PORTS; ports++) {
            uint32_t length = xhci_hub_configuration(super, ports, out), at = 0, pieces = 0;
            CHECK(out[2] == length && out[3] == 0);
            while (at < length) {
                CHECK(out[at] >= 2);
                at += out[at];
                pieces++;
            }
            CHECK(at == length && pieces == (super ? 4 : 3));
            CHECK(out[18 + 4] == ports / 8 + 1); /* a bit for the hub, one for each port */
            length = xhci_hub_class(super, ports, out);
            CHECK(length == out[0] && out[1] == (super ? 0x2a : 0x29) && out[2] == ports);
            CHECK(length == (super ? 12 : 7 + 2 * (ports / 8 + 1)));
        }
    }
    CHECK(xhci_hub_capabilities(out) == 22 && out[2] == 22 && out[5] == 7 && out[12] == 10);
    CHECK(out[XHCI_HUB_DESCRIPTOR_BYTES] == 0x77);

    const uint32_t up_bits = XHCI_PORT_CONNECTED | XHCI_PORT_ENABLED | XHCI_PORT_POWER;
    CHECK(xhci_hub_port_status(false, up_bits | XHCI_SPEED_HIGH << 10) == 0x503);
    CHECK(xhci_hub_port_status(false, up_bits | XHCI_SPEED_LOW << 10) == 0x303);
    CHECK(xhci_hub_port_status(false, up_bits | XHCI_SPEED_FULL << 10) == 0x103);
    CHECK(xhci_hub_port_status(false, XHCI_PORT_POWER | XHCI_SPEED_HIGH << 10) == 0x100);
    CHECK(xhci_hub_port_status(false, up_bits | 3u << 5) == 0x107);
    CHECK(xhci_hub_port_status(true, up_bits | XHCI_SPEED_SUPER << 10) == 0x203);
    CHECK(xhci_hub_port_status(true, up_bits | 5u << 5) == 0x2a3);
    CHECK(xhci_hub_port_status(false, XHCI_PORT_CHANGES) == 0x1b0000);
    CHECK(xhci_hub_port_status(true, XHCI_PORT_CHANGES) == 0xb90000);
    CHECK(xhci_hub_port_status(false, 0) == 0 && xhci_hub_port_status(true, 0) == 0);
    /* A change is shown or it is unseen, never both and never neither. */
    for (uint32_t bit = 17; bit <= 23; bit++) {
        for (uint32_t super = 0; super < 2; super++) {
            bool unseen = xhci_hub_port_unseen(super, 1u << bit) == 1u << bit;
            CHECK((xhci_hub_port_status(super, 1u << bit) == 0) == unseen);
        }
    }
    CHECK(xhci_hub_port_unseen(false, ~XHCI_PORT_CHANGES) == 0);
    /* Every change that is shown can be given back, and nothing but changes ever is. */
    uint32_t all = 0;
    for (uint32_t feature = 0; feature < 64; feature++) {
        uint32_t bits = xhci_hub_port_change(feature);
        CHECK((bits & ~XHCI_PORT_CHANGES) == 0);
        all |= bits;
    }
    CHECK(all == XHCI_PORT_CHANGES);
    for (uint32_t bit = 0; bit < 16; bit++) {
        /* The family clears change `bit` of a port with feature 16 + bit, or 20 + bit there. */
        uint32_t feature = bit < 5 ? 16 + bit : bit == 5 ? 29 : 19 + bit;
        uint32_t given = xhci_hub_port_change(feature);
        uint32_t shown = xhci_hub_port_status(true, XHCI_PORT_CHANGES) >> 16 & 1u << bit;
        CHECK(shown == 0 ||
              (xhci_hub_port_status(true, XHCI_PORT_CHANGES & ~given) >> 16 & 1u << bit) == 0);
    }
}

int main(void)
{
    test_init();
    test_start();
    buffer = page_alloc(NULL, &buffer_bus);
    held = 1;
    test_ports();
    test_control();
    test_interrupt();
    test_split();
    test_control_pieces();
    test_hub();
    test_endings();
    test_commands();
    test_late_memory();
    test_unconfirmed();
    test_counts();
    test_held();
    test_hostile_events();
    test_callbacks();
    test_fuzz(32);
    test_fuzz(64);
    test_allocations();
    test_devices();
    test_devices_random();
    test_describe();
    test_expire();
    test_root_hubs();
    page_free(NULL, buffer, buffer_bus);
    printf("xhci: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
