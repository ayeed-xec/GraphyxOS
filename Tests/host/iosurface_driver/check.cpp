/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Processes that make surfaces, pass rights around, use them wrongly and die, against
 * a model that says what each of them has. At the end nothing is left.
 */

#include "IOSurfaceKernel.h"

static unsigned long checks, failures;
#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            printf("check.cpp:%d: failed: %s\n", __LINE__, #condition);                            \
        }                                                                                          \
    } while (0)

int steps, failing = -1, objects;
static OSBoolean yes, no;
OSBoolean *const kOSBooleanTrue = &yes, *const kOSBooleanFalse = &no;

/* ---- the kernel ---- */

#define PORTS 64
struct task { /* its send rights to objects */
    struct {
        OSObject *object;
        int *rights;
    } ports[PORTS];
};
static struct task the_kernel;
task_t const kernel_task = &the_kernel;

static IOLock *held[4];
static unsigned int locks;
static unsigned int next_rank;
IOLock *IOLockAlloc()
{
    if (!may())
        return NULL;
    IOLock *lock = (IOLock *)calloc(1, sizeof(IOLock));
    lock->rank = next_rank;
    return lock;
}
void IOLockFree(IOLock *lock)
{
    CHECK(!lock->held);
    free(lock);
}
void IOLockLock(IOLock *lock)
{
    if (lock->held || (locks > 0 && held[locks - 1]->rank >= lock->rank)) {
        printf("a lock is taken twice or out of order: %u\n", lock->rank);
        abort();
    }
    lock->held = true;
    held[locks++] = lock;
}
void IOLockUnlock(IOLock *lock)
{
    CHECK(lock->held && locks > 0 && held[locks - 1] == lock);
    lock->held = false;
    locks--;
}

OSData *OSData::withCapacity(unsigned int capacity)
{
    OSData *data = OSTypeAlloc(OSData);
    if (data)
        data->bytes = (uint8_t *)calloc(1, capacity + 1);
    return data;
}
bool OSData::appendBytes(const void *from, unsigned int count)
{
    if (!may())
        return false;
    bytes = (uint8_t *)realloc(bytes, length + count + 1);
    if (from)
        memcpy(bytes + length, from, count);
    else
        memset(bytes + length, 0, count);
    length += count;
    return true;
}
void OSData::free()
{
    ::free(bytes);
    OSObject::free();
}

IOMemoryDescriptor *IOMemoryDescriptor::withBytes(void *bytes, IOByteCount count)
{
    IOMemoryDescriptor *memory = new (std::nothrow) IOMemoryDescriptor;
    memory->memory = (uint8_t *)bytes;
    memory->size = count;
    memory->borrowed = true;
    return memory;
}
void IOMemoryDescriptor::free()
{
    CHECK(prepared == 0);
    if (!borrowed)
        ::free(memory);
    OSObject::free();
}
IOReturn IOMemoryDescriptor::prepare(UInt32)
{
    if (!may())
        return kIOReturnVMError;
    prepared++;
    return kIOReturnSuccess;
}
IOReturn IOMemoryDescriptor::complete(UInt32)
{
    prepared--;
    return kIOReturnSuccess;
}
IOByteCount IOMemoryDescriptor::readBytes(IOByteCount offset, void *to, IOByteCount count)
{
    CHECK(prepared > 0 && offset + count <= size);
    memcpy(to, memory + offset, count);
    return count;
}
IOByteCount IOMemoryDescriptor::writeBytes(IOByteCount offset, const void *from, IOByteCount count)
{
    CHECK(prepared > 0 && offset + count <= size);
    memcpy(memory + offset, from, count);
    return count;
}

IOBufferMemoryDescriptor *IOBufferMemoryDescriptor::inTaskWithOptions(task_t task,
                                                                      IOOptionBits options,
                                                                      size_t size, size_t alignment)
{
    IOBufferMemoryDescriptor *memory = OSTypeAlloc(IOBufferMemoryDescriptor);
    if (!memory)
        return NULL;
    CHECK(task != TASK_NULL || (options & kIOMemoryPageable));
    CHECK(size % alignment == 0);
    memory->size = size;
    memory->options = options;
    memory->in_kernel = task == kernel_task;
    /* What only its owner maps is not touched by the driver, however large. */
    memory->memory = memory->in_kernel ? (uint8_t *)malloc(size) : NULL;
    if (memory->in_kernel)
        memset(memory->memory, 0xA5, size);
    memory->purgeable = kIOMemoryPurgeableNonVolatile;
    return memory;
}
static bool wired; /* setPurgeable fails */
IOReturn IOBufferMemoryDescriptor::setPurgeable(IOOptionBits state, IOOptionBits *old)
{
    CHECK(options & kIOMemoryPurgeable);
    if (wired)
        return kIOReturnNotReady;
    *old = purgeable;
    if (state != kIOMemoryPurgeableKeepCurrent)
        purgeable = state;
    return kIOReturnSuccess;
}
IOReturn IOBufferMemoryDescriptor::setOwnership(task_t to, int, IOOptionBits)
{
    owner = to;
    return kIOReturnSuccess;
}

bool IOService::terminate(IOOptionBits)
{
    if (!inactive) {
        inactive = true;
        stop(under);
    }
    return true;
}

static mach_port_name_t port_give(task_t task, OSObject *object, int *rights)
{
    for (unsigned int i = 0; i < PORTS; i++) {
        if (task->ports[i].object == NULL) {
            task->ports[i].object = object;
            task->ports[i].rights = rights;
            (*rights)++;
            return 0x100 + i;
        }
    }
    return 0;
}
static void port_end(task_t task, mach_port_name_t name)
{
    OSObject *object = task->ports[name - 0x100].object;
    int *rights = task->ports[name - 0x100].rights;
    task->ports[name - 0x100].object = NULL;
    if (--*rights == 0) {
        free(rights);
        object->release();
    }
}
IOReturn IOUserClient2022::copyPortNameForObjectInTask(task_t task, OSObject *object,
                                                       mach_port_name_t *name)
{
    CHECK(locks == 0); /* it takes locks of its own, under which a right may end */
    *name = MACH_PORT_NULL;
    if (!may())
        return kIOReturnSuccess; /* so it is, with no name */
    int *rights = (int *)calloc(1, sizeof(int));
    *name = port_give(task, object, rights);
    if (*name == 0)
        ::free(rights);
    else
        object->retain();
    return kIOReturnSuccess;
}
IOReturn IOUserClient2022::copyObjectForPortNameInTask(task_t task, mach_port_name_t name,
                                                       OSObject **object)
{
    *object = NULL;
    if (name < 0x100 || name >= 0x100 + PORTS || !task->ports[name - 0x100].object)
        return kIOReturnError;
    *object = task->ports[name - 0x100].object;
    (*object)->retain();
    return kIOReturnSuccess;
}

IOReturn IOUserClient2022::dispatchExternalMethod(uint32_t selector,
                                                  IOExternalMethodArgumentsOpaque *arguments,
                                                  const IOExternalMethodDispatch2022 methods[],
                                                  size_t count, OSObject *target, void *reference)
{
    if (selector >= count)
        return kIOReturnBadArgument;
    const IOExternalMethodDispatch2022 *method = &methods[selector];
    const uint64_t in = arguments->structureInputDescriptor
                            ? arguments->structureInputDescriptor->getLength()
                            : arguments->structureInputSize;
    const uint64_t out = arguments->structureOutputDescriptor
                             ? arguments->structureOutputDescriptor->getLength()
                             : arguments->structureOutputSize;
    if (arguments->scalarInputCount != method->checkScalarInputCount ||
        arguments->scalarOutputCount != method->checkScalarOutputCount ||
        (method->checkStructureInputSize != kIOUCVariableStructureSize &&
         in != method->checkStructureInputSize) ||
        (method->checkStructureOutputSize != kIOUCVariableStructureSize &&
         out != method->checkStructureOutputSize))
        return kIOReturnBadArgument;
    return method->function(target, reference, arguments);
}

/* ---- processes ---- */

static IOSurfaceRoot *root;

struct process {
    struct task task;
    IOSurfaceClient *client;
};

static bool process_start(struct process *p)
{
    next_rank = 0;
    p->client = OSTypeAlloc(IOSurfaceClient);
    if (!p->client)
        return false;
    p->client->under = root;
    if (p->client->initWithTask(&p->task, NULL, 0, NULL) && p->client->start(root)) {
        CHECK(p->client->settings == 4);
        next_rank = 2;
        return true;
    }
    p->client->release();
    p->client = NULL;
    return false;
}
static void process_end(struct process *p)
{
    if (p->client) {
        p->client->clientClose();
        p->client->release();
        p->client = NULL;
    }
    for (unsigned int i = 0; i < PORTS; i++) {
        if (p->task.ports[i].object)
            port_end(&p->task, 0x100 + i);
    }
}

static IOReturn call(struct process *p, uint32_t method, uint64_t a, uint64_t b, uint32_t inputs,
                     uint64_t *output, uint32_t outputs, const void *in, uint32_t in_size,
                     void *out, uint32_t *out_size)
{
    const uint64_t input[2] = {a, b};
    IOExternalMethodArgumentsOpaque arguments = {};
    arguments.scalarInput = input;
    arguments.scalarInputCount = inputs;
    arguments.scalarOutput = output;
    arguments.scalarOutputCount = outputs;
    if (in_size > 4096) {
        arguments.structureInputDescriptor =
            IOMemoryDescriptor::withBytes(const_cast<void *>(in), in_size);
    }
    else {
        arguments.structureInput = in;
        arguments.structureInputSize = in_size;
    }
    if (out_size && *out_size > 4096) {
        arguments.structureOutputDescriptor = IOMemoryDescriptor::withBytes(out, *out_size);
    }
    else if (out_size) {
        arguments.structureOutput = out;
        arguments.structureOutputSize = *out_size;
    }
    const IOReturn result = p->client->externalMethod(method, &arguments);
    CHECK(locks == 0);
    if (arguments.structureInputDescriptor)
        arguments.structureInputDescriptor->release();
    if (arguments.structureOutputDescriptor)
        arguments.structureOutputDescriptor->release();
    else if (out_size)
        *out_size = arguments.structureOutputSize;
    return result;
}
static IOReturn create(struct process *p, const IOSurfaceCreateRequest *request,
                       IOSurfaceInfo *info)
{
    uint32_t size = sizeof(*info);
    return call(p, kIOSurfaceMethodCreate, 0, 0, 0, NULL, 0, request, sizeof(*request), info,
                &size);
}
static IOReturn look(struct process *p, uint32_t method, uint64_t what, IOSurfaceInfo *info)
{
    uint32_t size = sizeof(*info);
    return call(p, method, what, 0, 1, NULL, 0, NULL, 0, info, &size);
}
static IOReturn one(struct process *p, uint32_t method, uint64_t number)
{
    return call(p, method, number, 0, 1, NULL, 0, NULL, 0, NULL, NULL);
}
static IOReturn trap(struct process *p, uint32_t index, uint64_t number, uint64_t read = 0)
{
    IOService *target = NULL;
    IOExternalTrap *entry = p->client->getTargetAndTrapForIndex(&target, index);
    CHECK(entry != NULL && target == p->client);
    if (entry == NULL)
        return kIOReturnBadArgument;
    return (target->*entry->func)((void *)number, (void *)read, NULL, NULL, NULL, NULL);
}
static IOReturn purge(struct process *p, uint64_t number, uint64_t state, uint64_t *before)
{
    return call(p, kIOSurfaceMethodSetPurgeable, number, state, 2, before, 1, NULL, 0, NULL, NULL);
}
static mach_port_name_t make_port(struct process *p, uint64_t number, IOReturn *result)
{
    uint64_t name = 0;
    *result = call(p, kIOSurfaceMethodMakePort, number, 0, 1, &name, 1, NULL, 0, NULL, NULL);
    return (mach_port_name_t)name;
}
static const surface_page *page_of(struct process *p, uint32_t number)
{
    IOMemoryDescriptor *memory = NULL;
    IOOptionBits options = 0;
    if (p->client->clientMemoryForType(number << 2 | kIOSurfaceMemoryState, &options, &memory) !=
        kIOReturnSuccess)
        return NULL;
    CHECK(options == kIOMapReadOnly);
    const surface_page *page =
        (const surface_page *)static_cast<IOBufferMemoryDescriptor *>(memory)->getBytesNoCopy();
    memory->release(); /* the surface has it */
    return page;
}
static IOBufferMemoryDescriptor *pixels_of(struct process *p, uint32_t number, bool read_only)
{
    IOMemoryDescriptor *memory = NULL;
    IOOptionBits options = 0;
    if (p->client->clientMemoryForType(
            number << 2 | (read_only ? kIOSurfaceMemoryPixelsReadOnly : kIOSurfaceMemoryPixels),
            &options, &memory) != kIOReturnSuccess)
        return NULL;
    CHECK(options == (read_only ? (IOOptionBits)kIOMapReadOnly : 0));
    memory->release();
    return static_cast<IOBufferMemoryDescriptor *>(memory);
}

static IOSurfaceCreateRequest request_of(uint32_t width, uint32_t height)
{
    IOSurfaceCreateRequest request = {};
    request.whole.width = width;
    request.whole.height = height;
    request.whole.bytesPerElement = 4;
    request.pixelFormat = 0x42475241;
    return request;
}

static bool root_start()
{
    next_rank = 1;
    root = OSTypeAlloc(IOSurfaceRoot);
    if (!root)
        return false;
    if (root->init() && root->start(NULL))
        return true;
    root->release();
    root = NULL;
    return false;
}

/* ---- the plan ---- */

static struct process A, B;

static void t_rules()
{
    IOSurfaceCreateRequest request = request_of(100, 50);
    IOSurfaceInfo info = {}, other = {};
    IOReturn result;
    uint64_t before = 9;

    CHECK(root_start() && process_start(&A) && process_start(&B));
    CHECK(create(&A, &request, &info) == kIOReturnSuccess);
    CHECK(info.whole.width == 100 && info.whole.height == 50 && info.whole.bytesPerRow == 512 &&
          info.allocSize == 32768 && info.planeCount == 0 && info.pixelFormat == 0x42475241 &&
          info.identifier == 1);
    IOBufferMemoryDescriptor *pixels = pixels_of(&A, 1, false);
    CHECK(pixels && pixels->getLength() == 32768 && pixels->owner == &A.task);
    CHECK(pixels_of(&A, 1, true) == pixels);

    /* A number grants nothing to who does not have it. */
    CHECK(look(&B, kIOSurfaceMethodLookup, 1, &other) == kIOReturnNotFound);
    CHECK(look(&B, kIOSurfaceMethodLookup, UINT64_C(0x100000001), &other) == kIOReturnNotFound);
    CHECK(!page_of(&B, 1) && !pixels_of(&B, 1, true));
    CHECK(trap(&B, kIOSurfaceTrapUse, 1) == kIOReturnNotFound);
    CHECK(one(&B, kIOSurfaceMethodRelease, 1) == kIOReturnNotFound);
    CHECK(make_port(&B, 1, &result) == 0 && result == kIOReturnNotFound);
    CHECK(look(&A, kIOSurfaceMethodLookup, 1, &other) == kIOReturnSuccess);
    CHECK(memcmp(&info, &other, sizeof(info)) == 0);
    CHECK(one(&A, kIOSurfaceMethodRelease, 1) == kIOReturnSuccess);

    /* A right does. It alone is a use. */
    const surface_page *page = page_of(&A, 1);
    CHECK(page && page->in_use == 0 && page->seed == 0);
    mach_port_name_t right = make_port(&A, 1, &result);
    CHECK(result == kIOReturnSuccess && right != 0 && page->in_use == 1 && page->use_count == 0);
    CHECK(look(&B, kIOSurfaceMethodLookupPort, right, &other) == kIOReturnNotFound);
    struct task *a = &A.task;
    mach_port_name_t passed =
        port_give(&B.task, a->ports[right - 0x100].object, a->ports[right - 0x100].rights);
    port_end(&A.task, right);
    CHECK(page->in_use == 1);
    CHECK(look(&B, kIOSurfaceMethodLookupPort, passed, &other) == kIOReturnSuccess);
    CHECK(memcmp(&info, &other, sizeof(info)) == 0);
    port_end(&B.task, passed);
    CHECK(page->in_use == 0);
    CHECK(look(&B, kIOSurfaceMethodLookupPort, passed, &other) == kIOReturnNotFound);
    CHECK(look(&B, kIOSurfaceMethodLookupPort, UINT64_C(0x100000000) | passed, &other) ==
          kIOReturnNotFound);

    /* An object of another driver behind a right is none of ours. */
    OSObject *foreign = new (std::nothrow) OSData;
    int *rights = (int *)calloc(1, sizeof(int));
    passed = port_give(&B.task, foreign, rights);
    CHECK(look(&B, kIOSurfaceMethodLookupPort, passed, &other) == kIOReturnNotFound);
    CHECK(foreign->getRetainCount() == 1);
    port_end(&B.task, passed);

    /* The one that made it goes, and the other still has it, with the uses of its own. */
    CHECK(trap(&A, kIOSurfaceTrapUse, 1) == kIOReturnSuccess);
    CHECK(trap(&A, kIOSurfaceTrapUse, 1) == kIOReturnSuccess);
    CHECK(trap(&B, kIOSurfaceTrapUse, 1) == kIOReturnSuccess);
    CHECK(page->use_count == 3 && page->in_use == 1);
    CHECK(trap(&A, kIOSurfaceTrapLock, 1, 0) == kIOReturnSuccess);
    CHECK(trap(&A, kIOSurfaceTrapLock, 1, 1) == kIOReturnSuccess && page->seed == 1);
    CHECK(trap(&B, kIOSurfaceTrapUnlock, 1, 0) == kIOReturnNotPermitted);
    CHECK(purge(&B, 1, SURFACE_VOLATILE, &before) == kIOReturnNotReady);
    process_end(&A);
    CHECK(page->use_count == 1 && page_of(&B, 1) == page);
    CHECK(trap(&B, kIOSurfaceTrapUnuse, 1) == kIOReturnSuccess);
    CHECK(trap(&B, kIOSurfaceTrapUnuse, 1) == kIOReturnNotPermitted);

    /* The machine takes what is volatile. */
    pixels = pixels_of(&B, 1, true);
    CHECK(purge(&B, 1, SURFACE_VOLATILE, &before) == kIOReturnSuccess &&
          before == SURFACE_NON_VOLATILE && pixels->purgeable == kIOMemoryPurgeableVolatile);
    CHECK(trap(&B, kIOSurfaceTrapUse, 1) == kIOReturnNotReady);
    CHECK(purge(&B, 1, SURFACE_KEEP_CURRENT, &before) == kIOReturnSuccess &&
          before == SURFACE_VOLATILE);
    pixels->purgeable = kIOMemoryPurgeableEmpty;
    CHECK(purge(&B, 1, SURFACE_KEEP_CURRENT, &before) == kIOReturnSuccess &&
          before == SURFACE_EMPTY && page->purgeable == SURFACE_EMPTY);
    CHECK(purge(&B, 1, SURFACE_NON_VOLATILE, &before) == kIOReturnSuccess &&
          before == SURFACE_EMPTY && pixels->purgeable == kIOMemoryPurgeableNonVolatile);
    CHECK(purge(&B, 1, 4, &before) == kIOReturnBadArgument);
    CHECK(purge(&B, 1, UINT64_C(0x100000001), &before) == kIOReturnBadArgument);
    wired = true;
    CHECK(purge(&B, 1, SURFACE_VOLATILE, &before) == kIOReturnNotReady &&
          page->purgeable == SURFACE_NON_VOLATILE);
    wired = false;
    CHECK(one(&B, kIOSurfaceMethodRelease, 1) == kIOReturnSuccess);
    CHECK(look(&B, kIOSurfaceMethodLookup, 1, &other) == kIOReturnNotFound);

    /* Global ones, and numbers that do not come again. */
    request.flags = kIOSurfaceCreateGlobal;
    CHECK(create(&B, &request, &info) == kIOReturnSuccess && info.identifier == 2);
    CHECK(process_start(&A));
    CHECK(look(&A, kIOSurfaceMethodLookup, 2, &other) == kIOReturnSuccess);
    CHECK(one(&B, kIOSurfaceMethodRelease, 2) == kIOReturnSuccess);
    CHECK(page_of(&A, 2) && !page_of(&B, 2));

    process_end(&A);
    process_end(&B);
    root->release();
    CHECK(objects == 2);
}

/* Property lists of any bytes, and two processes that change them at once. */
static void t_values()
{
    static uint8_t in[kIOSurfaceValuesMax + 1], out[kIOSurfaceValuesMax];
    static const uint32_t sizes[] = {0, 1, 100, 4096, 4097, kIOSurfaceValuesMax};
    IOSurfaceCreateRequest request = request_of(16, 16);
    IOSurfaceInfo info = {};
    uint64_t said[2] = {7, 7};
    uint32_t size = sizeof(out);

    request.flags = kIOSurfaceCreateGlobal;
    for (size_t i = 0; i < sizeof(in); i++)
        in[i] = (uint8_t)(i * 7 + 1);
    CHECK(root_start() && process_start(&A) && process_start(&B));
    CHECK(create(&A, &request, &info) == kIOReturnSuccess);
    CHECK(look(&B, kIOSurfaceMethodLookup, 1, &info) == kIOReturnSuccess);
    CHECK(call(&A, kIOSurfaceMethodCopyValues, 1, 0, 1, said, 2, NULL, 0, out, &size) ==
              kIOReturnSuccess &&
          said[0] == 0 && said[1] == 0);
    for (uint32_t i = 0; i < 6; i++) {
        CHECK(call(&A, kIOSurfaceMethodSetValues, 1, i, 2, NULL, 0, in, sizes[i], NULL, NULL) ==
              kIOReturnSuccess);
        CHECK(call(&B, kIOSurfaceMethodSetValues, 1, i, 2, NULL, 0, in, 5, NULL, NULL) ==
              kIOReturnBusy);
        for (int small = 0; small < 2; small++) {
            size = small ? sizes[i] : (uint32_t)sizeof(out);
            memset(out, 0, sizeof(out));
            CHECK(call(&B, kIOSurfaceMethodCopyValues, 1, 0, 1, said, 2, NULL, 0, out, &size) ==
                  kIOReturnSuccess);
            CHECK(said[0] == sizes[i] && said[1] == i + 1 && memcmp(in, out, sizes[i]) == 0);
        }
        if (sizes[i] > 0) { /* too little room says how much it takes */
            size = sizes[i] - 1;
            CHECK(call(&B, kIOSurfaceMethodCopyValues, 1, 0, 1, said, 2, NULL, 0, out, &size) ==
                      kIOReturnNoSpace &&
                  said[0] == sizes[i]);
        }
    }
    CHECK(call(&A, kIOSurfaceMethodSetValues, 1, 6, 2, NULL, 0, in, sizeof(in), NULL, NULL) ==
          kIOReturnBadArgument);
    CHECK(call(&A, kIOSurfaceMethodSetValues, 2, 0, 2, NULL, 0, in, 5, NULL, NULL) ==
          kIOReturnNotFound);
    CHECK(call(&A, kIOSurfaceMethodCopyValues, 2, 0, 1, said, 2, NULL, 0, out, &size) ==
          kIOReturnNotFound);
    process_end(&A);
    process_end(&B);
    root->release();
    CHECK(objects == 2);
}

static uint32_t dice = 1;
static uint32_t roll(uint32_t sides)
{
    dice = dice * 1664525u + 1013904223u;
    return (uint32_t)(((uint64_t)dice * sides) >> 32);
}

/* What three processes do in any order, and what each of them has then. */
#define NUMBERS 512
static struct process crowd[3];
static struct {
    uint32_t references[3], uses[3], reads[3], writes[3];
    uint32_t seed;
    bool global;
    bool seen;
} known[NUMBERS + 1];

static uint32_t rights_to(uint32_t number)
{
    OSObject *found[3 * PORTS];
    uint32_t count = 0;
    for (int p = 0; p < 3; p++) {
        for (int i = 0; i < PORTS; i++) {
            IOSurfaceRight *right = OSDynamicCast(IOSurfaceRight, crowd[p].task.ports[i].object);
            if (!right || right->surface()->number != number)
                continue;
            uint32_t k = 0;
            while (k < count && found[k] != right)
                k++;
            if (k == count)
                found[count++] = right;
        }
    }
    return count;
}
static bool lives(uint32_t n)
{
    return known[n].references[0] || known[n].references[1] || known[n].references[2] ||
           rights_to(n) != 0;
}
static void forget(uint32_t n, int p)
{
    known[n].references[p] = known[n].uses[p] = known[n].reads[p] = known[n].writes[p] = 0;
}
static void crowd_check()
{
    for (uint32_t n = 1; n <= NUMBERS && known[n].seen; n++) {
        const uint32_t uses = known[n].uses[0] + known[n].uses[1] + known[n].uses[2];
        for (int p = 0; p < 3; p++) {
            const surface_page *page = crowd[p].client ? page_of(&crowd[p], n) : NULL;
            CHECK((page != NULL) == (known[n].references[p] != 0));
            if (page)
                CHECK(page->seed == known[n].seed && page->use_count == uses &&
                      page->in_use == (uses != 0 || rights_to(n) != 0));
        }
        IOSurface *surface = root->copyHeld(n, false);
        CHECK((surface != NULL) == lives(n));
        if (surface)
            root->unhold(surface);
    }
}

static void crowd_step(uint32_t *last)
{
    const int p = (int)roll(3);
    struct process *who = &crowd[p];
    const uint32_t n = *last == 0 ? 1 : *last - roll(*last < 6 ? *last : 6);
    const bool mine = known[n].references[p] != 0;
    IOSurfaceInfo info = {};
    IOReturn result;

    if (!who->client) {
        CHECK(process_start(who));
        return;
    }
    switch (roll(12)) {
    case 0:
        if (*last < NUMBERS) {
            const uint32_t width = 1 + roll(64);
            IOSurfaceCreateRequest request = request_of(width, 1 + roll(64));
            request.flags = roll(2) ? kIOSurfaceCreateGlobal : 0;
            CHECK(create(who, &request, &info) == kIOReturnSuccess && info.identifier == *last + 1);
            known[++*last].references[p] = 1;
            known[*last].seen = true;
            known[*last].global = request.flags != 0;
        }
        break;
    case 1:
        result = look(who, kIOSurfaceMethodLookup, n, &info);
        CHECK((result == kIOReturnSuccess) == (mine || (known[n].global && lives(n))));
        if (result == kIOReturnSuccess)
            known[n].references[p]++;
        break;
    case 2:
    case 3:
        CHECK((one(who, kIOSurfaceMethodRelease, n) == kIOReturnSuccess) == mine);
        if (mine && --known[n].references[p] == 0)
            forget(n, p);
        break;
    case 4: {
        const mach_port_name_t name = make_port(who, n, &result);
        CHECK((name != 0) == (result == kIOReturnSuccess));
        CHECK(mine || result == kIOReturnNotFound);
        break;
    }
    case 5: { /* a right goes to another process, or is copied */
        const uint32_t i = roll(8);
        if (who->task.ports[i].object)
            (void)port_give(&crowd[roll(3)].task, who->task.ports[i].object,
                            who->task.ports[i].rights);
        break;
    }
    case 6:
    case 7: {
        const uint32_t i = roll(8);
        if (who->task.ports[i].object)
            port_end(&who->task, 0x100 + i);
        break;
    }
    case 8: {
        const uint32_t i = roll(8);
        IOSurfaceRight *right = OSDynamicCast(IOSurfaceRight, who->task.ports[i].object);
        result = look(who, kIOSurfaceMethodLookupPort, 0x100 + i, &info);
        CHECK((result == kIOReturnSuccess) == (right != NULL));
        if (right) {
            CHECK(info.identifier == right->surface()->number);
            known[info.identifier].references[p]++;
        }
        break;
    }
    case 9: {
        const bool read = roll(2) != 0;
        uint32_t *count = read ? &known[n].reads[p] : &known[n].writes[p];
        if (roll(2)) {
            CHECK((trap(who, kIOSurfaceTrapLock, n, read) == kIOReturnSuccess) == mine);
            *count += mine;
            known[n].seed += mine && !read;
        }
        else {
            CHECK((trap(who, kIOSurfaceTrapUnlock, n, read) == kIOReturnSuccess) == (*count != 0));
            *count -= *count != 0;
        }
        break;
    }
    case 10:
        if (roll(2)) {
            CHECK((trap(who, kIOSurfaceTrapUse, n) == kIOReturnSuccess) == mine);
            known[n].uses[p] += mine;
        }
        else {
            CHECK((trap(who, kIOSurfaceTrapUnuse, n) == kIOReturnSuccess) ==
                  (known[n].uses[p] != 0));
            known[n].uses[p] -= known[n].uses[p] != 0;
        }
        break;
    case 11:
        if (roll(12) == 0) {
            process_end(who);
            for (uint32_t k = 1; k <= *last; k++)
                forget(k, p);
        }
        break;
    }
}

static void t_crowd()
{
    for (uint32_t seed = 1; seed <= 40; seed++) {
        uint32_t last = 0;
        dice = seed;
        memset(known, 0, sizeof(known));
        CHECK(root_start());
        for (int i = 0; i < 3000; i++) {
            crowd_step(&last);
            if (i % 50 == 0)
                crowd_check();
        }
        crowd_check();
        for (int p = 0; p < 3; p++)
            process_end(&crowd[p]);
        root->release();
        CHECK(objects == 2);
        if (failures)
            return;
    }
}

/* Every step that can fail does so once, and nothing is lost by it. */
static void t_failures()
{
    static uint8_t bytes[9000];
    for (int at = 0;; at++) {
        IOSurfaceCreateRequest request = request_of(10, 10);
        IOSurfaceInfo info = {};
        IOReturn result;
        uint64_t said[2];
        uint32_t size = sizeof(bytes);

        steps = 0;
        failing = at;
        if (root_start()) {
            if (process_start(&A)) {
                result = create(&A, &request, &info);
                CHECK(result == kIOReturnSuccess || result == kIOReturnNoMemory);
                if (result == kIOReturnSuccess) {
                    const mach_port_name_t name = make_port(&A, 1, &result);
                    CHECK((name != 0) == (result == kIOReturnSuccess));
                    CHECK(page_of(&A, 1)->in_use == (name != 0));
                    if (name)
                        CHECK(look(&A, kIOSurfaceMethodLookupPort, name, &info) ==
                              kIOReturnSuccess);
                    result = call(&A, kIOSurfaceMethodSetValues, 1, 0, 2, NULL, 0, bytes,
                                  sizeof(bytes), NULL, NULL);
                    (void)call(&A, kIOSurfaceMethodCopyValues, 1, 0, 1, said, 2, NULL, 0, bytes,
                               &size);
                    CHECK(said[1] == (result == kIOReturnSuccess));
                }
            }
            process_end(&A);
            root->release();
        }
        CHECK(objects == 2);
        if (steps <= at)
            break;
    }
    failing = -1;
}

/* Requests and calls of a program that means harm. */
static void t_noise()
{
    IOSurfaceInfo info = {};
    CHECK(root_start() && process_start(&A));
    for (int i = 0; i < 200000; i++) {
        const uint32_t width = 1 + roll(100);
        IOSurfaceCreateRequest request = request_of(width, 1 + roll(100));
        uint64_t *words = (uint64_t *)&request;
        for (uint32_t k = roll(4); k > 0; k--) {
            const uint32_t at = roll(sizeof(request) / 8);
            const uint32_t shift = roll(33);
            words[at] = roll(2) ? roll(70000) : (uint64_t)roll(UINT32_MAX) << shift;
        }
        if (create(&A, &request, &info) != kIOReturnSuccess)
            continue;
        CHECK(info.allocSize != 0 && info.allocSize % SURFACE_PAGE == 0 &&
              info.allocSize <= SURFACE_BYTES_MAX && info.planeCount <= kIOSurfaceSharedPlanes);
        CHECK(info.whole.width == request.whole.width || info.planeCount != 0);
        CHECK(one(&A, kIOSurfaceMethodRelease, info.identifier) == kIOReturnSuccess);
    }
    CHECK(call(&A, kIOSurfaceMethodCount, 1, 0, 1, NULL, 0, NULL, 0, NULL, NULL) != 0);
    IOService *target = NULL;
    CHECK(A.client->getTargetAndTrapForIndex(&target, kIOSurfaceTrapCount) == NULL);
    CHECK(A.client->getTargetAndTrapForIndex(&target, UINT32_MAX) == NULL && target == NULL);
    CHECK(A.client->clientMemoryForType(7, NULL, NULL) != kIOReturnSuccess);

    /* No more than so many, and all of them go with the process. */
    IOSurfaceCreateRequest request = request_of(1, 1);
    uint32_t count = 0;
    while (create(&A, &request, &info) == kIOReturnSuccess)
        count++;
    CHECK(count == 16384);
    process_end(&A);
    CHECK(process_start(&A));
    CHECK(create(&A, &request, &info) == kIOReturnSuccess);
    process_end(&A);
    root->release();
    CHECK(objects == 2);

    IOSurfaceClient *client = new (std::nothrow) IOSurfaceClient;
    CHECK(!client->initWithTask(&A.task, NULL, 1, NULL)); /* there is one type */
    client->release();
}

int main()
{
    t_rules();
    t_values();
    t_failures();
    t_crowd();
    t_noise();
    CHECK(objects == 2 && locks == 0);
    printf("iosurface_driver: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
