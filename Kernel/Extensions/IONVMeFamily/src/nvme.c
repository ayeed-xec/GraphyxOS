/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <string.h>

#include "nvme.h"

#define NO_ANSWER 0xffffffffu /* what a device that is gone reads as */

static uint32_t rd32(const struct nvme_controller *c, uint32_t offset)
{
    return c->host.read32(c->host.context, offset);
}

static void wr32(const struct nvme_controller *c, uint32_t offset, uint32_t value)
{
    c->host.write32(c->host.context, offset, value);
}

/* 64-bit registers may be reached as two halves (Base 3.1.3), the lower first. */
static uint64_t rd64(const struct nvme_controller *c, uint32_t offset)
{
    uint64_t low = rd32(c, offset);

    return low | (uint64_t)rd32(c, offset + 4) << 32;
}

static void wr64(const struct nvme_controller *c, uint32_t offset, uint64_t value)
{
    wr32(c, offset, (uint32_t)value);
    wr32(c, offset + 4, (uint32_t)(value >> 32));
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
#if defined(__aarch64__)
    __asm__ volatile("dmb oshld" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
}

bool nvme_controller_init(struct nvme_controller *c, const struct nvme_host *host,
                          uint32_t max_page_shift)
{
    uint32_t entries, smallest;

    memset(c, 0, sizeof(*c));
    c->host = *host;
    c->cap = rd64(c, NVME_CAP);
    c->version = rd32(c, NVME_VS);
    smallest = 12 + ((uint32_t)(c->cap >> 48) & 0xf);
    entries = ((uint32_t)c->cap & 0xffff) + 1;
    if (c->cap == UINT64_MAX || entries < 2 || smallest > max_page_shift ||
        !(c->cap >> 37 & 1)) /* the NVM command set */
        return false;
    c->page_shift = smallest;
    c->max_depth = entries;
    c->ready_ms = ((uint32_t)(c->cap >> 24) & 0xff) * 500;
    if (c->ready_ms == 0)
        c->ready_ms = 500;
    return true;
}

bool nvme_controller_failed(const struct nvme_controller *c)
{
    uint32_t status = rd32(c, NVME_CSTS);

    return status == NO_ANSWER || (status & NVME_CSTS_CFS);
}

static bool wait_ready(struct nvme_controller *c, bool ready)
{
    for (uint32_t waited = 0;; waited++) {
        uint32_t status = rd32(c, NVME_CSTS);

        if (status == NO_ANSWER)
            return false;
        if (((status & NVME_CSTS_RDY) != 0) == ready)
            return true;
        /* A fatal status ends the wait to start, not the one to stop. */
        if ((ready && (status & NVME_CSTS_CFS)) || waited >= c->ready_ms)
            return false;
        c->host.sleep_ms(c->host.context, 1);
    }
}

bool nvme_controller_stop(struct nvme_controller *c)
{
    uint32_t cc = rd32(c, NVME_CC);

    if (cc == NO_ANSWER)
        return false;
    if (cc & NVME_CC_EN) {
        /* A start still under way has to end first (Base 3.1.3.5). */
        if (!(rd32(c, NVME_CSTS) & NVME_CSTS_CFS))
            (void)wait_ready(c, true);
        wr32(c, NVME_CC, cc & ~(NVME_CC_EN | NVME_CC_SHN_MASK));
    }
    return wait_ready(c, false);
}

static void queue_init(struct nvme_controller *c, struct nvme_queue *q, uint16_t id, uint16_t depth,
                       struct nvme_command *sq, struct nvme_completion *cq)
{
    uint32_t stride = 4u << ((uint32_t)(c->cap >> 32) & 0xf);

    memset(sq, 0, depth * sizeof(*sq));
    memset(cq, 0, depth * sizeof(*cq));
    q->host = &c->host;
    q->sq = sq;
    q->cq = cq;
    q->sq_doorbell = NVME_DOORBELLS + 2u * id * stride;
    q->cq_doorbell = NVME_DOORBELLS + (2u * id + 1) * stride;
    q->id = id;
    q->depth = depth;
    q->sq_tail = 0;
    q->cq_head = 0;
    q->phase = 1;
}

bool nvme_controller_start(struct nvme_controller *c, struct nvme_command *sq, uint64_t sq_bus,
                           struct nvme_completion *cq, uint64_t cq_bus)
{
    uint32_t depth = (1u << c->page_shift) / (uint32_t)sizeof(*sq);

    if (!nvme_controller_stop(c))
        return false;
    queue_init(c, &c->admin, 0, (uint16_t)depth, sq, cq);
    publish();
    wr32(c, NVME_AQA, (depth - 1) << 16 | (depth - 1));
    wr64(c, NVME_ASQ, sq_bus);
    wr64(c, NVME_ACQ, cq_bus);
    wr32(c, NVME_CC, NVME_CC_IOCQES | NVME_CC_IOSQES | (c->page_shift - 12) << 7);
    wr32(c, NVME_CC, NVME_CC_IOCQES | NVME_CC_IOSQES | (c->page_shift - 12) << 7 | NVME_CC_EN);
    return wait_ready(c, true);
}

bool nvme_controller_shutdown(struct nvme_controller *c, uint32_t limit_ms)
{
    uint32_t cc = rd32(c, NVME_CC);

    if (cc == NO_ANSWER || !(cc & NVME_CC_EN))
        return false;
    wr32(c, NVME_CC, (cc & ~NVME_CC_SHN_MASK) | NVME_CC_SHN_NORMAL);
    for (uint32_t waited = 0;; waited++) {
        uint32_t status = rd32(c, NVME_CSTS);

        if (status == NO_ANSWER)
            return false;
        if ((status & NVME_CSTS_SHST_MASK) == NVME_CSTS_SHST_COMPLETE)
            return true;
        if (waited >= limit_ms)
            return false;
        c->host.sleep_ms(c->host.context, 1);
    }
}

void nvme_queue_submit(struct nvme_queue *q, struct nvme_command *command, uint16_t cid)
{
    command->cdw0 = (command->cdw0 & 0xffff) | (uint32_t)cid << 16;
    q->sq[q->sq_tail] = *command;
    q->sq_tail = (uint16_t)(q->sq_tail + 1 == q->depth ? 0 : q->sq_tail + 1);
    publish();
    q->host->write32(q->host->context, q->sq_doorbell, q->sq_tail);
}

bool nvme_queue_reap(struct nvme_queue *q, struct nvme_completion *completion)
{
    volatile struct nvme_completion *entry = &q->cq[q->cq_head];
    uint16_t status = entry->status;

    if ((status & 1) != q->phase)
        return false;
    observe(); /* the entry after its phase bit */
    completion->result = entry->result;
    completion->reserved = 0;
    completion->sq_head = entry->sq_head;
    completion->sq_id = entry->sq_id;
    completion->cid = entry->cid;
    completion->status = status >> 1;
    if (++q->cq_head == q->depth) {
        q->cq_head = 0;
        q->phase ^= 1;
    }
    return true;
}

void nvme_queue_reaped(struct nvme_queue *q)
{
    observe(); /* the entries before the controller may write there again */
    q->host->write32(q->host->context, q->cq_doorbell, q->cq_head);
}

int nvme_admin(struct nvme_controller *c, struct nvme_command *command, uint32_t limit_ms,
               uint32_t *result)
{
    struct nvme_completion completion;
    uint16_t cid = c->admin_cid++;

    nvme_queue_submit(&c->admin, command, cid);
    for (uint32_t waited = 0;; waited++) {
        while (nvme_queue_reap(&c->admin, &completion)) {
            nvme_queue_reaped(&c->admin);
            /* An answer to a command given up on is of no use to this one. */
            if (completion.cid != cid)
                continue;
            if (result)
                *result = completion.result;
            return (int)NVME_STATUS_CODE(completion.status);
        }
        if (waited >= limit_ms || nvme_controller_failed(c))
            return -1;
        c->host.sleep_ms(c->host.context, 1);
    }
}

int nvme_identify(struct nvme_controller *c, uint32_t what, uint32_t nsid, uint64_t bus)
{
    struct nvme_command command = {
        .cdw0 = NVME_ADMIN_IDENTIFY, .nsid = nsid, .prp1 = bus, .cdw10 = what};

    return nvme_admin(c, &command, 5000, NULL);
}

int nvme_set_feature(struct nvme_controller *c, uint32_t feature, uint32_t value, uint32_t *result)
{
    struct nvme_command command = {
        .cdw0 = NVME_ADMIN_SET_FEATURES, .cdw10 = feature, .cdw11 = value};

    return nvme_admin(c, &command, 5000, result);
}

int nvme_create_queue(struct nvme_controller *c, struct nvme_queue *q, uint16_t id, uint16_t depth,
                      struct nvme_command *sq, uint64_t sq_bus, struct nvme_completion *cq,
                      uint64_t cq_bus, uint16_t vector)
{
    struct nvme_command command = {.cdw0 = NVME_ADMIN_CREATE_CQ,
                                   .prp1 = cq_bus,
                                   .cdw10 = (uint32_t)(depth - 1) << 16 | id,
                                   .cdw11 =
                                       (uint32_t)vector << 16 | 3}; /* contiguous, interrupts */
    int status;

    queue_init(c, q, id, depth, sq, cq);
    status = nvme_admin(c, &command, 5000, NULL);
    if (status != 0)
        return status;
    command = (struct nvme_command){.cdw0 = NVME_ADMIN_CREATE_SQ,
                                    .prp1 = sq_bus,
                                    .cdw10 = (uint32_t)(depth - 1) << 16 | id,
                                    .cdw11 = (uint32_t)id << 16 | 1};
    return nvme_admin(c, &command, 5000, NULL);
}

static uint64_t load(const uint8_t *p, int bytes)
{
    uint64_t value = 0;

    for (int i = bytes - 1; i >= 0; i--)
        value = value << 8 | p[i];
    return value;
}

/* ASCII padded with spaces on the right, as Identify has it. */
static void copy_string(char *to, const uint8_t *from, uint32_t length)
{
    while (length > 0 && (from[length - 1] == ' ' || from[length - 1] == 0))
        length--;
    for (uint32_t i = 0; i < length; i++)
        to[i] = from[i] >= 0x20 && from[i] < 0x7f ? (char)from[i] : '?';
    to[length] = '\0';
}

void nvme_parse_controller(const struct nvme_controller *c, const uint8_t *data,
                           struct nvme_controller_info *info)
{
    uint32_t limit = data[77]; /* MDTS */

    copy_string(info->serial, data + 4, 20);
    copy_string(info->model, data + 24, 40);
    copy_string(info->firmware, data + 64, 8);
    info->max_transfer = limit == 0 || limit > 32 ? 0 : 1ull << (c->page_shift + limit);
    info->namespaces = (uint32_t)load(data + 516, 4);
    info->dataset_management = (load(data + 520, 2) & (1u << 2)) != 0;
    info->write_cache = (data[525] & 1) != 0;
}

void nvme_parse_namespace(const uint8_t *data, struct nvme_namespace_info *info)
{
    uint32_t index = (data[26] & 0xfu) | (data[26] >> 5 & 3u) << 4;
    uint32_t formats = data[25] + 1u;
    uint32_t format = (uint32_t)load(data + 128 + 4 * index, 4);
    uint32_t atomic = 0;

    memset(info, 0, sizeof(*info));
    info->blocks = load(data, 8);
    info->block_shift = format >> 16 & 0xff;
    info->deallocate = (data[24] & 1) != 0;
    /* No metadata and no protection information: a block is its data. */
    info->usable = info->blocks != 0 && index < formats && index < 64 && info->block_shift >= 9 &&
                   info->block_shift <= 16 && (format & 0xffff) == 0 && (data[29] & 7) == 0 &&
                   info->blocks <= UINT64_MAX >> info->block_shift;
    if (!info->usable)
        return;
    /* NPWG, the unit writes should come in, when the namespace gives one. */
    if (data[24] & (1u << 4))
        atomic = (uint32_t)load(data + 64, 2);
    info->physical_block = (atomic + 1) << info->block_shift;
    if ((info->physical_block & (info->physical_block - 1)) != 0 || info->physical_block > 1u << 20)
        info->physical_block = 1u << info->block_shift;
}

void nvme_command_rw(struct nvme_command *command, bool write, uint32_t nsid, uint64_t block,
                     uint32_t blocks, bool force_unit_access)
{
    *command = (struct nvme_command){.cdw0 = write ? NVME_IO_WRITE : NVME_IO_READ,
                                     .nsid = nsid,
                                     .cdw10 = (uint32_t)block,
                                     .cdw11 = (uint32_t)(block >> 32),
                                     .cdw12 = (blocks - 1) | (force_unit_access ? 1u << 30 : 0)};
}

void nvme_prps_begin(struct nvme_prps *p, uint64_t *list, uint64_t list_bus, uint32_t capacity,
                     uint32_t page_shift)
{
    *p = (struct nvme_prps){
        .list = list, .list_bus = list_bus, .capacity = capacity, .page_shift = page_shift};
}

bool nvme_prps_add(struct nvme_prps *p, uint64_t bus, uint64_t length)
{
    uint64_t page = 1ull << p->page_shift;

    if (length == 0)
        return true;
    if (p->length == 0) {
        uint64_t part = page - (bus & (page - 1));

        if (bus & 3)
            return false;
        p->first = bus;
        if (part > length)
            part = length;
        p->length = part;
        bus += part;
        length -= part;
    }
    else {
        /* What is there so far has to end with a page, or go on within it. */
        uint64_t end = p->first + p->length;
        uint64_t last = p->entries ? p->list[p->entries - 1] : p->first & ~(page - 1);
        uint64_t used = end & (page - 1);

        if (used != 0) {
            uint64_t part = page - used;

            if (bus != last + used)
                return false;
            if (part > length)
                part = length;
            p->length += part;
            bus += part;
            length -= part;
        }
    }
    while (length > 0) {
        uint64_t part = length < page ? length : page;

        if ((bus & (page - 1)) != 0 || p->entries == p->capacity)
            return false;
        p->list[p->entries++] = bus;
        p->length += part;
        bus += part;
        length -= part;
    }
    return true;
}

void nvme_prps_end(const struct nvme_prps *p, struct nvme_command *command)
{
    command->prp1 = p->first;
    command->prp2 = p->entries == 0 ? 0 : p->entries == 1 ? p->list[0] : p->list_bus;
}
