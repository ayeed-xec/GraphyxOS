/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef NVME_H
#define NVME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The NVM Express side of the driver: registers, commands and queues, from the
 * NVMe Base Specification 2.0 and the NVM Command Set Specification 1.0. It
 * knows nothing of IOKit, so Tests/host/nvme runs it against a model of a
 * controller. Everything on the wire is little-endian, as both processors are.
 */

/* Controller registers (Base 3.1.3). */
#define NVME_CAP 0x00
#define NVME_VS 0x08
#define NVME_CC 0x14
#define NVME_CSTS 0x1c
#define NVME_AQA 0x24
#define NVME_ASQ 0x28
#define NVME_ACQ 0x30
#define NVME_DOORBELLS 0x1000

#define NVME_CC_EN (1u << 0)
#define NVME_CC_SHN_NORMAL (1u << 14)
#define NVME_CC_SHN_MASK (3u << 14)
#define NVME_CC_IOSQES (6u << 16) /* 64 bytes */
#define NVME_CC_IOCQES (4u << 20) /* 16 bytes */
#define NVME_CSTS_RDY (1u << 0)
#define NVME_CSTS_CFS (1u << 1)
#define NVME_CSTS_SHST_MASK (3u << 2)
#define NVME_CSTS_SHST_COMPLETE (2u << 2)

enum {
    NVME_ADMIN_DELETE_SQ = 0x00,
    NVME_ADMIN_CREATE_SQ = 0x01,
    NVME_ADMIN_DELETE_CQ = 0x04,
    NVME_ADMIN_CREATE_CQ = 0x05,
    NVME_ADMIN_IDENTIFY = 0x06,
    NVME_ADMIN_SET_FEATURES = 0x09,

    NVME_IO_FLUSH = 0x00,
    NVME_IO_WRITE = 0x01,
    NVME_IO_READ = 0x02,
    NVME_IO_DATASET_MANAGEMENT = 0x09,
};

#define NVME_IDENTIFY_NAMESPACE 0
#define NVME_IDENTIFY_CONTROLLER 1
#define NVME_IDENTIFY_NAMESPACE_LIST 2
#define NVME_FEATURE_WRITE_CACHE 0x06
#define NVME_FEATURE_QUEUES 0x07
#define NVME_IDENTIFY_SIZE 4096u
#define NVME_DSM_MAX_RANGES 256u

/* A completion's status without the phase: type << 8 | code, and two flags. */
#define NVME_STATUS_CODE(s) ((s) & 0x7ffu)
#define NVME_STATUS_DNR (1u << 14)
#define NVME_SC_SUCCESS 0x000u
#define NVME_SC_ABORTED 0x007u
#define NVME_SC_INVALID_NAMESPACE 0x00bu
#define NVME_SC_LBA_RANGE 0x080u
#define NVME_SC_CAPACITY 0x081u
#define NVME_SC_NOT_READY 0x082u
#define NVME_SC_READ_ONLY 0x182u
#define NVME_SC_WRITE_FAULT 0x280u
#define NVME_SC_READ_ERROR 0x281u
#define NVME_SC_ACCESS_DENIED 0x286u

struct nvme_command {
    uint32_t cdw0; /* opcode, and the identifier in the upper half */
    uint32_t nsid;
    uint32_t cdw2;
    uint32_t cdw3;
    uint64_t metadata;
    uint64_t prp1;
    uint64_t prp2;
    uint32_t cdw10;
    uint32_t cdw11;
    uint32_t cdw12;
    uint32_t cdw13;
    uint32_t cdw14;
    uint32_t cdw15;
};

struct nvme_completion {
    uint32_t result;
    uint32_t reserved;
    uint16_t sq_head;
    uint16_t sq_id;
    uint16_t cid;
    uint16_t status; /* phase in bit 0 */
};

struct nvme_dsm_range {
    uint32_t attributes;
    uint32_t blocks;
    uint64_t start;
};

_Static_assert(sizeof(struct nvme_command) == 64, "a submission entry");
_Static_assert(sizeof(struct nvme_completion) == 16, "a completion entry");
_Static_assert(sizeof(struct nvme_dsm_range) == 16, "a dataset management range");

/* How the core reaches the machine. */
struct nvme_host {
    void *context;
    uint32_t (*read32)(void *context, uint32_t offset);
    void (*write32)(void *context, uint32_t offset, uint32_t value);
    void (*sleep_ms)(void *context, uint32_t ms);
};

/*
 * A submission queue and the completion queue that answers it. The caller owns
 * the memory, serialises the calls, and names commands by identifiers below
 * `depth - 1`, of which each is in flight once at most: that bounds the
 * commands, so neither queue can overrun.
 */
struct nvme_queue {
    const struct nvme_host *host;
    struct nvme_command *sq;
    volatile struct nvme_completion *cq;
    uint32_t sq_doorbell;
    uint32_t cq_doorbell;
    uint16_t id;
    uint16_t depth;
    uint16_t sq_tail;
    uint16_t cq_head;
    uint16_t phase;
};

struct nvme_controller {
    struct nvme_host host;
    uint64_t cap;
    uint32_t version;
    uint32_t page_shift; /* the memory page size PRPs count in */
    uint32_t max_depth;  /* entries of an I/O queue */
    uint32_t ready_ms;   /* how long a change of CC.EN may take */
    struct nvme_queue admin;
    uint16_t admin_cid;
};

/* What the driver needs of Identify Controller. The strings end in NUL. */
struct nvme_controller_info {
    char serial[21];
    char model[41];
    char firmware[9];
    uint64_t max_transfer; /* bytes, 0 without a limit */
    uint32_t namespaces;
    bool write_cache;
    bool dataset_management;
};

struct nvme_namespace_info {
    uint64_t blocks;
    uint32_t block_shift;
    uint32_t physical_block; /* bytes */
    bool deallocate;         /* blocks can be given back */
    bool usable;             /* a format this driver reads and writes */
};

/* Reads the capabilities. False for a controller this driver cannot run. */
bool nvme_controller_init(struct nvme_controller *c, const struct nvme_host *host,
                          uint32_t max_page_shift);

/*
 * Stops the controller, gives it the admin queues (each a memory page,
 * `sq_bus` and `cq_bus` their addresses for the device) and starts it. Every
 * command it had is gone afterwards.
 */
bool nvme_controller_start(struct nvme_controller *c, struct nvme_command *sq, uint64_t sq_bus,
                           struct nvme_completion *cq, uint64_t cq_bus);
bool nvme_controller_stop(struct nvme_controller *c);
/* Tells the controller that power may go: it writes out what it holds. */
bool nvme_controller_shutdown(struct nvme_controller *c, uint32_t limit_ms);
/* True when the controller has given up or is no longer there. */
bool nvme_controller_failed(const struct nvme_controller *c);

/* Admin commands wait for their answer. They return a status, or -1. */
int nvme_admin(struct nvme_controller *c, struct nvme_command *command, uint32_t limit_ms,
               uint32_t *result);
int nvme_identify(struct nvme_controller *c, uint32_t what, uint32_t nsid, uint64_t bus);
int nvme_set_feature(struct nvme_controller *c, uint32_t feature, uint32_t value, uint32_t *result);
/* Creates an I/O queue pair in the controller and readies `q` for it. */
int nvme_create_queue(struct nvme_controller *c, struct nvme_queue *q, uint16_t id, uint16_t depth,
                      struct nvme_command *sq, uint64_t sq_bus, struct nvme_completion *cq,
                      uint64_t cq_bus, uint16_t vector);

void nvme_parse_controller(const struct nvme_controller *c, const uint8_t *data,
                           struct nvme_controller_info *info);
void nvme_parse_namespace(const uint8_t *data, struct nvme_namespace_info *info);

void nvme_queue_submit(struct nvme_queue *q, struct nvme_command *command, uint16_t cid);
/* Takes the next answer, or returns false. nvme_queue_reaped tells the device. */
bool nvme_queue_reap(struct nvme_queue *q, struct nvme_completion *completion);
void nvme_queue_reaped(struct nvme_queue *q);

void nvme_command_rw(struct nvme_command *command, bool write, uint32_t nsid, uint64_t block,
                     uint32_t blocks, bool force_unit_access);

/*
 * The addresses of a transfer (Base 4.1.1), fed one physical segment at a time.
 * `list` has room for `capacity` entries and is at `list_bus` for the device.
 */
struct nvme_prps {
    uint64_t *list;
    uint64_t list_bus;
    uint32_t capacity;
    uint32_t page_shift;
    uint32_t entries;
    uint64_t first;
    uint64_t length;
};

void nvme_prps_begin(struct nvme_prps *p, uint64_t *list, uint64_t list_bus, uint32_t capacity,
                     uint32_t page_shift);
/* False when PRPs cannot say it: a gap inside a page, or too many pages. */
bool nvme_prps_add(struct nvme_prps *p, uint64_t bus, uint64_t length);
void nvme_prps_end(const struct nvme_prps *p, struct nvme_command *command);

#endif /* NVME_H */
