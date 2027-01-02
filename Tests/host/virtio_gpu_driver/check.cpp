/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The IOKit half of the virtio-gpu driver, as it is built into the kernel, on the
 * model of the device: whatever fails, nothing leaks, nothing is used after it was
 * freed, and the screen shows one picture that belongs there.
 */

#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "VirtIOGPUFramebuffer.h"

static int checks, failed;

#define CHECK(condition, ...)                                                                      \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failed++;                                                                              \
            printf("FAIL %s:%d: %s: ", __func__, __LINE__, #condition);                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while (0)

/* The sanitizer's own functions; not every clang comes with its header. */
extern "C" {
void __asan_poison_memory_region(void const volatile *at, size_t size);
void __asan_unpoison_memory_region(void const volatile *at, size_t size);
void *__asan_region_is_poisoned(void *at, size_t size);
}

/* The objects are counted here: the console's memory is left on purpose. */
extern "C" const char *__asan_default_options(void)
{
    return "detect_leaks=0";
}

/* --- What the driver runs on --- */

int steps, failing = -1, objects, answers;
bool eager;
IOReturn answered;
struct model model;
Platform platform;
void *const kernel_task = NULL;
static const OSSymbol *const panic_action = new (std::nothrow) OSSymbol;
const OSSymbol *gIOPlatformPanicActionKey = panic_action;

static bool on_the_bus(void);

static size_t used, largest;
static UInt64 firmware_base, memory_size;
static IOTimerEventSource *timer;
static IOInterruptEventSource *interrupt;
static OSData *const property = new (std::nothrow) OSData;
static int kept; /* objects that were there before the machine */

uint8_t *model_allocate(size_t size)
{
    uint8_t *at = model.memory + used;

    if (!may() || size > largest || used + round_page(size) + page_size > MODEL_MEMORY)
        return NULL;
    /* Each has a page behind it that nobody may touch, and is used once. */
    __asan_poison_memory_region(at + size, round_page(size) + page_size - size);
    used += round_page(size) + page_size;
    return at;
}

/* Not while the device may still read it. */
void model_release(uint8_t *memory, size_t size)
{
    const uint64_t from = (uint64_t)MODEL_BUS + (uint64_t)(memory - model.memory);

    for (const struct model_resource &r : model.resources) {
        for (uint32_t i = 0; r.id != 0 && i < r.count; i++) {
            if (on_the_bus() && r.entries[i].bus >= from && r.entries[i].bus < from + size)
                CHECK(false, "the device still has this memory");
        }
    }
    __asan_poison_memory_region(memory, size);
}

static IOBufferMemoryDescriptor *buffer(size_t size, bool contiguous)
{
    IOBufferMemoryDescriptor *result = OSTypeAlloc(IOBufferMemoryDescriptor);

    if (result && !result->allocate(size, contiguous)) {
        result->release();
        return NULL;
    }
    return result;
}

bool IOBufferMemoryDescriptor::allocate(size_t bytes, bool one)
{
    size = bytes;
    contiguous = one;
    memory = model_allocate(bytes);
    return memory != NULL;
}

IOBufferMemoryDescriptor *IOBufferMemoryDescriptor::inTaskWithOptions(void *, IOOptionBits,
                                                                      size_t size, size_t)
{
    return buffer(size, false);
}

IOBufferMemoryDescriptor *IOBufferMemoryDescriptor::inTaskWithPhysicalMask(void *, IOOptionBits,
                                                                           size_t size,
                                                                           mach_vm_address_t)
{
    return buffer(size, true);
}

void IOBufferMemoryDescriptor::free()
{
    if (memory)
        model_release(memory, size);
    IOMemoryDescriptor::free();
}

IOPhysicalAddress IOBufferMemoryDescriptor::getPhysicalSegment(IOByteCount offset,
                                                               IOPhysicalLength *length,
                                                               IOOptionBits)
{
    const IOByteCount half = contiguous || size < 2 * page_size ? size : round_page(size / 2);

    if (offset >= size)
        return 0;
    if (length)
        *length = offset < half ? half - offset : size - offset;
    return (UInt64)MODEL_BUS + (UInt64)(memory - model.memory) + offset;
}

IOSubMemoryDescriptor *IOSubMemoryDescriptor::withSubRange(IOMemoryDescriptor *of, IOByteCount,
                                                           IOByteCount, IOOptionBits)
{
    IOSubMemoryDescriptor *result = OSTypeAlloc(IOSubMemoryDescriptor);

    if (result) {
        of->retain();
        result->parent = of;
    }
    return result;
}

void IOSubMemoryDescriptor::free()
{
    parent->release();
    IOMemoryDescriptor::free();
}

IORegistryEntry *IORegistryEntry::fromPath(const char *, const void *)
{
    return new (std::nothrow) IORegistryEntry;
}

OSData *IORegistryEntry::getProperty(const char *) const
{
    property->value = firmware_base;
    return property;
}

IOMemoryMap *IOPCIDevice::mapDeviceMemoryWithRegister(UInt8, IOOptionBits)
{
    return OSTypeAlloc(IOMemoryMap);
}

IOWorkLoop *IOWorkLoop::workLoop()
{
    return OSTypeAlloc(IOWorkLoop);
}

IOReturn IOWorkLoop::removeEventSource(IOEventSource *source)
{
    for (IOEventSource *&mine : sources) {
        if (mine == source) {
            mine = NULL;
            source->release();
        }
    }
    return kIOReturnSuccess;
}

void IOWorkLoop::free()
{
    for (IOEventSource *&mine : sources)
        OSSafeReleaseNULL(mine);
    OSObject::free();
}

IOCommandGate *IOCommandGate::commandGate(OSObject *owner)
{
    IOCommandGate *gate = OSTypeAlloc(IOCommandGate);

    if (gate)
        gate->owner = owner;
    return gate;
}

IOTimerEventSource *IOTimerEventSource::timerEventSource(OSObject *owner, Action action)
{
    timer = OSTypeAlloc(IOTimerEventSource);
    if (timer) {
        timer->owner = owner;
        timer->action = action;
    }
    return timer;
}

IOInterruptEventSource *IOInterruptEventSource::interruptEventSource(OSObject *owner, Action action,
                                                                     IOService *, int)
{
    interrupt = OSTypeAlloc(IOInterruptEventSource);
    if (interrupt) {
        interrupt->owner = owner;
        interrupt->action = action;
    }
    return interrupt;
}

void IOTimerEventSource::free()
{
    timer = NULL;
    IOEventSource::free();
}

void IOInterruptEventSource::free()
{
    interrupt = NULL;
    IOEventSource::free();
}

uint64_t mach_absolute_time(void)
{
    return model.now * 1000;
}

int sysctlbyname(const char *, void *old, size_t *, void *, size_t)
{
    *(UInt64 *)old = memory_size;
    return 0;
}

/* --- The device's registers are the model's --- */

/* The BAR: the driver reads what the model put there, and the model takes what the
 * driver wrote. Everything around it has to stay as it is. */
enum { REGISTERS = 16384, UNTOUCHED = 0xa5 };
uint8_t registers[REGISTERS];
size_t register_bytes;
IOMapper *IOMapper::gSystem;
static IOMapper *device_mapper;
static struct vgpu_host drivers[2]; /* the driver's own, and the one for a panic */
static int cores;

IOMapper *IOMapper::copyMapperForDevice(IOService *)
{
    if (device_mapper)
        device_mapper->retain();
    return device_mapper;
}

/* Three capabilities, one for each region (4.1.4). */
UInt32 IOPCIDevice::configRead32(UInt8 offset)
{
    static const uint8_t types[VGPU_REGIONS] = {1, 2, 4};
    const struct vgpu_layout layout = model_layout();
    const int region = (offset - 0x40) / 0x20, word = (offset - 0x40) % 0x20 / 4;

    if (offset == 4)
        return 0x100000;
    if (offset == 0x34)
        return 0x40;
    if (offset < 0x40 || region >= VGPU_REGIONS)
        return 0;
    switch (word) {
    case 0:
        return 9u | (region + 1 < VGPU_REGIONS ? 0x60u + 0x20u * (uint32_t)region : 0) << 8 |
               20u << 16 | (uint32_t)types[region] << 24;
    case 1:
        return layout.region[region].bar;
    case 2:
        return layout.region[region].offset;
    case 3:
        return layout.region[region].length;
    default:
        return layout.notify_multiplier;
    }
}

static uint8_t *register_at(int region, uint32_t offset)
{
    return registers + model_layout().region[region].offset + offset;
}

/* Only so many bytes at this place changed. */
static bool only_there(const uint8_t *at, uint32_t size)
{
    static const uint8_t around = UNTOUCHED;
    const uint8_t *from = at - registers < 8 ? registers : at - 8, *to = at + size + 8;

    for (const uint8_t *p = from; p < to && p < registers + REGISTERS; p++) {
        if ((p < at || p >= at + size) && *p != around)
            return false;
    }
    return true;
}

static uint32_t read_driver(void *context, int region, uint32_t offset, uint32_t size)
{
    const struct vgpu_host *driver = (const struct vgpu_host *)context;
    const struct vgpu_host host = model_host(&model);
    const uint32_t value = host.read(host.context, region, offset, size);
    uint8_t *at = register_at(region, offset);
    uint32_t seen;

    memcpy(at, &value, size);
    seen = driver->read(driver->context, region, offset, size);
    if (seen != value || !only_there(at, size))
        CHECK(false, "reads %x at %u of region %d", seen, offset, region);
    memset(at, UNTOUCHED, size);
    return seen;
}

static void write_driver(void *context, int region, uint32_t offset, uint32_t size, uint32_t value)
{
    const struct vgpu_host *driver = (const struct vgpu_host *)context;
    const struct vgpu_host host = model_host(&model);
    uint8_t *at = register_at(region, offset);
    uint32_t seen = 0;

    driver->write(driver->context, region, offset, size, value);
    memcpy(&seen, at, size);
    if (seen != value || !only_there(at, size))
        CHECK(false, "writes %x at %u of region %d", seen, offset, region);
    memset(at, UNTOUCHED, size);
    host.write(host.context, region, offset, size, seen);
}

static uint64_t time_driver(void *context)
{
    const struct vgpu_host *driver = (const struct vgpu_host *)context;

    model.now += 10;
    return driver->microseconds(driver->context);
}

static void pause_driver(void *context)
{
    const struct vgpu_host *driver = (const struct vgpu_host *)context;

    driver->pause(driver->context);
}

static void barrier_driver(void *context)
{
    const struct vgpu_host *driver = (const struct vgpu_host *)context;

    driver->barrier(driver->context);
}

extern "C" void model_take_core(struct vgpu *gpu, const struct vgpu_host *host,
                                struct vgpu_memory memory, const struct vgpu_layout *layout,
                                uint16_t vector)
{
    struct vgpu_host through = *host;

    drivers[cores % 2] = *host;
    through.context = &drivers[cores++ % 2];
    through.read = read_driver;
    through.write = write_driver;
    through.microseconds = time_driver;
    through.pause = pause_driver;
    through.barrier = barrier_driver;
    virtio_gpu_init(gpu, &through, memory, layout, vector);
}

/* --- One machine --- */

enum { WIDTH = 160, HEIGHT = 100, OTHER_WIDTH = 200, OTHER_HEIGHT = 96 };

static VirtIOGPUFramebuffer *display;
static IOPCIDevice *device;

static bool on_the_bus(void)
{
    return device->leads;
}

static IODisplayModeID mode_of(UInt32 width, UInt32 height)
{
    return (IODisplayModeID)(width << 15 | height);
}

static void prepare(void)
{
    model_init(&model);
    model.width = WIDTH;
    model.height = HEIGHT;
    used = 0;
    largest = MODEL_MEMORY;
    steps = answers = 0;
    failing = -1;
    eager = false;
    cores = 0;
    register_bytes = REGISTERS;
    memset(registers, UNTOUCHED, sizeof(registers));
    device_mapper = IOMapper::gSystem = NULL;
    memory_size = 16ull * OTHER_WIDTH * OTHER_HEIGHT * 4;
    timer = NULL;
    interrupt = NULL;
    kept = objects;
    device = new (std::nothrow) IOPCIDevice;
    device->bar = new (std::nothrow) IODeviceMemory;
    device->bar->base = 0x80000000;
    device->bar->size = 1 << 24;
    firmware_base = 0x80000000;
    memset(&platform, 0, sizeof(platform));
    platform.video.v_baseAddr = 0x80000000 | 1;
    display = NULL;
}

static bool start(void)
{
    display = new (std::nothrow) VirtIOGPUFramebuffer;
    if (display->init() && display->start(device))
        return true;
    display->release();
    display = NULL;
    return false;
}

/* The display goes, then the machine. What the console draws in stays. */
static void finish(const char *what, int step)
{
    if (display) {
        display->stop(device);
        display->release();
    }
    CHECK(!device->leads, "%s, step %d: the device is still on the bus", what, step);
    device->bar->release();
    device->release();
    if ((platform.video.v_baseAddr & 1) == 0) {
        CHECK(!__asan_region_is_poisoned((void *)platform.video.v_baseAddr,
                                         platform.video.v_rowBytes * platform.video.v_height),
              "%s, step %d: the console's memory is gone", what, step);
        kept += 4; /* that memory, the device's copy and the list of its pieces */
    }
    CHECK(objects == kept, "%s, step %d: %d objects are left", what, step, objects - kept);
    CHECK(!model.broken, "%s, step %d: the driver broke a rule: %s", what, step, model.broken);
    __asan_unpoison_memory_region(model.memory, MODEL_MEMORY);
    model_free(&model);
}

/* The device works, interrupts, and time goes by. */
static void live(int milliseconds)
{
    for (int i = 0; i < milliseconds; i++) {
        model_work(&model, 1);
        model.now += 1000;
        if (interrupt)
            interrupt->fire();
        if (timer && timer->due != 0 && timer->due <= mach_absolute_time())
            timer->fire();
    }
}

static void fill(uint32_t *pixels, size_t count, uint32_t color)
{
    for (size_t i = 0; i < count; i++)
        pixels[i] = color + (uint32_t)i;
}

static bool screen_has(uint32_t color, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        if (model.screen[i] != color + (uint32_t)i)
            return false;
    }
    return true;
}

static uint32_t *framebuffer(void)
{
    return (uint32_t *)platform.video.v_baseAddr;
}

IOReturn IOUserClient::sendAsyncResult64(OSAsyncReference64, IOReturn result, io_user_reference_t *,
                                         UInt32)
{
    answers++;
    answered = result;
    return kIOReturnSuccess;
}

/* Programs by what they were signed with. All of them are root. */
static char trusted, untrusted, denied, confused;
static OSBoolean yes, no;
OSBoolean *const kOSBooleanTrue = &yes, *const kOSBooleanFalse = &no;

OSObject *IOUserClient::copyClientEntitlement(task_t task, const char *key)
{
    OSObject *value = NULL;

    if (strcmp(key, kIOFBSwapEntitlement) != 0 || task == &untrusted)
        return NULL;
    if (task == &confused) /* something else than a Boolean */
        return new (std::nothrow) OSDictionary;
    value = task == &trusted ? kOSBooleanTrue : kOSBooleanFalse;
    value->retain();
    return value;
}

static IOReturn refused(task_t task)
{
    IOUserClient *client = NULL;
    const IOReturn result = display->newUserClient(task, NULL, kIOFBSwapConnectType, NULL, &client);

    if (client)
        client->stop(display);
    return result;
}

/* A program with a connection: all it does goes through the connection. */
static IOUserClient *connect(void)
{
    IOUserClient *client = NULL;

    return display->newUserClient(&trusted, NULL, kIOFBSwapConnectType, NULL, &client) ==
                   kIOReturnSuccess
               ? client
               : NULL;
}

static IOReturn call(IOUserClient *client, uint32_t selector, IOExternalMethodArguments *args)
{
    return static_cast<IOUserClient2022 *>(client)->externalMethod(
        selector, (IOExternalMethodArgumentsOpaque *)args);
}

static IOReturn get_info(IOUserClient *client, IOFBSwapInfo *info)
{
    IOExternalMethodArguments args = {};

    args.structureOutput = info;
    return call(client, kIOFBSwapGetInfo, &args);
}

static uint32_t *swap_pixels(IOUserClient *client, UInt32 which)
{
    IOMemoryDescriptor *memory = NULL;
    IOOptionBits options = 0;
    uint32_t *pixels = NULL;

    if (client->clientMemoryForType(which, &options, &memory) == kIOReturnSuccess) {
        pixels = (uint32_t *)static_cast<IOBufferMemoryDescriptor *>(memory)->getBytesNoCopy();
        memory->release();
    }
    return pixels;
}

static IOReturn send(IOUserClient *client, UInt32 which, UInt32 generation)
{
    const struct vgpu_rect all = {0, 0, WIDTH, HEIGHT};
    const uint64_t scalars[3] = {which, generation, 0};
    OSAsyncReference64 reference = {};
    IOExternalMethodArguments args = {};

    args.asyncWakePort = 1;
    args.asyncReference = reference;
    args.scalarInput = scalars;
    args.structureInput = &all;
    args.structureInputSize = sizeof(all);
    return call(client, kIOFBSwapPresent, &args);
}

static IOReturn present(IOUserClient *client, UInt32 which, UInt32 generation, uint32_t color)
{
    uint32_t *pixels = swap_pixels(client, which);

    if (!pixels)
        return kIOReturnNotReady;
    fill(pixels, WIDTH * HEIGHT, color);
    return send(client, which, generation);
}

static void changed(OSObject *, void *ref)
{
    ++*(int *)ref;
}

/* The family after a new mode: the console draws in the new memory. */
static void find_console(void)
{
    IOMemoryDescriptor *aperture = display->getApertureRange(kIOFBSystemAperture);
    IODisplayModeID mode = 0;

    (void)display->getCurrentDisplayMode(&mode, NULL);
    /* The console stays paused until the family has it. */
    if (!aperture)
        aperture = display->getApertureRange(kIOFBSystemAperture);
    platform.video.v_baseAddr =
        (unsigned long)(model.memory + (aperture->getPhysicalSegment(0, NULL, 0) - MODEL_BUS));
    platform.video.v_width = (unsigned)mode >> 15;
    platform.video.v_height = (unsigned)mode & 0x7fff;
    platform.video.v_rowBytes = platform.video.v_width * 4;
    aperture->release();
}

/* --- Everything a display goes through --- */

static void whole_life(void)
{
    IOFBSwapInfo info;
    IOUserClient *client;
    uintptr_t value;
    void *registration = NULL;
    int plugged = 0, before;

    for (uint32_t color = 0x180000; color >= 0x100000; color -= 0x10000) {
        fill(framebuffer(), WIDTH * HEIGHT, color);
        live(20);
    }
    live(40);
    CHECK(screen_has(0x100000, WIDTH * HEIGHT), "step %d: the framebuffer is shown", failing);
    (void)display->registerForInterruptType(kIOFBConnectInterruptType, changed, NULL, &plugged,
                                            &registration);
    if (display->setCursorImage(NULL) == kIOReturnSuccess)
        (void)display->setCursorState(3, 4, true);
    live(20);

    client = connect();
    if (client && get_info(client, &info) == kIOReturnSuccess) {
        before = answers;
        CHECK(present(client, 1, info.generation, 0x200000) == kIOReturnSuccess, "step %d",
              failing);
        /* Without interrupts the timer asks, and more than once for a frame. */
        live(60);
        CHECK(answers == before + 1 && answered == kIOReturnSuccess &&
                  screen_has(0x200000, WIDTH * HEIGHT),
              "step %d: the swapped buffer is shown", failing);
        CHECK(present(client, 2, info.generation, 0x300000) == kIOReturnSuccess, "step %d",
              failing);
    }
    /* Another display, while a frame is on its way. */
    model.width = OTHER_WIDTH;
    model.height = OTHER_HEIGHT;
    model.events = 1;
    live(50);
    CHECK(plugged != 0, "step %d: the family hears of the display", failing);
    (void)display->getAttributeForConnection(0, kConnectionChanged, &value);
    if (display->setDisplayMode(mode_of(OTHER_WIDTH, OTHER_HEIGHT), 0) == kIOReturnSuccess) {
        find_console();
        fill(framebuffer(), OTHER_WIDTH * OTHER_HEIGHT, 0x400000);
        live(50);
        CHECK(screen_has(0x400000, OTHER_WIDTH * OTHER_HEIGHT), "step %d: the new mode", failing);
    }
    else {
        CHECK(model.shown != 0, "step %d: the old picture stays", failing);
    }
    CHECK(display->setAttribute(kIOPowerStateAttribute, 0) == kIOReturnSuccess && model.shown == 0,
          "step %d: dark", failing);
    CHECK(display->setAttribute(kIOPowerStateAttribute, 2) == kIOReturnSuccess && model.shown != 0,
          "step %d: and back", failing);
    if (client) {
        client->stop(display);
        client->release();
    }
    if (registration)
        (void)display->unregisterInterrupt(registration);
}

/* Each allocation and each start that can fail does so once. */
static void check_every_failure(void)
{
    int last = 0, started = 0;

    for (int step = -1; step < last; step++) {
        prepare();
        failing = step;
        if (start()) {
            started++;
            whole_life();
        }
        if (step == -1) {
            CHECK(started == 1, "it starts when nothing fails");
            last = steps;
        }
        finish("a failure", step);
    }
    CHECK(last > 40 && started > 20 && started < last, "%d steps, %d started", last, started);
}

/* A device that interrupts before anybody asked it for anything. */
static void check_eager(void)
{
    prepare();
    eager = true;
    CHECK(start(), "it starts");
    finish("eager", 0);
}

/* The PCI family moved the device's memory: the console was told. */
static void check_console(void)
{
    for (int i = 0; i < 4; i++) {
        prepare();
        if (i & 1)
            firmware_base = 0x70000000;
        if (i & 2)
            platform.video.v_baseAddr = 0x70000000 | 1;
        CHECK(start() && display->isConsoleDevice() == (i != 3), "case %d", i);
        finish("the console", i);
    }
}

/* A framebuffer nobody draws in costs next to nothing, and what somebody draws after a
 * pause is there soon. */
static void check_still(void)
{
    const uint32_t last = WIDTH * HEIGHT - 1, places[] = {0, last, last / 2};
    uint32_t flushes;
    int ticks = 0;

    prepare();
    CHECK(start(), "it starts");
    fill(framebuffer(), WIDTH * HEIGHT, 0x100000);
    live(1000);
    flushes = model.flushes;
    for (int i = 0; i < 1000; i++) {
        const UInt64 due = timer->due;

        live(1);
        ticks += timer->due != due;
    }
    CHECK(model.flushes == flushes, "%u pictures of the same", model.flushes - flushes);
    CHECK(ticks <= 11, "the timer runs %d times in a second", ticks);
    for (uint32_t at : places) {
        flushes = model.flushes;
        framebuffer()[at] = 0xabcdef;
        live(120);
        CHECK(model.screen[at] == 0xabcdef, "pixel %u is there", at);
        CHECK(model.flushes == flushes + 1, "%u pictures of it", model.flushes - flushes);
        live(1000);
    }
    /* One that is drawn and taken back, whatever the device reads in between. */
    for (int wait = 0; wait < 40; wait++) {
        framebuffer()[last] = 0x111111;
        live(wait);
        framebuffer()[last] = 0xabcdef;
        live(120);
        CHECK(model.screen[last] == 0xabcdef, "after %d ms: %x", wait, model.screen[last]);
    }
    /* A picture that was refused is sent again, though nobody draws. */
    for (int after = 0; after < 2; after++) {
        live(1000);
        model.refuse_after = (int)model.commands + after;
        framebuffer()[7] = 0x222222u + (uint32_t)after;
        live(150);
        CHECK(model.screen[7] == 0x222222u + (uint32_t)after, "command %d was refused", after);
    }
    finish("still", 0);
}

/* The machine stands still for a minute while a frame is on its way, or none is. */
static void check_machine_stopped(void)
{
    const uint32_t last = WIDTH * HEIGHT - 1;
    uint32_t resets, in_flight = 0;

    prepare();
    CHECK(start(), "it starts");
    live(1000);
    resets = model.resets;
    for (uint32_t wait = 0; wait < 40; wait++) {
        const uint32_t flushes = model.flushes;

        framebuffer()[last] = wait + 1;
        model.paused = true;
        for (uint32_t i = 0; i < wait * 4; i++) {
            model.now += 1000;
            if (timer->due != 0 && timer->due <= mach_absolute_time())
                timer->fire();
        }
        in_flight += model.queue[0].rung;
        model.now += 60000000;
        timer->fire();
        model.paused = false;
        live(150);
        CHECK(model.screen[last] == wait + 1 && model.flushes > flushes, "after %u ms", wait * 4);
    }
    CHECK(model.resets == resets, "%u resets", model.resets - resets);
    CHECK(in_flight > 5, "%u frames were on their way", in_flight);
    finish("a machine that stood still", 0);
}

/* A picture that ends inside what is compared at once, and a program that draws in the
 * rest of the last page. */
static void check_odd_size(void)
{
    const uint32_t width = 161, height = 99, last = width * height - 1;
    uint32_t flushes;

    prepare();
    model.width = width;
    model.height = height;
    CHECK(start() && platform.video.v_width == width && platform.video.v_height == height,
          "it starts");
    fill(framebuffer(), width * height, 0x100000);
    live(1000);
    CHECK(screen_has(0x100000, width * height), "the picture");
    framebuffer()[last] = 0xabcdef;
    live(120);
    CHECK(model.screen[last] == 0xabcdef, "the last pixel");
    framebuffer()[last + 1] = 0xabcdef;
    live(1000);
    flushes = model.flushes;
    live(1000);
    CHECK(model.flushes == flushes, "what is no pixel is not sent for ever");
    finish("an odd size", 0);
}

/* The device takes the new buffer and refuses the rest of the frame. */
static void check_refused(void)
{
    IOFBSwapInfo info;
    IOUserClient *client;

    for (int after = 0; after < 3; after++) {
        prepare();
        CHECK(start(), "it starts");
        fill(framebuffer(), WIDTH * HEIGHT, 0x100000);
        live(40);
        client = connect();
        CHECK(client && get_info(client, &info) == kIOReturnSuccess, "a client");
        CHECK(present(client, 0, info.generation, 0x200000) == kIOReturnSuccess, "a frame");
        live(20);
        CHECK(screen_has(0x200000, WIDTH * HEIGHT), "is shown");
        model.refuse_after = (int)model.commands + after;
        CHECK(present(client, 1, info.generation, 0x300000) == kIOReturnSuccess, "another");
        for (int i = 0; i < 50 && answers < 2; i++)
            live(1);
        CHECK(answers == 2 && answered == kIOReturnIOError, "is refused");
        CHECK(screen_has(0x200000, WIDTH * HEIGHT), "command %d: the picture of before is there",
              after);
        CHECK(present(client, 1, info.generation, 0x400000) == kIOReturnSuccess, "the next one");
        live(20);
        CHECK(screen_has(0x400000, WIDTH * HEIGHT), "is shown");
        client->stop(display);
        client->release();
        live(40);
        CHECK(screen_has(0x100000, WIDTH * HEIGHT), "and the framebuffer after the client");
        finish("refused", after);
    }
}

/* A call of the client that comes after its end, and another client. */
static void check_late_client(void)
{
    IOFBSwapInfo info;
    IOUserClient *client, *next;
    int before;

    prepare();
    CHECK(start(), "it starts");
    fill(framebuffer(), WIDTH * HEIGHT, 0x100000);
    before = objects;
    CHECK(refused(&untrusted) == kIOReturnNotPrivileged, "root without the entitlement");
    CHECK(refused(&denied) == kIOReturnNotPrivileged, "one that is false");
    CHECK(refused(&confused) == kIOReturnNotPrivileged, "one that is no Boolean");
    CHECK(objects == before, "nothing is left of those that were refused");
    client = connect();
    CHECK(client && get_info(client, &info) == kIOReturnSuccess &&
              present(client, 1, info.generation, 0x200000) == kIOReturnSuccess,
          "a client");
    live(20);
    CHECK(!connect(), "and no other beside it");
    client->stop(display);
    CHECK(screen_has(0x100000, WIDTH * HEIGHT), "what was drawn meanwhile is there at once");
    CHECK(get_info(client, &info) == kIOReturnNotOpen && !swap_pixels(client, 1) &&
              send(client, 1, info.generation) == kIOReturnNotOpen,
          "a client that is gone gets nothing");
    live(40);
    CHECK(screen_has(0x100000, WIDTH * HEIGHT), "the console is back");
    next = connect();
    CHECK(next && get_info(next, &info) == kIOReturnSuccess, "another client");
    CHECK(get_info(client, &info) == kIOReturnNotOpen && !swap_pixels(client, 1) &&
              send(client, 1, info.generation) == kIOReturnNotOpen,
          "whose buffers the first one does not get");
    CHECK(present(next, 1, info.generation, 0x300000) == kIOReturnSuccess, "it draws");
    client->stop(display);
    live(40);
    CHECK(screen_has(0x300000, WIDTH * HEIGHT), "and is not in the way of another end");
    client->release();
    next->stop(display);
    next->release();
    finish("a late client", 0);
}

/* The device answers with nonsense, then behaves. */
static void behave(struct model *now)
{
    if ((int)now->commands > now->lie_after)
        now->lie = HONEST;
}

/* A client's picture stands still, and only the pointer needs the timer. */
static void check_late_pointer(void)
{
    IOFBSwapInfo info;
    IOUserClient *client;
    uint32_t resets;

    prepare();
    CHECK(start(), "it starts");
    client = connect();
    CHECK(client && get_info(client, &info) == kIOReturnSuccess &&
              present(client, 1, info.generation, 0x200000) == kIOReturnSuccess &&
              display->setCursorImage(NULL) == kIOReturnSuccess &&
              display->setCursorState(1, 1, true) == kIOReturnSuccess,
          "a client and a pointer");
    live(100);
    CHECK(timer->due == 0, "nothing is left to do");
    for (int i = 0; i < 10; i++)
        CHECK(display->setCursorState(i, i, true) == kIOReturnSuccess, "moves");
    model_work(&model, 16);
    model.lie = WRONG_FENCE;
    model.lie_after = (int)model.commands;
    model.watch = behave;
    resets = model.resets;
    model.now += 20000;
    timer->fire();
    model.watch = NULL;
    CHECK(model.resets == resets + 1, "a device that failed is started again at once");
    live(100);
    CHECK(model.cursor != 0 && model.cursor_x == 9 && model.cursor_y == 9, "the pointer is there");
    CHECK(screen_has(0x200000, WIDTH * HEIGHT), "and the client's picture");
    client->stop(display);
    client->release();
    finish("a late pointer", 0);
}

/* The display goes to another output of the device, and the pointer with it. */
static void check_other_output(void)
{
    prepare();
    model.scanouts = 2;
    CHECK(start(), "it starts");
    fill(framebuffer(), WIDTH * HEIGHT, 0x100000);
    CHECK(display->setCursorImage(NULL) == kIOReturnSuccess &&
              display->setCursorState(3, 4, true) == kIOReturnSuccess,
          "a pointer");
    live(60);
    CHECK(model.cursor != 0 && model.cursor_scanout == 0 && model.shown_scanout == 0, "is there");
    model.enabled = 2;
    model.events = 1;
    live(100);
    CHECK(screen_has(0x100000, WIDTH * HEIGHT) && model.shown_scanout == 1, "the picture");
    CHECK(model.cursor != 0 && model.cursor_scanout == 1 && model.cursor_x == 3, "the pointer");
    finish("another output", 0);
}

/* A reset takes the device's word that its display changed. */
static void check_changed_in_reset(void)
{
    void *registration = NULL;
    int plugged = 0;

    prepare();
    CHECK(start(), "it starts");
    (void)display->registerForInterruptType(kIOFBConnectInterruptType, changed, NULL, &plugged,
                                            &registration);
    live(40);
    model.width = OTHER_WIDTH;
    model.height = OTHER_HEIGHT;
    model.lie = WRONG_FENCE;
    model.lie_after = (int)model.commands;
    model.watch = behave;
    framebuffer()[0] = 0x123456;
    live(100);
    model.watch = NULL;
    CHECK(model.resets == 2 && plugged == 1, "%u resets, the family hears %d times", model.resets,
          plugged);
    CHECK(display->getAttributeForConnection(0, kConnectionChanged, NULL) == kIOReturnSuccess &&
              display->setDisplayMode(mode_of(OTHER_WIDTH, OTHER_HEIGHT), 0) == kIOReturnSuccess,
          "and has the new mode");
    find_console();
    (void)display->unregisterInterrupt(registration);
    finish("a change in a reset", 0);
}

/* The device does what it is told, and answers one command with nonsense. */
static void check_every_lie(void)
{
    int started = 0;

    for (int after = 0; after < 24; after++) {
        prepare();
        model.lie = WRONG_TYPE;
        model.lie_after = after;
        model.watch = behave;
        if (start()) {
            started++;
            whole_life();
        }
        model.watch = NULL;
        finish("a lie", after);
    }
    CHECK(started > 12, "%d started", started);
}

/* The BAR is shorter than the device says. */
static void check_registers(void)
{
    static const size_t sizes[] = {REGISTERS, REGISTERS - 1, 8192, 0};

    for (int i = 0; i < 4; i++) {
        prepare();
        register_bytes = sizes[i];
        CHECK(start() == (i == 0), "a BAR of %zu bytes", sizes[i]);
        finish("a short BAR", i);
    }
}

/* Behind an IOMMU a device that keeps to it cannot use physical addresses. */
static void check_mapper(void)
{
    for (int i = 0; i < 6; i++) {
        prepare();
        kept++;
        IOMapper *mapper = new (std::nothrow) IOMapper;

        if (i & 1)
            model.features |= 1ull << 33;
        if (i / 2 == 1)
            device_mapper = mapper;
        if (i / 2 == 2)
            IOMapper::gSystem = mapper;
        CHECK(start() == (i != 3 && i != 5), "case %d", i);
        finish("an IOMMU", i);
        mapper->release();
    }
}

/* A display that changes all the time, and a device that answers slowly. */
static uintptr_t deepest;

static void depth(struct model *)
{
    const uintptr_t here = (uintptr_t)__builtin_frame_address(0);

    if (here < deepest)
        deepest = here;
}

static void check_restless(void)
{
    const uintptr_t here = (uintptr_t)__builtin_frame_address(0);

    prepare();
    CHECK(start(), "it starts");
    live(40);
    deepest = here;
    model.watch = depth;
    model.restless = true;
    model.lazy = 200;
    live(1500);
    CHECK(here - deepest < 16384, "%zu bytes of stack", (size_t)(here - deepest));
    model.lazy = 0;
    model.restless = false;
    live(100);
    finish("restless", 0);
}

/* A display that wants more than there is. */
static void check_large(void)
{
    IODisplayModeID modes[FRAMEBUFFER_MODES], mode = 0;
    IOIndex depth_index;

    for (int plenty = 0; plenty < 2; plenty++) {
        prepare();
        model.width = model.height = 16384;
        memory_size = plenty ? 1ull << 40 : 1ull << 24;
        largest = 640 * 480 * 4;
        CHECK(start(), "it starts");
        if (display) {
            CHECK(display->getDisplayModeCount() == 1 &&
                      display->getDisplayModes(modes) == kIOReturnSuccess &&
                      modes[0] == mode_of(640, 480),
                  "with what can be had");
            CHECK(display->getStartupDisplayMode(&mode, &depth_index) == kIOReturnSuccess &&
                      mode == modes[0],
                  "and no other");
        }
        finish("large", plenty);
    }
}

/* A panic after every command of a new mode, as the kernel does it: nothing runs
 * any more, the text goes where the console says, and then it is on the screen. */
static int commands_left;

static void panic_now(struct model *)
{
    int status = 0;

    if (commands_left-- != 0)
        return;
    fflush(stdout);
    if (fork() == 0) {
        model.watch = NULL;
        (void)display->callPlatformFunction(gIOPlatformPanicActionKey, false, NULL,
                                            (void *)kPEPanicBegin, NULL, NULL);
        fill(framebuffer(), platform.video.v_width * platform.video.v_height, 0x900000);
        (void)display->callPlatformFunction(gIOPlatformPanicActionKey, false, NULL,
                                            (void *)kPEPanicEnd, NULL, NULL);
        _exit(!screen_has(0x900000, platform.video.v_width * platform.video.v_height) ||
              model.broken);
    }
    wait(&status);
    CHECK(status == 0, "the text is not on the screen");
}

static void check_panic(void)
{
    int panics = 0;

    for (int after = 0; after < 40; after++) {
        prepare();
        CHECK(start(), "it starts");
        live(40);
        model.width = OTHER_WIDTH;
        model.height = OTHER_HEIGHT;
        model.events = 1;
        live(40);
        commands_left = after;
        model.watch = panic_now;
        CHECK(display->setDisplayMode(mode_of(OTHER_WIDTH, OTHER_HEIGHT), 0) == kIOReturnSuccess,
              "another mode");
        /* The family has its lock and has not told the console yet. */
        live(20);
        find_console();
        fill(framebuffer(), OTHER_WIDTH * OTHER_HEIGHT, 0x200000);
        live(40);
        panics += commands_left < 0;
        model.watch = NULL;
        finish("a panic", after);
    }
    CHECK(panics >= 8, "%d panics", panics);
}

int main(void)
{
    prepare();
    CHECK(start(), "it starts");
    finish("nothing", 0);
    check_every_failure();
    check_eager();
    check_console();
    check_still();
    check_machine_stopped();
    check_odd_size();
    check_refused();
    check_late_client();
    check_late_pointer();
    check_other_output();
    check_changed_in_reset();
    check_every_lie();
    check_registers();
    check_mapper();
    check_restless();
    check_large();
    check_panic();
    printf("virtio_gpu_driver: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
