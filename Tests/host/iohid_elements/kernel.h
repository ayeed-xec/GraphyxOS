/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* As much of the kernel as the element code of IOHIDFamily uses, for a host. Objects and typed
   memory never fail, as in xnu; containers, data and memory descriptors can. */
#pragma once
extern "C" {
#include <IOKit/IOTypes.h>
}
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <strings.h>
#include <sys/cdefs.h>
#include <vector>

typedef uint16_t UInt16;
typedef int8_t SInt8;
typedef int16_t SInt16;
typedef int64_t SInt64;
typedef int32_t IOReturn;
typedef int32_t IOFixed;
typedef uint32_t IOOptionBits;
typedef uint64_t AbsoluteTime;
typedef uintptr_t IOVirtualAddress;
typedef int boolean_t;
typedef struct {
    unsigned val[8];
} audit_token_t;

/* A word of C that g++ does not know; clang does. */
#ifndef __clang__
#define _Atomic
#endif

#define __LITTLE_ENDIAN__ 1
#define APPLE_KEXT_OVERRIDE override

enum : IOReturn {
    kIOReturnSuccess = 0,
    kIOReturnError = (IOReturn)0xe00002bc,
    kIOReturnUnsupported = (IOReturn)0xe00002c7,
};
enum { kIOMemoryUnshared = 0 };

#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define CMP_ABSOLUTETIME(a, b) (*(a) > *(b) ? 1 : *(a) < *(b) ? -1 : 0)

#define __Require(condition, label)                                                                \
    do {                                                                                           \
        if (!(condition))                                                                          \
            goto label;                                                                            \
    } while (0)
#define __Require_Action(condition, label, ...)                                                    \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            __VA_ARGS__;                                                                           \
            goto label;                                                                            \
        }                                                                                          \
    } while (0)
#define __Require_noErr(error, label) __Require((error) == 0, label)
#define __Require_noErr_Action(error, label, ...) __Require_Action((error) == 0, label, __VA_ARGS__)

#define os_add_overflow(a, b, r) __builtin_add_overflow(a, b, r)
#define os_mul_overflow(a, b, r) __builtin_mul_overflow(a, b, r)
template <class A, class B, class C, class R> bool os_mul_and_add_overflow(A a, B b, C c, R *result)
{
    R product;
    const bool one = __builtin_mul_overflow(a, b, &product);
    const bool two = __builtin_add_overflow(product, c, result);

    return one || two;
}

#define HIDLog(...) ((void)0)
#define HIDLogDebug(...) ((void)0)
#define HIDLogError(...) ((void)0)
#define IOHID_DEBUG(...) ((void)0)

/* Memory. `allocation_to_fail` counts down; the one that reaches 0 fails. */
extern size_t bytes_in_use;
extern long allocation_to_fail;
void *take(size_t size);     /* zeroed, never fails */
void *may_take(size_t size); /* zeroed, or NULL */
void give(void *memory, size_t size);

#define IOMallocType(type) ((type *)take(sizeof(type)))
#define IOFreeType(memory, type) give(memory, sizeof(type))
#define IOMallocData(size) may_take(size)
#define IOFreeData(memory, size) give(memory, size)
#define IONewData(type, count) ((type *)may_take(sizeof(type) * (size_t)(count)))
#define IONewZeroData(type, count) IONewData(type, count)
#define IODeleteData(memory, type, count) give(memory, sizeof(type) * (size_t)(count))
#define IONewZero(type, count) ((type *)may_take(sizeof(type) * (size_t)(count)))
#define IOSafeDeleteNULL(memory, type, count)                                                      \
    do {                                                                                           \
        if (memory) {                                                                              \
            give(memory, sizeof(type) * (size_t)(count));                                          \
            (memory) = NULL;                                                                       \
        }                                                                                          \
    } while (0)

#define OSDeclareDefaultStructors(name)                                                            \
  public:                                                                                          \
    name();                                                                                        \
    virtual ~name();                                                                               \
                                                                                                   \
  private:
#define OSDeclareAbstractStructors(name) OSDeclareDefaultStructors(name)
#define OSDefineMetaClassAndStructors(name, parent)                                                \
    name::name() {}                                                                                \
    name::~name() {}
#define OSDefineMetaClassAndAbstractStructors(name, parent)                                        \
    OSDefineMetaClassAndStructors(name, parent)
#define OSMetaClassDeclareReservedUsed(name, index)
#define OSMetaClassDeclareReservedUnused(name, index)
#define OSMetaClassDefineReservedUsed(name, index)
#define OSMetaClassDefineReservedUnused(name, index)
#define OSDynamicCast(type, object) dynamic_cast<type *>((OSObject *)(object))
#define OSSafeReleaseNULL(object)                                                                  \
    do {                                                                                           \
        if (object) {                                                                              \
            (object)->release();                                                                   \
            (object) = NULL;                                                                       \
        }                                                                                          \
    } while (0)
template <class T> using OSPtr = T *;

class OSSymbol;
class OSDictionary;
struct OSSerialize {
    bool previouslySerialized(const void *) { return false; }
};

class OSObject {
    int references = 1;

  public:
    virtual ~OSObject() {}
    static void *operator new(size_t size) { return take(size); }
    static void operator delete(void *memory, size_t size) { give(memory, size); }
    virtual bool init() { return true; }
    virtual void free() { delete this; }
    void retain() { references++; }
    void release()
    {
        if (--references == 0)
            free();
    }
    virtual bool serialize(OSSerialize *) const { return true; }
    virtual bool isEqualTo(const OSObject *other) const { return this == other; }
};

class OSBoolean : public OSObject {
  public:
    static OSBoolean *withBoolean(bool value);
};
extern OSBoolean *const kOSBooleanTrue, *const kOSBooleanFalse;

class OSCollection : public OSObject {
    unsigned options = 0;

  public:
    enum { kImmutable = 1 };
    virtual unsigned iteratorSize() const { return 0; }
    virtual bool initIterator(void *) const { return false; }
    virtual bool getNextObjectForIterator(void *, OSObject **) const { return false; }
    virtual unsigned getCount() const { return 0; }
    virtual unsigned getCapacity() const { return 0; }
    virtual unsigned getCapacityIncrement() const { return 0; }
    virtual unsigned setCapacityIncrement(unsigned) { return 0; }
    virtual unsigned ensureCapacity(unsigned) { return 0; }
    virtual void flushCollection() {}
    virtual unsigned setOptions(unsigned value, unsigned mask, void * = NULL)
    {
        const unsigned old = options;

        options = (old & ~mask) | (value & mask);
        return old;
    }
    virtual OSPtr<OSCollection> copyCollection(OSDictionary * = NULL) { return NULL; }
};

bool may_continue(); /* false when this allocation is the one to fail */

class OSArray : public OSCollection {
    std::vector<OSObject *> objects;

  public:
    static OSArray *withCapacity(unsigned) { return may_continue() ? new OSArray : NULL; }
    static OSArray *withArray(const OSArray *other)
    {
        return withObjects((const OSObject **)other->objects.data(), other->getCount());
    }
    static OSArray *withObjects(const OSObject **from, unsigned count, unsigned = 0)
    {
        OSArray *const array = withCapacity(count);

        for (unsigned i = 0; array && i < count; i++) {
            ((OSObject *)from[i])->retain();
            array->objects.push_back((OSObject *)from[i]);
        }
        return array;
    }
    void free() override
    {
        for (OSObject *object : objects)
            object->release();
        OSCollection::free();
    }
    unsigned getCount() const override { return (unsigned)objects.size(); }
    OSObject *getObject(unsigned i) const { return i < objects.size() ? objects[i] : NULL; }
    bool setObject(OSObject *object) { return setObject(getCount(), object); }
    bool setObject(unsigned i, OSObject *object)
    {
        /* The array of the kernel grows 16 places at a time. */
        if (!object || i > objects.size() || (objects.size() % 16 == 0 && !may_continue()))
            return false;
        object->retain();
        objects.insert(objects.begin() + i, object);
        return true;
    }
    bool merge(const OSArray *other)
    {
        for (OSObject *object : other->objects)
            if (!setObject(object))
                return false;
        return true;
    }
    void removeObject(unsigned i)
    {
        objects[i]->release();
        objects.erase(objects.begin() + i);
    }
};

class OSDictionary : public OSCollection {
    std::map<std::string, OSObject *> objects;

  public:
    static OSDictionary *withCapacity(unsigned) { return may_continue() ? new OSDictionary : NULL; }
    void free() override
    {
        for (auto &entry : objects)
            entry.second->release();
        OSCollection::free();
    }
    OSObject *getObject(const char *key) const
    {
        const auto found = objects.find(key);

        return found == objects.end() ? NULL : found->second;
    }
    bool setObject(const OSSymbol *, OSObject *) { return false; } /* for a serializer */
    bool setObject(const char *key, OSObject *object)
    {
        if (!object || !may_continue())
            return false;
        object->retain();
        OSObject *&place = objects[key];
        if (place)
            place->release();
        place = object;
        return true;
    }
};

class OSNumber : public OSObject {
  public:
    static OSNumber *withNumber(uint64_t, unsigned) { return may_continue() ? new OSNumber : NULL; }
};

class OSString : public OSObject {
  public:
    static OSString *withCString(const char *) { return may_continue() ? new OSString : NULL; }
};

class OSData : public OSObject {
    std::vector<char> bytes;

  public:
    static OSData *withBytes(const void *from, unsigned size)
    {
        OSData *const data = may_continue() ? new OSData : NULL;

        if (data)
            data->bytes.assign((const char *)from, (const char *)from + size);
        return data;
    }
    unsigned getLength() const { return (unsigned)bytes.size(); }
    const void *getBytesNoCopy() const { return bytes.empty() ? this : (const void *)bytes.data(); }
};

class IOBufferMemoryDescriptor : public OSObject {
    void *memory;
    size_t capacity, length;

  public:
    static IOBufferMemoryDescriptor *withOptions(IOOptionBits, size_t size)
    {
        void *const memory = may_take(size);

        if (!memory)
            return NULL;
        IOBufferMemoryDescriptor *const me = new IOBufferMemoryDescriptor;
        me->memory = memory;
        me->capacity = me->length = size;
        return me;
    }
    void free() override
    {
        give(memory, capacity);
        OSObject::free();
    }
    void *getBytesNoCopy() { return memory; }
    size_t getLength() const { return length; }
    void setLength(size_t size) { length = size; }
};
