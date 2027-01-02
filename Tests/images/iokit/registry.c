// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Finding entries, walking between them and reading their properties.

#include "test.h"

#include <IOKit/IOCFSerialize.h>
#include <IOKit/IOKitLibPrivate.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The library's own switch: with 0 it asks the kernel for XML.
extern CFOptionFlags gIOKitLibSerializeOptions;

static uint64_t id_of(io_registry_entry_t entry)
{
    uint64_t identity = 0;

    CHECK_IS(IORegistryEntryGetRegistryEntryID(entry, &identity), KERN_SUCCESS);
    return identity;
}

// Takes the dictionary, as the library does, and says if it finds the test driver alone.
static bool finds_device(CFDictionaryRef matching)
{
    io_iterator_t found = IO_OBJECT_NULL;
    io_service_t first, second;
    bool good;

    if (matching == NULL ||
        IOServiceGetMatchingServices(kIOMainPortDefault, matching, &found) != KERN_SUCCESS)
        return false;
    first = IOIteratorNext(found);
    second = IOIteratorNext(found);
    good =
        first != IO_OBJECT_NULL && IOObjectIsEqualTo(first, device()) && second == IO_OBJECT_NULL;
    if (first != IO_OBJECT_NULL)
        IOObjectRelease(first);
    if (second != IO_OBJECT_NULL)
        IOObjectRelease(second);
    IOObjectRelease(found);
    return good;
}

static void find(void)
{
    CFMutableDictionaryRef matching, inner;
    io_service_t none;
    boolean_t match = 2;

    CHECK(finds_device(IOServiceMatching(kTestDeviceClass)));
    CHECK(finds_device(IOServiceNameMatching("test-device")));
    CHECK(finds_device(IORegistryEntryIDMatching(id_of(device()))));
    matching = IOServiceMatching("IOService"); // a parent class, and a property
    CFDictionarySetValue(matching, CFSTR(kIOPropertyExistsMatchKey), CFSTR(kTestClientsKey));
    CHECK(finds_device(matching));
    matching = IOServiceMatching(kTestDeviceClass);
    inner = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                      &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(inner, CFSTR(kTestClientsKey), CFSTR("not this"));
    CFDictionarySetValue(matching, CFSTR(kIOPropertyMatchKey), inner);
    CHECK(!finds_device(matching));
    CFRelease(inner);

    none = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("NoSuchClass"));
    CHECK_IS(none, IO_OBJECT_NULL);
    none = IOServiceGetMatchingService(kIOMainPortDefault, NULL);
    CHECK_IS(none, IO_OBJECT_NULL);
    none = IOServiceGetMatchingService(kIOMainPortDefault,
                                       IOBSDNameMatching(kIOMainPortDefault, 0, "nodisk9"));
    CHECK_IS(none, IO_OBJECT_NULL);

    matching = IOServiceMatching("IOService");
    CHECK_IS(IOServiceMatchPropertyTable(device(), matching, &match), KERN_SUCCESS);
    CHECK_IS(match, 1);
    CFRelease(matching);
    matching = IOServiceMatching(kTestChildClass);
    CHECK_IS(IOServiceMatchPropertyTable(device(), matching, &match), KERN_SUCCESS);
    CHECK_IS(match, 0);
    CFRelease(matching);
}

static bool same_text(CFStringRef text, const char *wanted)
{
    CFStringRef other = CFStringCreateWithCString(NULL, wanted, kCFStringEncodingUTF8);
    bool same = text != NULL && CFEqual(text, other);

    CFRelease(other);
    if (text != NULL)
        CFRelease(text);
    return same;
}

static void objects(void)
{
    io_name_t name;
    uint32_t user;

    CHECK_IS(IOObjectGetClass(device(), name), KERN_SUCCESS);
    CHECK(strcmp(name, kTestDeviceClass) == 0);
    CHECK(same_text(IOObjectCopyClass(device()), kTestDeviceClass));
    CHECK(same_text(IOObjectCopySuperclassForClass(CFSTR(kTestDeviceClass)), "IOService"));
    CHECK(same_text(IOObjectCopySuperclassForClass(CFSTR("IOService")), "IORegistryEntry"));
    CHECK(IOObjectCopySuperclassForClass(CFSTR("NoSuchClass")) == NULL);
    CHECK(same_text(IOObjectCopyBundleIdentifierForClass(CFSTR(kTestDeviceClass)),
                    "org.graphyx.driver.iokit-test"));
    CHECK(IOObjectConformsTo(device(), "IOService"));
    CHECK(IOObjectConformsTo(device(), "OSObject"));
    CHECK(!IOObjectConformsTo(device(), "IOUserClient"));
    CHECK(IOObjectGetKernelRetainCount(device()) > 0);
    user = IOObjectGetUserRetainCount(device());
    CHECK(user > 0);
    CHECK_IS(IOObjectRetain(device()), KERN_SUCCESS);
    CHECK_IS(IOObjectGetUserRetainCount(device()), user + 1);
    CHECK_IS(IOObjectRelease(device()), KERN_SUCCESS);
    CHECK_IS(IOObjectGetUserRetainCount(device()), user);
    CHECK_IS(IOObjectRelease(IO_OBJECT_NULL), KERN_SUCCESS);
}

// An entry and the path of it in a plane name each other.
static void path_and_back(io_registry_entry_t entry, const char *plane)
{
    io_registry_entry_t again = IO_OBJECT_NULL;
    io_string_t path;
    CFStringRef text;

    CHECK(IORegistryEntryInPlane(entry, plane));
    CHECK_IS(IORegistryEntryGetPath(entry, plane, path), KERN_SUCCESS);
    CHECK(strncmp(path, plane, strlen(plane)) == 0);
    again = IORegistryEntryFromPath(kIOMainPortDefault, path);
    CHECK(again != IO_OBJECT_NULL && IOObjectIsEqualTo(again, entry));
    if (again != IO_OBJECT_NULL)
        IOObjectRelease(again);
    text = IORegistryEntryCopyPath(entry, plane);
    CHECK(text != NULL);
    if (text == NULL)
        return;
    again = IORegistryEntryCopyFromPath(kIOMainPortDefault, text);
    CHECK(again != IO_OBJECT_NULL && IOObjectIsEqualTo(again, entry));
    if (again != IO_OBJECT_NULL)
        IOObjectRelease(again);
    CHECK(same_text(text, path));
}

static void walk(void)
{
    io_registry_entry_t root = IORegistryGetRootEntry(kIOMainPortDefault);
    io_registry_entry_t parent = IO_OBJECT_NULL, entry, tree;
    io_iterator_t iterator = IO_OBJECT_NULL;
    bool above = false;
    io_name_t name;
    int down = 0, again = 0, up = 0;

    CHECK(root != IO_OBJECT_NULL);
    CHECK_IS(IORegistryEntryGetName(root, name), KERN_SUCCESS);
    CHECK(strcmp(name, "Root") == 0);
    CHECK_IS(IORegistryEntryGetName(device(), name), KERN_SUCCESS);
    CHECK(strcmp(name, "test-device") == 0);
    CHECK_IS(IORegistryEntryGetNameInPlane(device(), kIOServicePlane, name), KERN_SUCCESS);
    CHECK(strcmp(name, "test-device") == 0);
    CHECK(!IORegistryEntryInPlane(device(), kIODeviceTreePlane));
    path_and_back(device(), kIOServicePlane);
    CHECK_IS(IORegistryEntryFromPath(kIOMainPortDefault, kIOServicePlane ":/no-such-entry"),
             IO_OBJECT_NULL);
    tree = IORegistryEntryFromPath(kIOMainPortDefault, kIODeviceTreePlane ":/chosen");
    CHECK(tree != IO_OBJECT_NULL);
    if (tree != IO_OBJECT_NULL) {
        path_and_back(tree, kIODeviceTreePlane);
        IOObjectRelease(tree);
    }

    CHECK_IS(IORegistryEntryGetParentEntry(device(), kIOServicePlane, &parent), KERN_SUCCESS);
    CHECK(IOObjectConformsTo(parent, "IOResources"));
    CHECK_IS(IORegistryEntryGetChildIterator(parent, kIOServicePlane, &iterator), KERN_SUCCESS);
    while ((entry = IOIteratorNext(iterator)) != IO_OBJECT_NULL) {
        above = above || IOObjectIsEqualTo(entry, device());
        IOObjectRelease(entry);
    }
    CHECK(above);
    IOObjectRelease(iterator);
    IOObjectRelease(parent);

    // All of the plane, from above, twice; then up from the driver to the root.
    CHECK_IS(IORegistryCreateIterator(kIOMainPortDefault, kIOServicePlane,
                                      kIORegistryIterateRecursively, &iterator),
             KERN_SUCCESS);
    above = false;
    for (; (entry = IOIteratorNext(iterator)) != IO_OBJECT_NULL; down++) {
        above = above || IOObjectIsEqualTo(entry, device());
        IOObjectRelease(entry);
    }
    CHECK(above && down > 10);
    printf("iokit: %d entries in the service plane\n", down);
    IOIteratorReset(iterator);
    CHECK(IOIteratorIsValid(iterator));
    for (; (entry = IOIteratorNext(iterator)) != IO_OBJECT_NULL; again++)
        IOObjectRelease(entry);
    CHECK_IS(again, down);
    IOObjectRelease(iterator);
    CHECK_IS(IORegistryEntryCreateIterator(
                 device(), kIOServicePlane,
                 kIORegistryIterateRecursively | kIORegistryIterateParents, &iterator),
             KERN_SUCCESS);
    above = false;
    for (; (entry = IOIteratorNext(iterator)) != IO_OBJECT_NULL; up++) {
        above = above || IOObjectIsEqualTo(entry, root);
        IOObjectRelease(entry);
    }
    CHECK(above && up >= 2);
    IOObjectRelease(iterator);

    // By hand: into the children of an entry and out again.
    CHECK_IS(IORegistryCreateIterator(kIOMainPortDefault, kIOServicePlane, 0, &iterator),
             KERN_SUCCESS);
    entry = IOIteratorNext(iterator);
    CHECK(entry != IO_OBJECT_NULL);
    IOObjectRelease(entry);
    CHECK_IS(IORegistryIteratorEnterEntry(iterator), KERN_SUCCESS);
    entry = IOIteratorNext(iterator);
    CHECK(entry != IO_OBJECT_NULL);
    IOObjectRelease(entry);
    CHECK_IS(IORegistryIteratorExitEntry(iterator), KERN_SUCCESS);
    CHECK(IORegistryIteratorExitEntry(iterator) != KERN_SUCCESS);
    IOObjectRelease(iterator);
    IOObjectRelease(root);
}

static CFTypeRef item(CFDictionaryRef all, CFStringRef key, CFTypeID type)
{
    CFTypeRef value = CFDictionaryGetValue(all, key);

    CHECK(value != NULL && CFGetTypeID(value) == type);
    return value != NULL && CFGetTypeID(value) == type ? value : NULL;
}

static int64_t number_in(CFDictionaryRef all, CFStringRef key)
{
    CFNumberRef number = item(all, key, CFNumberGetTypeID());
    int64_t value = 0;

    if (number != NULL)
        CHECK(CFNumberGetValue(number, kCFNumberSInt64Type, &value));
    return value;
}

// What TestDevice::publishProperties() made (Tests/kexts/iokit/TestDevice.cpp).
static void types(void)
{
    static const uint8_t bytes[] = {0x00, 0x01, 0x7f, 0x80, 0xff};
    CFDictionaryRef all =
        IORegistryEntryCreateCFProperty(device(), CFSTR("Test"), kCFAllocatorDefault, 0);
    CFDictionaryRef inner;
    CFArrayRef array;
    CFDataRef data;
    CFSetRef set;

    CHECK(all != NULL && CFGetTypeID(all) == CFDictionaryGetTypeID());
    if (all == NULL)
        return;
    CHECK_IS(CFDictionaryGetCount(all), 18);
    CHECK(CFDictionaryGetValue(all, CFSTR("True")) == kCFBooleanTrue);
    CHECK(CFDictionaryGetValue(all, CFSTR("False")) == kCFBooleanFalse);
    CHECK(CFEqual(item(all, CFSTR("EmptyString"), CFStringGetTypeID()), CFSTR("")));
    CHECK(CFEqual(item(all, CFSTR("Symbol"), CFStringGetTypeID()), CFSTR("a symbol")));
    CHECK(CFEqual(item(all, CFSTR("Markup"), CFStringGetTypeID()),
                  CFSTR("<a href=\"b\">&amp;</a> & 'c'")));
    CHECK(same_text(CFRetain(item(all, CFSTR("Unicode"), CFStringGetTypeID())),
                    "\xc3\xa9\xe2\x82\xac\xf0\x9f\x8e\xb9"));
    CHECK_IS(number_in(all, CFSTR("Number8")), 0x80);
    CHECK_IS(number_in(all, CFSTR("Number16")), 0x8000);
    // The library makes a signed number of 32 bits of what has 32 bits or less.
    CHECK_IS(number_in(all, CFSTR("Number32")), (int32_t)0x80000000);
    CHECK_IS(number_in(all, CFSTR("Number64")), 0x8000000000000001);
    data = item(all, CFSTR("Data"), CFDataGetTypeID());
    CHECK(data != NULL && CFDataGetLength(data) == sizeof(bytes) &&
          memcmp(CFDataGetBytePtr(data), bytes, sizeof(bytes)) == 0);
    data = item(all, CFSTR("EmptyData"), CFDataGetTypeID());
    CHECK(data != NULL && CFDataGetLength(data) == 0);
    data = item(all, CFSTR("Big"), CFDataGetTypeID());
    CHECK(data != NULL && CFDataGetLength(data) == kTestBigDataSize);
    if (data != NULL) {
        CFIndex wrong = 0;
        for (CFIndex i = 0; i < CFDataGetLength(data); i++)
            wrong += CFDataGetBytePtr(data)[i] != (uint8_t)(i * 7);
        CHECK_IS(wrong, 0);
    }
    array = item(all, CFSTR("EmptyArray"), CFArrayGetTypeID());
    CHECK(array != NULL && CFArrayGetCount(array) == 0);
    inner = item(all, CFSTR("EmptyDictionary"), CFDictionaryGetTypeID());
    CHECK(inner != NULL && CFDictionaryGetCount(inner) == 0);
    set = item(all, CFSTR("Set"), CFSetGetTypeID());
    CHECK(set != NULL && CFSetGetCount(set) == 1 && CFSetContainsValue(set, CFSTR("shared")));
    array = item(all, CFSTR("Array"), CFArrayGetTypeID());
    CHECK(array != NULL && CFArrayGetCount(array) == 3 &&
          CFEqual(CFArrayGetValueAtIndex(array, 1), CFSTR("shared")) &&
          CFArrayGetValueAtIndex(array, 2) == kCFBooleanTrue);
    inner = item(all, CFSTR("Inner"), CFDictionaryGetTypeID());
    CHECK(inner != NULL && array != NULL &&
          CFEqual(CFDictionaryGetValue(inner, CFSTR("Array")), array));
    CFRelease(all);
}

static void read_and_write(void)
{
    CFMutableDictionaryRef all = NULL, written;
    io_struct_inband_t bytes;
    uint32_t size = sizeof(bytes);
    const int32_t number = -7;
    io_registry_entry_t root;
    CFNumberRef seven = CFNumberCreate(NULL, kCFNumberSInt32Type, &number);
    CFTypeRef value;

    CHECK(IORegistryEntryCreateCFProperty(device(), CFSTR("nothing"), NULL, 0) == NULL);
    CHECK_IS(IORegistryEntryGetProperty(device(), kIOClassKey, bytes, &size), KERN_SUCCESS);
    CHECK(size == sizeof(kTestDeviceClass) && memcmp(bytes, kTestDeviceClass, size) == 0);
    size = 4; // too small for it
    CHECK_IS(IORegistryEntryGetProperty(device(), kIOClassKey, bytes, &size), kIOReturnIPCError);

    // A parent's property, found only by a search.
    CHECK(IORegistryEntryCreateCFProperty(device(), CFSTR(kIOPlatformUUIDKey), NULL, 0) == NULL);
    CHECK(IORegistryEntrySearchCFProperty(device(), kIOServicePlane, CFSTR("IOMatchCategory"), NULL,
                                          kIORegistryIterateRecursively |
                                              kIORegistryIterateParents) != NULL);
    root = IORegistryGetRootEntry(kIOMainPortDefault);
    value = IORegistryEntrySearchCFProperty(root, kIOServicePlane, CFSTR(kTestClientsKey), NULL,
                                            kIORegistryIterateRecursively);
    CHECK(value != NULL && CFGetTypeID(value) == CFNumberGetTypeID());
    if (value != NULL)
        CFRelease(value);
    IOObjectRelease(root);

    written = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                        &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(written, CFSTR("Text"), CFSTR("<\u20ac&>"));
    CFDictionarySetValue(written, CFSTR("Number"), seven);
    CFDictionarySetValue(written, CFSTR("Yes"), kCFBooleanTrue);
    CHECK_IS(IORegistryEntrySetCFProperties(device(), written), KERN_SUCCESS);
    value = IORegistryEntryCreateCFProperty(device(), CFSTR(kTestWrittenKey), NULL, 0);
    CHECK(value != NULL && CFEqual(value, written));
    if (value != NULL)
        CFRelease(value);
    CHECK_IS(IORegistryEntrySetCFProperty(device(), CFSTR("One"), CFSTR("thing")), KERN_SUCCESS);
    CHECK_IS(IORegistryEntrySetCFProperties(device(), CFSTR("no dictionary")),
             kIOReturnBadArgument);
    CHECK_IS(IORegistryEntryCreateCFProperties(device(), &all, NULL, 0), KERN_SUCCESS);
    CHECK(all != NULL && CFDictionaryContainsKey(all, CFSTR("Test")));
    if (all != NULL) {
        value = CFDictionaryGetValue(all, CFSTR(kTestWrittenKey));
        CHECK(value != NULL && CFGetTypeID(value) == CFDictionaryGetTypeID() &&
              CFDictionaryGetCount(value) == 1 && CFDictionaryContainsKey(value, CFSTR("One")));
        CFRelease(all);
    }
    CFRelease(written);
    CFRelease(seven);
}

// What an entry says of one property is what it says of it among all. A driver may change a
// property between two reads, so each has three more tries.
static bool same_alone(io_registry_entry_t entry, CFStringRef key, CFTypeRef value)
{
    CFTypeRef alone = IORegistryEntryCreateCFProperty(entry, key, NULL, 0);
    const bool same = alone != NULL && CFEqual(alone, value);

    if (alone != NULL)
        CFRelease(alone);
    if (same)
        return true;
    for (int try = 0; try < 3; try++) {
        CFMutableDictionaryRef all = NULL;
        CFTypeRef one = IORegistryEntryCreateCFProperty(entry, key, NULL, 0);
        bool equal = false;

        if (IORegistryEntryCreateCFProperties(entry, &all, NULL, 0) == KERN_SUCCESS) {
            CFTypeRef other = CFDictionaryGetValue(all, key);
            equal = one == other || (one != NULL && other != NULL && CFEqual(one, other));
            CFRelease(all);
        }
        if (one != NULL)
            CFRelease(one);
        if (equal)
            return true;
    }
    return false;
}

static void every_property(void)
{
    const CFOptionFlags form = gIOKitLibSerializeOptions;
    io_iterator_t iterator = IO_OBJECT_NULL;
    CFMutableDictionaryRef all = NULL;
    io_registry_entry_t entry;
    int entries = 0, wrong = 0;
    CFIndex properties = 0;

    CHECK_IS(IORegistryCreateIterator(kIOMainPortDefault, kIOServicePlane,
                                      kIORegistryIterateRecursively, &iterator),
             KERN_SUCCESS);
    for (; (entry = IOIteratorNext(iterator)) != IO_OBJECT_NULL; entries++) {
        io_name_t name = "?";

        (void)IORegistryEntryGetName(entry, name);
        if (IORegistryEntryCreateCFProperties(entry, &all, NULL, 0) != KERN_SUCCESS) {
            printf("    no properties of %s\n", name);
            wrong++;
            IOObjectRelease(entry);
            continue;
        }
        const CFIndex count = CFDictionaryGetCount(all);
        const void **keys = calloc((size_t)count + 1, sizeof(*keys));
        CFDictionaryGetKeysAndValues(all, keys, NULL);
        // This one makes the list of all when it is asked: its items are no properties of it.
        const bool made = IOObjectConformsTo(entry, "IOSystemStateNotification");
        for (CFIndex i = 0; i < count; i++, properties++) {
            if (made) {
                CHECK(IORegistryEntryCreateCFProperty(entry, keys[i], NULL, 0) == NULL);
                continue;
            }
            if (!same_alone(entry, keys[i], CFDictionaryGetValue(all, keys[i]))) {
                char key[128] = "?";
                (void)CFStringGetCString(keys[i], key, sizeof(key), kCFStringEncodingUTF8);
                printf("    %s of %s is not the same alone\n", key, name);
                wrong++;
            }
        }
        free(keys);
        CFRelease(all);
        IOObjectRelease(entry);
    }
    printf("    %d entries, %ld properties\n", entries, (long)properties);
    CHECK(entries > 10 && properties > 100);
    CHECK_IS(wrong, 0);
    IOObjectRelease(iterator);

    // The kernel gives all properties in the binary form only.
    gIOKitLibSerializeOptions = 0;
    CHECK_IS(IORegistryEntryCreateCFProperties(device(), &all, NULL, 0), kIOReturnUnsupported);
    gIOKitLibSerializeOptions = form;
}

// How many services are still starting. Each is printed.
static int busy_services(void)
{
    io_iterator_t iterator = IO_OBJECT_NULL;
    io_registry_entry_t entry;
    int found = 0;

    (void)IORegistryCreateIterator(kIOMainPortDefault, kIOServicePlane,
                                   kIORegistryIterateRecursively, &iterator);
    while ((entry = IOIteratorNext(iterator)) != IO_OBJECT_NULL) {
        io_name_t name = "?";
        uint64_t state = 0, time = 0;
        uint32_t count = 0;
        if (IOServiceGetBusyStateAndTime(entry, &state, &count, &time) == KERN_SUCCESS &&
            count != 0) {
            (void)IORegistryEntryGetName(entry, name);
            printf("    %s is busy: %u, state 0x%llx\n", name, count, (unsigned long long)state);
            found++;
        }
        IOObjectRelease(entry);
    }
    IOObjectRelease(iterator);
    return found;
}

static void busy(void)
{
    mach_timespec_t wait = {30, 0};
    uint64_t state = 0, accumulated = 0;
    uint32_t count = 1;

    CHECK_IS(IOServiceWaitQuiet(device(), &wait), KERN_SUCCESS);
    CHECK_IS(IOServiceGetBusyState(device(), &count), KERN_SUCCESS);
    CHECK_IS(count, 0);
    CHECK_IS(IOServiceGetBusyStateAndTime(device(), &state, &count, &accumulated), KERN_SUCCESS);
    CHECK_IS(count, 0);
    CHECK((state & kIOServiceRegisteredState) != 0 && (state & kIOServiceInactiveState) == 0);

    // The kernel holds the first service busy by one until the daemon that loads extensions has
    // started, and this system has none. Nothing else may still be starting.
    CHECK(eventually(^bool {
      uint32_t whole = 0;
      return IOKitGetBusyState(kIOMainPortDefault, &whole) == KERN_SUCCESS && whole == 1;
    }));
    CHECK_IS(busy_services(), 1);
    wait.tv_sec = 1;
    CHECK_IS(IOKitWaitQuiet(kIOMainPortDefault, &wait), kIOReturnTimeout);
}

void registry(void)
{
    mach_port_t port = MACH_PORT_NULL;

    CHECK_IS(IOMainPort(MACH_PORT_NULL, &port), KERN_SUCCESS);
    CHECK(port != MACH_PORT_NULL);
    walk();
    if (device() == IO_OBJECT_NULL)
        return;
    busy();
    find();
    objects();
    types();
    read_and_write();
    every_property();
}
