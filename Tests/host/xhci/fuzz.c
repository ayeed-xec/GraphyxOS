/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The xHCI core against a controller whose every lie comes from the fuzzer. It is the model of
 * check.c with its checks: whatever the input says, each transfer that was taken ends exactly
 * once and moved no more than it asked for, nothing outside of what was allocated is touched, and
 * nothing is left after xhci_stop.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static bool lied; /* about a command: what stands in the rings is no longer the driver's fault */
#define CHECK_LEFT(x) CHECK((x) || lied)
#define main check_main
int check_main(void);
#include "check.c"
#undef main

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static const uint8_t *input;
static size_t left;
static uint32_t device_slot;
static uint32_t most[COOKIES]; /* the bytes that each transfer asked for */

static uint32_t byte(void)
{
    if (left == 0) {
        return 0;
    }
    left--;
    return *input++;
}

static uint32_t word(void)
{
    uint32_t low = byte(), high = byte() << 8;
    return low | high | byte() << 16 | byte() << 24;
}

static struct xhci_ring *ring_of(uint32_t index)
{
    struct xhci_endpoint *endpoint =
        device_slot >= 1 && device_slot <= SLOTS ? c.slots[device_slot].endpoint[index] : NULL;
    return endpoint != NULL ? &endpoint->ring : NULL;
}

/* An event, true or not: most name something that is there, or is nearly there. */
static void lie(void)
{
    static const uint32_t types[] = {XHCI_TRB_TRANSFER_EVENT,   XHCI_TRB_TRANSFER_EVENT,
                                     XHCI_TRB_COMMAND_EVENT,    XHCI_TRB_PORT_EVENT,
                                     XHCI_TRB_CONTROLLER_EVENT, XHCI_TRB_WRAP_EVENT,
                                     XHCI_TRB_TRANSFER_EVENT,   XHCI_TRB_COMMAND_EVENT};
    static const uint32_t codes[] = {XHCI_CC_SUCCESS,      XHCI_CC_SHORT_PACKET,
                                     XHCI_CC_STALL,        XHCI_CC_BABBLE,
                                     XHCI_CC_TRANSACTION,  XHCI_CC_STOPPED,
                                     XHCI_CC_SHORT_PACKET, XHCI_CC_COMMAND_RING_STOPPED};
    if (m.news + 8 >= m.event_size) {
        return; /* a controller leaves room, and the model checks that it does */
    }
    uint32_t shape = byte(), where = byte(), target = byte(), code = byte();
    uint32_t type = shape % 8 == 7 && target == 0xff ? byte() % 64 : types[shape % 8];
    uint64_t pointer = 0;
    code = code < 0x80 ? codes[code % 8] : code;
    struct xhci_ring *ring = ring_of(target % 2 ? 3 : 1);
    switch (shape >> 4 & 3) {
    case 0:
        pointer = word();
        pointer |= (uint64_t)word() << 32;
        break;
    case 1:
        pointer = ring != NULL ? ring->segment[0].bus + where * 16 : 0;
        break;
    case 2:
        pointer = c.serial - where % 8;
        break;
    default:
        pointer = c.command.segment[0].bus + where * 16;
        break;
    }
    if (shape & 0x40) {
        pointer += byte();
    }
    if (type == XHCI_TRB_PORT_EVENT) {
        pointer = (uint64_t)where << 24;
    }
    uint32_t length = shape & 0x80 ? word() & 0xffffffu : byte();
    uint32_t slot = target & 0x80 ? byte() : device_slot;
    uint32_t endpoint = target & 0x40 ? byte() % 32 : target % 2 ? 3 : 1;
    lied |= type == XHCI_TRB_COMMAND_EVENT;
    post((uint32_t)pointer, (uint32_t)(pointer >> 32), (code & 0xffu) << 24 | length,
         XHCI_TRB_TYPE(type) | (shape & 8 ? XHCI_TRB_EVENT_DATA : 0) | endpoint << 16 |
             (slot & 0xffu) << 24);
}

/* While the driver waits for a command the controller goes on lying. */
static void meanwhile(void)
{
    if (left != 0 && byte() % 2) {
        lie();
    }
}

/* What the controller is from now on. */
static void turn(void)
{
    uint32_t what = byte(), value = byte();
    switch (what % 16) {
    case 0:
        m.portsc[1 + value % PORTS] = word();
        break;
    case 1:
        m.usbsts ^= 1u << value % 32;
        break;
    case 2:
        m.goes_after = value;
        break;
    case 3:
        m.hang = value % 2;
        break;
    case 4:
        m.hang_on = value % 32;
        break;
    case 5:
        m.slow = value % 2;
        break;
    case 6:
        m.command_code = value;
        lied = true;
        break;
    case 7:
        m.give_slot = value;
        lied = true;
        break;
    case 8:
        m.short_by = value;
        break;
    case 9:
        m.short_lie = word() & 0xffffffu;
        break;
    case 10:
        m.stall_control = value % 4;
        break;
    case 11:
        m.late = value % 2;
        break;
    case 12:
        m.still_runs = value;
        lied = true;
        break;
    case 13:
        m.deaf = value % 2;
        break;
    case 14:
        m.refuse_address = value % 2;
        break;
    default: {
        /* The context it keeps of a device is its own to write. */
        uint32_t *words =
            device_slot >= 1 && device_slot <= SLOTS ? c.slots[device_slot].device_context : NULL;
        if (words != NULL) {
            words[value * 2 % (XHCI_PAGE / 4)] = word();
        }
        break;
    }
    }
}

/* What the driver is asked to do; whether it took a transfer. */
static bool ask(uint32_t what, uint32_t id)
{
    uint32_t value = byte(), index = value % 2 ? 3 : 1;
    struct xhci_endpoint_info in = {XHCI_EP_INTERRUPT_IN, 3, 0, 8};
    struct xhci_range pieces[4];

    most[id] = 0;
    switch (what % 12) {
    case 0:
    case 1:
        most[id] = 8;
        return listen(device_slot, id);
    case 2:
        most[id] = value * 16;
        return get(device_slot, (uint16_t)(value * 16), id);
    case 3:
        for (uint32_t i = 0; i < 4; i++) {
            pieces[i] = (struct xhci_range){buffer_bus + i * 512, byte() * 2};
            most[id] += i <= value % 4 ? pieces[i].length : 0;
        }
        return xhci_transfer(&c, device_slot, 3, pieces, 1 + value % 4, (void *)(uintptr_t)id);
    case 4:
        xhci_endpoint_abort(&c, device_slot, index);
        break;
    case 5:
        xhci_endpoint_reset(&c, device_slot, index);
        break;
    case 6:
        xhci_endpoint_clear(&c, device_slot, index);
        break;
    case 7:
        xhci_endpoint_expire(&c, device_slot, index, (void *)(uintptr_t)(id - value % 8));
        break;
    case 8:
        xhci_endpoint_close(&c, device_slot, 3);
        break;
    case 9:
        xhci_endpoint_open(&c, device_slot, 3, &in);
        break;
    case 10:
        xhci_slot_disable(&c, device_slot);
        device_slot = 0;
        break;
    default:
        device(&device_slot);
        break;
    }
    return false;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (buffer == NULL) {
        buffer = page_alloc(NULL, &buffer_bus);
        held = 1;
    }
    input = data;
    left = size;
    uint32_t first = byte(), id = 0;
    unsigned long taken = 0;
    fresh();
    lied = false;
    device_slot = 0;
    m.context_size = first & 1 ? 64 : 32;
    m.scratchpads = first >> 1 & 3;
    m.may_disable = true;
    if (up() && device(&device_slot)) {
        on_wait = meanwhile;
        while (left != 0 && !xhci_failed(&c) && id < COOKIES) {
            uint32_t what = byte();
            switch (what % 4) {
            case 0:
                taken += ask(what >> 3, id) ? 1 : 0;
                id++;
                break;
            case 1:
                if (m.event_size - m.news > 2 * XHCI_MAX_TDS + 8 && device_slot <= SLOTS) {
                    uint32_t index = what & 0x40 ? 1 : 3;
                    m.ep[device_slot][index].ready = what >> 3 & 7;
                    run_endpoint(device_slot, index);
                }
                break;
            case 2:
                lie();
                break;
            default:
                turn();
                break;
            }
            if ((what & 4) || m.news > XHCI_SEGMENT_TRBS / 4) {
                xhci_poll(&c);
            }
        }
        on_wait = NULL;
    }
    xhci_stop(&c);
    CHECK(live_pages == held && live_allocs == 0);
    unsigned long once = 0;
    for (uint32_t i = 0; i < id; i++) {
        once += ended[i];
        CHECK(ended[i] == 0 || bytes_of[i] <= most[i]);
    }
    CHECK(once == taken && completions == taken);
    if (failures != 0) {
        fflush(stdout);
        abort();
    }
    return 0;
}
