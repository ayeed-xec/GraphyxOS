/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The NVMe core of IONVMeFamily.kext against a model of a controller, written
 * from the same specification but sharing no code with it: the model reads
 * registers, queues and PRPs as a device does, answers out of order, and stops
 * the program when the driver breaks a rule. A bus address is a pointer here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvme.h"

static unsigned long checks, failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #cond);                                      \
        }                                                                                          \
    } while (0)

#define RULE(cond)                                                                                 \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("%s:%d: the driver broke: %s\n", __FILE__, __LINE__, #cond);                    \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static uint64_t seed = 88172645463325252ull;

static uint32_t rnd(uint32_t below)
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (uint32_t)(seed >> 20) % below;
}

/* The model. */

#define BLOCKS 4096u
#define BLOCK 512u
#define QUEUES 3
#define WAITING 256

struct model_queue {
    const uint8_t *sq;
    uint8_t *cq;
    uint32_t depth;
    uint32_t sq_head, sq_tail, cq_tail, cq_head;
    int phase;
    int live;
};

struct model {
    uint64_t cap;
    uint32_t cc, csts, aqa;
    uint64_t asq, acq;
    struct model_queue q[QUEUES];
    uint8_t (*disk)[BLOCK];
    struct {
        uint8_t command[64];
        int queue;
    } waiting[WAITING];
    int waiting_count;
    int start_delay, never_ready, fatal_start, gone, mute;
    int ready_in;
    uint32_t slept;
    uint32_t flushes;
};

static uint64_t get(const uint8_t *p, int n)
{
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; i--)
        v = v << 8 | p[i];
    return v;
}

static void put(uint8_t *p, uint64_t v, int n)
{
    for (int i = 0; i < n; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static uint8_t *memory(uint64_t bus)
{
    return (uint8_t *)(uintptr_t)bus;
}

/* Copies between the device's bytes and what two PRP entries name. */
static void transfer(uint64_t prp1, uint64_t prp2, uint8_t *data, size_t length, int to_host)
{
    size_t part = 4096 - (prp1 & 4095);
    const uint8_t *list = NULL;
    uint64_t at = prp1;

    RULE((prp1 & 3) == 0);
    if (length > part && length - part > 4096) {
        RULE((prp2 & 7) == 0);
        list = memory(prp2);
    }
    for (int page = 0; length > 0; page++) {
        if (page > 0) {
            at = list ? get(list + 8 * (page - 1), 8) : prp2;
            RULE((at & 4095) == 0 && at != 0);
            RULE(!list || (((uintptr_t)list & 4095) + 8u * (unsigned)page <= 4096));
            part = 4096;
        }
        if (part > length)
            part = length;
        if (to_host)
            memcpy(memory(at), data, part);
        else
            memcpy(data, memory(at), part);
        data += part;
        length -= part;
    }
}

static void answer(struct model *m, int queue, uint16_t cid, uint32_t status, uint32_t result)
{
    struct model_queue *q = &m->q[queue];
    uint8_t *entry = q->cq + 16 * q->cq_tail;

    if (m->mute)
        return;
    RULE((q->cq_tail + 1) % q->depth != q->cq_head);
    put(entry, result, 4);
    put(entry + 8, q->sq_head, 2);
    put(entry + 10, (uint64_t)queue, 2);
    put(entry + 12, cid, 2);
    put(entry + 14, status << 1 | (uint32_t)q->phase, 2);
    if (++q->cq_tail == q->depth) {
        q->cq_tail = 0;
        q->phase ^= 1;
    }
}

static void identify(struct model *m, uint32_t what, uint8_t *data)
{
    (void)m;
    memset(data, 0, 4096);
    if (what == 1) {
        memcpy(data + 4, "SN-1                ", 20);
        memcpy(data + 24, "A model of a disk                       ", 40);
        memcpy(data + 64, "1.0     ", 8);
        data[77] = 5;
        put(data + 516, 1, 4);
        put(data + 520, 1 << 2, 2);
        data[525] = 1;
    }
    else if (what == 2) {
        put(data, 1, 4);
    }
    else {
        put(data, BLOCKS, 8);
        data[24] = 1;
        data[25] = 1;
        data[26] = 1;
        put(data + 128, 12u << 16, 4);
        put(data + 132, 9u << 16, 4);
    }
}

static void run_command(struct model *m, int queue, const uint8_t *c)
{
    uint32_t opcode = c[0], status = 0, result = 0;
    uint16_t cid = (uint16_t)get(c + 2, 2);
    uint32_t cdw10 = (uint32_t)get(c + 40, 4), cdw11 = (uint32_t)get(c + 44, 4);
    uint64_t prp1 = get(c + 24, 8), prp2 = get(c + 32, 8);

    if (queue == 0) {
        uint32_t id = cdw10 & 0xffff, depth = (cdw10 >> 16) + 1;
        switch (opcode) {
        case 6:
            identify(m, cdw10 & 0xff, memory(prp1));
            break;
        case 9:
            result = cdw11;
            break;
        case 5:
            RULE(id > 0 && id < QUEUES && (cdw11 & 3) == 3 && (prp1 & 4095) == 0);
            m->q[id] = (struct model_queue){.cq = memory(prp1), .depth = depth, .phase = 1};
            break;
        case 1:
            RULE(id > 0 && id < QUEUES && m->q[id].cq && cdw11 == (id << 16 | 1));
            RULE(m->q[id].depth == depth);
            m->q[id].sq = memory(prp1);
            m->q[id].live = 1;
            break;
        default:
            status = 1;
        }
    }
    else {
        uint64_t block = (uint64_t)cdw11 << 32 | cdw10;
        uint32_t count = (uint32_t)(get(c + 48, 4) & 0xffff) + 1;
        if (opcode == 0)
            m->flushes++;
        else if (opcode != 1 && opcode != 2)
            status = 1;
        else if (block + count > BLOCKS)
            status = 0x80;
        else
            transfer(prp1, prp2, m->disk[block], (size_t)count * BLOCK, opcode == 2);
    }
    answer(m, queue, cid, status, result);
}

/* Lets the device do some of what waits, in any order it likes. */
static void model_work(struct model *m, int all)
{
    while (m->waiting_count > 0 && (all || rnd(3) != 0)) {
        int pick = (int)rnd((uint32_t)m->waiting_count);
        uint8_t command[64];
        int queue = m->waiting[pick].queue;

        memcpy(command, m->waiting[pick].command, 64);
        m->waiting[pick] = m->waiting[--m->waiting_count];
        run_command(m, queue, command);
    }
}

static uint32_t model_read(void *context, uint32_t offset)
{
    struct model *m = context;

    if (m->gone)
        return 0xffffffffu;
    switch (offset) {
    case 0x00:
        return (uint32_t)m->cap;
    case 0x04:
        return (uint32_t)(m->cap >> 32);
    case 0x08:
        return 0x20000;
    case 0x14:
        return m->cc;
    case 0x1c:
        return m->csts;
    default:
        RULE(offset == 0x1c);
        return 0;
    }
}

static void model_write(void *context, uint32_t offset, uint32_t value)
{
    struct model *m = context;

    if (m->gone)
        return;
    if (offset >= 0x1000) {
        uint32_t index = (offset - 0x1000) / 4;
        struct model_queue *q = &m->q[index / 2];

        RULE(index / 2 < QUEUES && q->live && value < q->depth && (m->csts & 1));
        if (index & 1) {
            q->cq_head = value;
            return;
        }
        q->sq_tail = value;
        while (q->sq_head != q->sq_tail) {
            RULE(m->waiting_count < WAITING);
            memcpy(m->waiting[m->waiting_count].command, q->sq + 64 * q->sq_head, 64);
            m->waiting[m->waiting_count++].queue = (int)(index / 2);
            q->sq_head = (q->sq_head + 1) % q->depth;
        }
        if (index == 0)
            model_work(m, 1);
        return;
    }
    RULE(offset == 0x14 || !(m->cc & 1));
    switch (offset) {
    case 0x24:
        m->aqa = value;
        break;
    case 0x28:
        m->asq = (m->asq & ~0xffffffffull) | value;
        break;
    case 0x2c:
        m->asq = (m->asq & 0xffffffffull) | (uint64_t)value << 32;
        break;
    case 0x30:
        m->acq = (m->acq & ~0xffffffffull) | value;
        break;
    case 0x34:
        m->acq = (m->acq & 0xffffffffull) | (uint64_t)value << 32;
        break;
    case 0x14:
        if ((value & 1) && !(m->cc & 1)) {
            RULE(!(m->csts & 1) && (m->asq & 4095) == 0 && (m->acq & 4095) == 0);
            RULE((value >> 16 & 0xf) == 6 && (value >> 20 & 0xf) == 4 && (value >> 7 & 0xf) == 0);
            memset(m->q, 0, sizeof(m->q));
            m->waiting_count = 0;
            m->q[0] = (struct model_queue){.sq = memory(m->asq),
                                           .cq = memory(m->acq),
                                           .depth = (m->aqa & 0xfff) + 1,
                                           .phase = 1,
                                           .live = 1};
            m->ready_in = m->start_delay + 1;
        }
        else if (!(value & 1) && (m->cc & 1)) {
            RULE((m->csts & 1) || m->never_ready || (m->csts & 2));
            m->csts = 0;
            m->ready_in = 0;
        }
        if ((value >> 14 & 3) == 1)
            m->csts |= 2u << 2;
        m->cc = value;
        break;
    default:
        RULE(offset == 0x14);
    }
}

static void model_sleep(void *context, uint32_t ms)
{
    struct model *m = context;

    m->slept += ms;
    if (m->ready_in > 0 && --m->ready_in == 0 && !m->never_ready)
        m->csts |= m->fatal_start ? 2 : 1;
}

#define CAP (1ull << 37 | 2ull << 24 | 1023)

static void *pages(size_t bytes)
{
    void *p = aligned_alloc(4096, (bytes + 4095) & ~(size_t)4095);
    memset(p, 0xa5, (bytes + 4095) & ~(size_t)4095);
    return p;
}

static struct nvme_host host_of(struct model *m)
{
    return (struct nvme_host){m, model_read, model_write, model_sleep};
}

static void starting(void)
{
    struct model m = {.cap = CAP, .start_delay = 3};
    struct nvme_host host = host_of(&m);
    struct nvme_controller c;
    struct nvme_command *sq = pages(4096);
    struct nvme_completion *cq = pages(4096);
    uint64_t sb = (uintptr_t)sq, cb = (uintptr_t)cq;

    CHECK(nvme_controller_init(&c, &host, 12) && c.page_shift == 12 && c.max_depth == 1024);
    CHECK(c.ready_ms == 1000);
    CHECK(nvme_controller_start(&c, sq, sb, cq, cb));
    CHECK(!nvme_controller_failed(&c));
    CHECK(nvme_controller_start(&c, sq, sb, cq, cb)); /* again, as after a hang */
    CHECK(nvme_controller_shutdown(&c, 100));
    CHECK(nvme_controller_stop(&c));
    CHECK(!nvme_controller_shutdown(&c, 100)); /* there is nothing to shut down */

    m.never_ready = 1;
    m.slept = 0;
    CHECK(!nvme_controller_start(&c, sq, sb, cq, cb));
    CHECK(m.slept >= 1000 && m.slept < 1100);
    CHECK(nvme_controller_stop(&c)); /* it waited long enough to give up */
    m.never_ready = 0;
    m.fatal_start = 1;
    m.slept = 0;
    CHECK(!nvme_controller_start(&c, sq, sb, cq, cb));
    CHECK(m.slept < 1100 && nvme_controller_failed(&c));
    m.fatal_start = 0;
    CHECK(nvme_controller_start(&c, sq, sb, cq, cb)); /* a fatal state is not for ever */

    /* An answer that comes after its command was given up is not the next one's. */
    uint8_t *data = pages(4096);
    m.mute = 1;
    CHECK(nvme_identify(&c, 1, 0, (uintptr_t)data) == -1);
    m.mute = 0;
    answer(&m, 0, (uint16_t)(c.admin_cid - 1), 5, 0);
    CHECK(nvme_identify(&c, 1, 0, (uintptr_t)data) == 0);
    uint32_t result = 0;
    CHECK(nvme_set_feature(&c, NVME_FEATURE_QUEUES, 0x30003, &result) == 0 && result == 0x30003);

    m.gone = 1;
    CHECK(nvme_controller_failed(&c));
    CHECK(nvme_identify(&c, 1, 0, (uintptr_t)data) == -1);
    CHECK(!nvme_controller_stop(&c) && !nvme_controller_start(&c, sq, sb, cq, cb));
    CHECK(!nvme_controller_init(&c, &host, 12));
    m.gone = 0;
    m.cap = CAP | 1ull << 48;
    CHECK(!nvme_controller_init(&c, &host, 12)); /* pages of 8 KiB at least */
    CHECK(nvme_controller_init(&c, &host, 14) && c.page_shift == 13);
    m.cap = CAP & ~(1ull << 37);
    CHECK(!nvme_controller_init(&c, &host, 12));
    m.cap = CAP & ~0xffffull;
    CHECK(!nvme_controller_init(&c, &host, 12));
    free(data);
    free(sq);
    free(cq);
}

struct slot {
    int used, write;
    uint32_t block, count, offset;
    uint8_t *buffer;
    uint64_t *list;
};

/* Reads and writes at random, many at once, against a copy of the disk. */
static void reading_and_writing(uint16_t depth)
{
    struct model m = {.cap = CAP, .disk = calloc(BLOCKS, BLOCK)};
    struct nvme_host host = host_of(&m);
    struct nvme_controller c;
    struct nvme_queue q;
    struct nvme_controller_info info;
    struct nvme_namespace_info ns;
    struct nvme_command *asq = pages(4096), *sq = pages(depth * 64u);
    struct nvme_completion *acq = pages(4096), *cq = pages(depth * 16u);
    uint8_t(*copy)[BLOCK] = calloc(BLOCKS, BLOCK);
    uint8_t *busy = calloc(BLOCKS, 1), *data = pages(4096);
    struct slot *slots = calloc(depth, sizeof(*slots));
    uint32_t in_flight = 0, done = 0, most = 0;

    CHECK(nvme_controller_init(&c, &host, 12));
    CHECK(nvme_controller_start(&c, asq, (uintptr_t)asq, acq, (uintptr_t)acq));
    CHECK(nvme_identify(&c, NVME_IDENTIFY_CONTROLLER, 0, (uintptr_t)data) == 0);
    nvme_parse_controller(&c, data, &info);
    CHECK(strcmp(info.serial, "SN-1") == 0 && strcmp(info.model, "A model of a disk") == 0);
    CHECK(strcmp(info.firmware, "1.0") == 0 && info.max_transfer == 131072);
    CHECK(info.namespaces == 1 && info.write_cache && info.dataset_management);
    CHECK(nvme_identify(&c, NVME_IDENTIFY_NAMESPACE, 1, (uintptr_t)data) == 0);
    nvme_parse_namespace(data, &ns);
    CHECK(ns.usable && ns.blocks == BLOCKS && ns.block_shift == 9 && ns.deallocate);
    CHECK(nvme_create_queue(&c, &q, 1, depth, sq, (uintptr_t)sq, cq, (uintptr_t)cq, 0) == 0);

    for (int i = 0; i < depth - 1; i++) {
        slots[i].buffer = pages(140 * 1024);
        slots[i].list = pages(4096);
    }
    for (int round = 0; round < 60000 || in_flight > 0; round++) {
        struct nvme_completion completion;
        int filling = round < 60000 && in_flight < (uint32_t)depth - 1 && rnd(3) != 0;

        if (filling) {
            struct nvme_command command;
            struct nvme_prps prps;
            struct slot *s = slots;
            int clash = 0;

            while (s->used)
                s++;
            s->write = (int)rnd(2);
            s->count = 1 + rnd(rnd(4) == 0 ? 256 : 16);
            s->block = rnd(BLOCKS - s->count + 1);
            s->offset = rnd(1024) * 4;
            for (uint32_t b = 0; b < s->count; b++)
                clash |= busy[s->block + b];
            if (!clash) {
                memset(busy + s->block, 1, s->count);
                s->used = 1;
                if (s->write) {
                    for (uint32_t b = 0; b < s->count * BLOCK; b++)
                        s->buffer[s->offset + b] = (uint8_t)rnd(256);
                    memcpy(copy[s->block], s->buffer + s->offset, s->count * BLOCK);
                }
                nvme_command_rw(&command, s->write, 1, s->block, s->count, rnd(2));
                nvme_prps_begin(&prps, s->list, (uintptr_t)s->list, 512, 12);
                CHECK(nvme_prps_add(&prps, (uintptr_t)s->buffer + s->offset, s->count * BLOCK));
                nvme_prps_end(&prps, &command);
                nvme_queue_submit(&q, &command, (uint16_t)(s - slots));
                if (++in_flight > most)
                    most = in_flight;
            }
        }
        /* Now and then the device stands still, until the queue is full. */
        if ((round & 1023) >= 200 || round >= 60000)
            model_work(&m, round >= 60000);
        if (rnd(2) || !filling) {
            int any = 0;
            while (nvme_queue_reap(&q, &completion)) {
                struct slot *s = &slots[completion.cid];
                any = 1;
                RULE(completion.cid < depth - 1 && s->used);
                CHECK(completion.status == 0);
                if (!s->write)
                    CHECK(memcmp(copy[s->block], s->buffer + s->offset, s->count * BLOCK) == 0);
                memset(busy + s->block, 0, s->count);
                s->used = 0;
                in_flight--;
                done++;
            }
            if (any)
                nvme_queue_reaped(&q);
        }
    }
    CHECK(done > 10000 && most == (uint32_t)depth - 1);
    CHECK(memcmp(copy, m.disk, (size_t)BLOCKS * BLOCK) == 0);

    struct nvme_command command;
    struct nvme_completion completion;
    nvme_command_rw(&command, false, 1, BLOCKS - 1, 2, false);
    nvme_queue_submit(&q, &command, 7 % (depth - 1));
    model_work(&m, 1);
    CHECK(nvme_queue_reap(&q, &completion) && completion.status == NVME_SC_LBA_RANGE);
    CHECK(!nvme_queue_reap(&q, &completion));

    for (int i = 0; i < depth - 1; i++) {
        free(slots[i].buffer);
        free(slots[i].list);
    }
    free(slots);
    free(asq);
    free(sq);
    free(acq);
    free(cq);
    free(copy);
    free(busy);
    free(data);
    free(m.disk);
}

/* Segments at random: the entries name the same bytes, or PRPs could not. */
static void describing_memory(void)
{
    uint64_t *list = pages(4096);

    for (int round = 0; round < 40000; round++) {
        uint64_t bus[8], length[8], total = 0, at = 0;
        int count = 1 + (int)rnd(8), possible = 1, accepted = 1;
        uint32_t capacity = rnd(8) == 0 ? 4 : 512, entries = 0;
        struct nvme_prps p;
        struct nvme_command command = {0};

        for (int i = 0; i < count; i++) {
            uint64_t page = (uint64_t)(rnd(1 << 20) + 1) * 4096;
            int kind = (int)rnd(12);

            bus[i] = i == 0 ? page + rnd(1024) * 4 : page;
            length[i] = i + 1 < count ? (uint64_t)(1 + rnd(4)) * 4096 : 1 + rnd(20000);
            if (i == 0 && i + 1 < count)
                length[i] -= bus[i] & 4095;
            if (kind == 0 && length[i ? i - 1 : 0] > 0) /* two segments that touch, cut anywhere */
                if (i > 0) {
                    uint64_t cut = 1 + rnd((uint32_t)length[i - 1]);
                    bus[i] = bus[i - 1] + cut;
                    length[i] = length[i - 1] - cut + (uint64_t)rnd(3) * 4096;
                    length[i - 1] = cut;
                }
            if (kind == 1)
                bus[i] += 1 + rnd(4095);
            if (kind == 2)
                length[i] = 1 + rnd(4096);
        }
        /* The oracle walks every byte that starts or ends a run. */
        for (int i = 0; i < count; i++) {
            for (uint64_t done = 0; done < length[i];) {
                uint64_t b = bus[i] + done, step = 4096 - (b & 4095);
                if (step > length[i] - done)
                    step = length[i] - done;
                if (total == 0)
                    possible &= (b & 3) == 0;
                else if (b != at)
                    possible &= (b & 4095) == 0 && (at & 4095) == 0;
                if (total != 0 && (b & 4095) == 0)
                    entries++;
                total += step;
                done += step;
                at = b + step;
            }
        }
        possible &= entries <= capacity;
        nvme_prps_begin(&p, list, 0x7000, capacity, 12);
        for (int i = 0; i < count && accepted; i++)
            accepted = nvme_prps_add(&p, bus[i], length[i]);
        CHECK(accepted == possible);
        if (!accepted || total == 0)
            continue;
        CHECK(p.length == total && p.entries == entries);
        nvme_prps_end(&p, &command);
        CHECK(command.prp1 == p.first);
        CHECK(command.prp2 == (entries == 0 ? 0 : entries == 1 ? list[0] : 0x7000));
        /* Every page of the transfer, in order. */
        uint64_t offset = 0;
        int same = 1;
        for (int i = 0; i < count; i++)
            for (uint64_t done = 0; done < length[i];) {
                uint64_t b = bus[i] + done, step = 4096 - (b & 4095);
                uint64_t page = ((p.first & 4095) + offset) >> 12;
                uint64_t want = page == 0 ? p.first & ~4095ull : list[page - 1];
                if (step > length[i] - done)
                    step = length[i] - done;
                same &= want == (b & ~4095ull);
                offset += step;
                done += step;
            }
        CHECK(same);
    }
    free(list);
}

/* Whatever a device says of itself, the driver reads it within bounds. */
static void believing_nothing(void)
{
    struct nvme_controller c = {.page_shift = 12};
    uint8_t *data = malloc(4096);
    int bad = 0;

    for (int round = 0; round < 50000; round++) {
        struct nvme_controller_info info;
        struct nvme_namespace_info ns;

        for (int i = 0; i < 4096; i += 1 + (int)rnd(8))
            data[i] = (uint8_t)rnd(256);
        nvme_parse_controller(&c, data, &info);
        nvme_parse_namespace(data, &ns);
        bad |= strlen(info.serial) > 20 || strlen(info.model) > 40 || strlen(info.firmware) > 8;
        bad |= ns.usable && (ns.block_shift < 9 || ns.block_shift > 16 || ns.blocks == 0 ||
                             ns.physical_block < 1u << ns.block_shift);
    }
    CHECK(!bad);
    free(data);
}

int main(void)
{
    starting();
    reading_and_writing(2);
    reading_and_writing(9);
    reading_and_writing(64);
    describing_memory();
    believing_nothing();
    printf("nvme: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
