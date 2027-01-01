/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <IOKit/IOBSD.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOKitKeysPrivate.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSCollectionIterator.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSerialize.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>

#include <pexpert/pexpert.h>
#include <sys/csr.h>

#include "../include/nvram_rules.h"
#include "EFINVRAM.h"

extern "C" {
extern task_t kernel_task;
}

/* The keys a client sets to ask for something instead of naming a variable
 * (IOKitKeys.h; the last is in IOKitKeysPrivate.h). */
#define KEY_DELETE "IONVRAM-DELETE-PROPERTY"
#define KEY_DELETE_WITH_RESULT "IONVRAM-DELETEWRET-PROPERTY"
#define KEY_SYNC_NOW "IONVRAM-SYNCNOW-PROPERTY"
#define KEY_FORCE_SYNC_NOW "IONVRAM-FORCESYNCNOW-PROPERTY"

/* Setting one of these clears variables instead of making one (IONVRAM.cpp,
 * handleSpecialVariables). */
#define NAME_RESET "ResetNVRam"
#define NAME_OBLITERATE "ObliterateNVRam"
/* The kernel's command line holds this many bytes (BOOT_LINE_LENGTH). */
#define BOOT_ARGS_MAX 1024u

OSDefineMetaClassAndStructors(EFINVRAM, IODTNVRAM);

static IOReturn statusToIOReturn(uint64_t status)
{
    switch (status) {
    case EFI_VAR_SUCCESS:
        return kIOReturnSuccess;
    case EFI_VAR_NOT_FOUND:
        return kIOReturnNotFound;
    case EFI_VAR_WRITE_PROTECTED:
        return kIOReturnNotWritable;
    case EFI_VAR_SECURITY_VIOLATION:
        return kIOReturnNotPermitted;
    case EFI_VAR_OUT_OF_RESOURCES:
    case EFI_VAR_BUFFER_TOO_SMALL:
        return kIOReturnNoSpace;
    case EFI_VAR_INVALID_PARAMETER:
        return kIOReturnBadArgument;
    case EFI_VAR_UNSUPPORTED:
        return kIOReturnUnsupported;
    case EFI_VAR_DEVICE_ERROR:
        return kIOReturnIOError;
    default:
        return kIOReturnError;
    }
}

static int holdsEntitlement(void *context, const char *entitlement)
{
    (void)context;
    return IOCurrentTaskHasEntitlement(entitlement);
}

/* What the rules ask about the task this call is made for. */
static struct nvram_caller currentCaller(void)
{
    struct nvram_caller caller;
    uint32_t restore = 0;

    bzero(&caller, sizeof(caller));
    caller.kernel = current_task() == kernel_task;
    caller.administrator = IOUserClient::clientHasPrivilege(
                               current_task(), kIOClientPrivilegeAdministrator) == kIOReturnSuccess;
    caller.internal = csr_check(CSR_ALLOW_APPLE_INTERNAL) == 0;
    caller.restore = PE_parse_boot_argn("-restore", &restore, sizeof(restore));
    caller.unrestricted = csr_check(CSR_ALLOW_UNRESTRICTED_NVRAM) == 0;
    caller.entitled = holdsEntitlement;
    return caller;
}

/* A key as the firmware knows the variable, and as the rules do. */
struct Target {
    struct efi_guid guid;
    const char *name;
    enum nvram_space space;
    bool apple; /* held in _variables */
};

static bool resolve(const char *key, struct Target *target)
{
    if (efi_nvram_key(key, &target->guid, &target->name) < 0)
        return false;
    if (efi_guid_equal(&target->guid, &efi_guid_apple_nvram)) {
        target->space = NVRAM_COMMON;
    }
    else if (efi_guid_equal(&target->guid, &efi_guid_apple_system)) {
        /* No partition for system variables: they are Apple's common ones. */
        target->space = NVRAM_SYSTEM;
        target->guid = efi_guid_apple_nvram;
    }
    else if (efi_guid_equal(&target->guid, &efi_guid_apple_wifi)) {
        target->space = NVRAM_WIFI;
    }
    else {
        target->space = NVRAM_FOREIGN;
    }
    target->apple = target->space == NVRAM_COMMON || target->space == NVRAM_SYSTEM;
    return true;
}

/* Keys the I/O Kit looks up on every service. None of them is a variable, and
 * answering from the firmware would make one of each. */
bool EFINVRAM::hidden(const OSSymbol *key)
{
    return key->isEqualTo(kIORegistryEntryAllowableSetPropertiesKey) ||
           key->isEqualTo(kIORegistryEntryDefaultLockingSetPropertiesKey) ||
           key->isEqualTo(kIOClassNameOverrideKey) || key->isEqualTo(kIOBSDNameKey) ||
           key->isEqualTo(kIOBSDNamesKey) || key->isEqualTo(kIOBSDMajorKey) ||
           key->isEqualTo(kIOBSDMinorKey) || key->isEqualTo(kIOBSDUnitKey) ||
           key->isEqualTo(kIOUserServicePropertiesKey) || key->isEqualTo(kIOMatchCategoryKey) ||
           key->isEqualTo(kIOBusyInterest) || key->isEqualTo(kVolatileKey);
}

EFINVRAM *EFINVRAM::create(IORegistryEntry *options, IOService *provider)
{
    struct efi_variable_services firmware;
    EFINVRAM *nvram;

    const bool fromFirmware = EFIRuntimeVariableServices(&firmware);

    nvram = new EFINVRAM;
    if (!nvram)
        return NULL;
    if (!nvram->init(options, gIODTPlane)) {
        nvram->release();
        return NULL;
    }
    if (fromFirmware) {
        nvram->_firmware = firmware;
    }
    else {
        /* The loader withholds the services when the firmware does not say
         * which of its runtime pages are written (Boot/loader/runtime.h). */
        nvram->_memoryBytes = (uint8_t *)IOMallocData(EFI_MEMORY_STORE_SIZE);
        if (!nvram->_memoryBytes) {
            nvram->release();
            return NULL;
        }
        efi_memory_store_init(&nvram->_memory, nvram->_memoryBytes, EFI_MEMORY_STORE_SIZE);
        efi_memory_store_services(&nvram->_memory, &nvram->_firmware);
        nvram->_volatile = true;
        IOLog("EFINVRAM: the firmware gave the kernel no runtime services: NVRAM variables are "
              "kept in memory and lost at the next restart\n");
    }
    if (!nvram->attach(provider)) {
        nvram->release();
        return NULL;
    }
    if (!nvram->start(provider)) {
        nvram->detach(provider);
        nvram->release();
        return NULL;
    }
    return nvram;
}

bool EFINVRAM::init(IORegistryEntry *old, const IORegistryPlane *plane)
{
    /* IOService's, on purpose: IODTNVRAM::init is what would make the kernel's
     * class keep the variables itself. */
    return IOService::init(old, plane);
}

bool EFINVRAM::start(IOService *provider)
{
    if (!IOService::start(provider))
        return false;
    _lock = IOLockAlloc();
    _variables = OSDictionary::withCapacity(32);
    _data = (uint8_t *)IOMallocData(EFI_VAR_DATA_MAX + 1);
    _names = (uint16_t *)IOMallocData(EFI_VAR_NAME_UNITS * sizeof(uint16_t));
    if (!_lock || !_variables || !_data || !_names) {
        IOLog("EFINVRAM: no memory\n");
        return false;
    }
    if (!load())
        return false;
    IOLog("EFINVRAM: %u variables\n", _variables->getCount());
    return true;
}

void EFINVRAM::free(void)
{
    if (_data)
        IOFreeData(_data, EFI_VAR_DATA_MAX + 1);
    if (_names)
        IOFreeData(_names, EFI_VAR_NAME_UNITS * sizeof(uint16_t));
    if (_memoryBytes)
        IOFreeData(_memoryBytes, EFI_MEMORY_STORE_SIZE);
    OSSafeReleaseNULL(_variables);
    if (_lock) {
        IOLockFree(_lock);
        _lock = NULL;
    }
    IOService::free();
}

OSObject *EFINVRAM::valueFromBytes(const char *name, const uint8_t *data, size_t length) const
{
    OSObject *value = NULL;

    switch (efi_nvram_type_of(name)) {
    case EFI_NVRAM_BOOLEAN: {
        int flag = 0;

        if (efi_nvram_boolean_parse(data, length, &flag) == 0) {
            value = flag ? kOSBooleanTrue : kOSBooleanFalse;
            value->retain();
        }
        break;
    }
    case EFI_NVRAM_NUMBER: {
        uint32_t number = 0;

        if (efi_nvram_number_parse(data, length, &number) == 0)
            value = OSNumber::withNumber(number, 32);
        break;
    }
    case EFI_NVRAM_STRING: {
        char *text = (char *)IOMallocData(length + 1);

        if (text) {
            bcopy(data, text, length);
            text[length] = 0;
            value = OSString::withCString(text);
            IOFreeData(text, length + 1);
        }
        break;
    }
    case EFI_NVRAM_DATA:
        break;
    }
    /* Data, and whatever does not read as its type: the bytes as they are, so
     * that the variable can still be seen and deleted. */
    if (!value)
        value = OSData::withBytes(data, (unsigned int)length);
    return value;
}

OSData *EFINVRAM::bytesFromValue(const char *name, OSObject *value, IOReturn *error) const
{
    OSData *bytes = NULL;

    *error = kIOReturnBadArgument;
    switch (efi_nvram_type_of(name)) {
    case EFI_NVRAM_BOOLEAN: {
        OSBoolean *flag = OSDynamicCast(OSBoolean, value);

        if (flag)
            bytes = flag->isTrue() ? OSData::withBytes("true", 4) : OSData::withBytes("false", 5);
        break;
    }
    case EFI_NVRAM_NUMBER: {
        OSNumber *number = OSDynamicCast(OSNumber, value);
        char text[12];

        if (number)
            bytes = OSData::withBytes(
                text, (unsigned int)efi_nvram_number_format(number->unsigned32BitValue(), text));
        break;
    }
    case EFI_NVRAM_STRING: {
        OSString *string = OSDynamicCast(OSString, value);

        if (string) {
            if (strcmp(name, kIONVRAMBootArgsKey) == 0 && string->getLength() >= BOOT_ARGS_MAX) {
                *error = kIOReturnNoSpace;
                return NULL;
            }
            bytes = OSData::withBytes(string->getCStringNoCopy(), string->getLength());
        }
        break;
    }
    case EFI_NVRAM_DATA: {
        OSData *data = OSDynamicCast(OSData, value);
        OSString *string = OSDynamicCast(OSString, value);

        if (data)
            bytes = OSData::withData(data);
        else if (string)
            bytes = OSData::withBytes(string->getCStringNoCopy(), string->getLength());
        break;
    }
    }
    if (bytes && bytes->getLength() > EFI_VAR_DATA_MAX) {
        bytes->release();
        bytes = NULL;
        *error = kIOReturnNoSpace;
    }
    return bytes;
}

int EFINVRAM::loadOne(void *context, const uint16_t *name, const struct efi_guid *guid)
{
    EFINVRAM *self = (EFINVRAM *)context;
    char text[EFI_VAR_NAME_UTF8];
    uint64_t size = 0;
    uint64_t status;
    OSObject *value;

    if (!efi_guid_equal(guid, &efi_guid_apple_nvram))
        return 0;
    if (efi_name_to_utf8(name, EFI_VAR_NAME_UNITS, text, sizeof(text)) < 0)
        return 0;
    status =
        efi_variable_read(&self->_firmware, name, guid, self->_data, EFI_VAR_DATA_MAX, &size, NULL);
    if (status != EFI_VAR_SUCCESS) {
        IOLog("EFINVRAM: %s does not read (0x%llx)\n", text, status);
        return 0;
    }
    value = self->valueFromBytes(text, self->_data, (size_t)size);
    if (value) {
        self->_variables->setObject(text, value);
        value->release();
    }
    return 0;
}

/* Read every variable of Apple's GUID. Called with nothing else running, or
 * with the lock held. */
bool EFINVRAM::load(void)
{
    const vm_size_t size = 2 * EFI_VAR_WALK_UNITS * sizeof(uint16_t);
    uint16_t *work = (uint16_t *)IOMallocData(size);
    uint32_t count = 0, skipped = 0;
    uint64_t status;

    if (!work)
        return false;
    _variables->flushCollection();
    status =
        efi_variables_walk(&_firmware, work, EFI_VAR_WALK_UNITS, loadOne, this, &count, &skipped);
    IOFreeData(work, size);
    if (status != EFI_VAR_SUCCESS) {
        /* What was read before the fault is kept; writes still reach the firmware. */
        IOLog("EFINVRAM: the firmware's variable list ended with 0x%llx after %u names\n", status,
              count);
    }
    if (skipped != 0)
        IOLog("EFINVRAM: %u names are too long to show\n", skipped);
    return true;
}

OSObject *EFINVRAM::copyVariable(const char *key) const
{
    const struct nvram_caller caller = currentCaller();
    struct Target target;
    OSObject *value = NULL;
    uint16_t *units = _names;
    uint64_t size = 0;

    if (!_lock || !resolve(key, &target) ||
        !nvram_permitted(NVRAM_READ, target.space, target.name, &caller))
        return NULL;
    IOLockLock(_lock);
    if (target.apple) {
        value = _variables->getObject(target.name);
        if (value)
            value->retain();
    }
    else if (efi_name_from_utf8(target.name, units, EFI_VAR_NAME_UNITS) > 0 &&
             efi_variable_read(&_firmware, units, &target.guid, _data, EFI_VAR_DATA_MAX, &size,
                               NULL) == EFI_VAR_SUCCESS) {
        value = valueFromBytes(target.name, _data, (size_t)size);
    }
    IOLockUnlock(_lock);
    return value;
}

/*
 * Delete every variable of Apple's GUID the caller may clear this way. The
 * firmware's own variables and other vendors' are not NVRAM's to clear.
 */
IOReturn EFINVRAM::flush(int operation)
{
    const struct nvram_caller caller = currentCaller();
    OSDictionary *copy;
    OSCollectionIterator *keys;
    const OSSymbol *key;
    uint16_t *units = _names;
    IOReturn result = kIOReturnSuccess;
    unsigned cleared = 0, kept = 0;

    IOLockLock(_lock);
    copy = OSDictionary::withDictionary(_variables);
    keys = copy ? OSCollectionIterator::withCollection(copy) : NULL;
    if (!keys)
        result = kIOReturnNoMemory;
    while (keys && (key = OSDynamicCast(OSSymbol, keys->getNextObject()))) {
        const char *name = key->getCStringNoCopy();
        uint64_t status;

        if (!nvram_permitted((enum nvram_operation)operation, NVRAM_COMMON, name, &caller) ||
            efi_name_from_utf8(name, units, EFI_VAR_NAME_UNITS) < 0) {
            kept++;
            continue;
        }
        status = efi_variable_write(&_firmware, units, &efi_guid_apple_nvram, NULL, 0);
        if (status == EFI_VAR_SUCCESS || status == EFI_VAR_NOT_FOUND) {
            _variables->removeObject(key);
            cleared++;
        }
        else {
            result = statusToIOReturn(status);
            kept++;
        }
    }
    IOLockUnlock(_lock);
    OSSafeReleaseNULL(keys);
    OSSafeReleaseNULL(copy);
    IOLog("EFINVRAM: %u variables cleared, %u kept\n", cleared, kept);
    return result;
}

IOReturn EFINVRAM::writeVariable(const char *key, OSObject *value)
{
    const struct nvram_caller caller = currentCaller();
    struct Target target;
    uint16_t *units = _names;
    IOReturn result = kIOReturnBadArgument;
    OSData *bytes;
    int count;

    if (!_lock)
        return kIOReturnNotReady;
    if (!resolve(key, &target))
        return kIOReturnBadArgument;
    if (!nvram_permitted(NVRAM_WRITE, target.space, target.name, &caller))
        return kIOReturnNotPrivileged;
    bytes = bytesFromValue(target.name, value, &result);
    if (!bytes)
        return result;
    if (strcmp(target.name, NAME_RESET) == 0 || strcmp(target.name, NAME_OBLITERATE) == 0) {
        bytes->release();
        /* A reset clears both of xnu's GUIDs, which are one here; an
         * obliterate the one it was asked for, and only Apple's is a store
         * of its own on this machine. */
        if (strcmp(target.name, NAME_RESET) == 0)
            return flush(NVRAM_RESET);
        return target.space == NVRAM_COMMON ? flush(NVRAM_OBLITERATE) : kIOReturnSuccess;
    }
    if (bytes->getLength() == 0) {
        /* An empty value removes the variable, as on a Mac. */
        bytes->release();
        return deleteVariable(key);
    }
    IOLockLock(_lock);
    count = efi_name_from_utf8(target.name, units, EFI_VAR_NAME_UNITS);
    if (count < 0) {
        result = kIOReturnBadArgument;
    }
    else if (!caller.kernel &&
             efi_variable_room(&_firmware, (size_t)count, bytes->getLength()) != EFI_VAR_SUCCESS) {
        /* The rest of the store is the kernel's (efi_variables.h). */
        result = kIOReturnNoSpace;
    }
    else {
        result = statusToIOReturn(efi_variable_write(&_firmware, units, &target.guid,
                                                     bytes->getBytesNoCopy(), bytes->getLength()));
        if (result == kIOReturnSuccess && target.apple) {
            OSObject *typed = valueFromBytes(target.name, (const uint8_t *)bytes->getBytesNoCopy(),
                                             bytes->getLength());

            if (typed) {
                _variables->setObject(target.name, typed);
                typed->release();
            }
        }
    }
    IOLockUnlock(_lock);
    bytes->release();
    return result;
}

IOReturn EFINVRAM::deleteVariable(const char *key)
{
    const struct nvram_caller caller = currentCaller();
    struct Target target;
    uint16_t *units = _names;
    IOReturn result;

    if (!_lock)
        return kIOReturnNotReady;
    if (!resolve(key, &target))
        return kIOReturnBadArgument;
    if (!nvram_permitted(NVRAM_DELETE, target.space, target.name, &caller))
        return kIOReturnNotPrivileged;
    IOLockLock(_lock);
    if (efi_name_from_utf8(target.name, units, EFI_VAR_NAME_UNITS) < 0) {
        result = kIOReturnBadArgument;
    }
    else {
        result = statusToIOReturn(efi_variable_write(&_firmware, units, &target.guid, NULL, 0));
        if (result == kIOReturnSuccess && target.apple)
            _variables->removeObject(target.name);
    }
    IOLockUnlock(_lock);
    return result;
}

IOReturn EFINVRAM::setOne(const OSSymbol *key, OSObject *value)
{
    const char *name = key->getCStringNoCopy();
    OSString *text = OSDynamicCast(OSString, value);

    if (strcmp(name, KEY_DELETE) == 0 || strcmp(name, KEY_DELETE_WITH_RESULT) == 0) {
        IOReturn result;

        if (!text)
            return kIOReturnError;
        result = deleteVariable(text->getCStringNoCopy());
        /* The plain key reports nothing: deleting what is not there is not an error. */
        return strcmp(name, KEY_DELETE_WITH_RESULT) == 0 ? result : kIOReturnSuccess;
    }
    if (strcmp(name, KEY_SYNC_NOW) == 0 || strcmp(name, KEY_FORCE_SYNC_NOW) == 0)
        return text ? sync() : kIOReturnError;
    if (hidden(key))
        return kIOReturnUnsupported;
    return writeVariable(name, value);
}

void EFINVRAM::registerNVRAMController(IONVRAMController *controller)
{
    /* There is none: the firmware is the store. */
    (void)controller;
}

IOReturn EFINVRAM::sync(void)
{
    /* SetVariable returns when the firmware has stored the value. */
    return kIOReturnSuccess;
}

void EFINVRAM::reload(void)
{
    if (!_lock)
        return;
    IOLockLock(_lock);
    load();
    IOLockUnlock(_lock);
}

OSPtr<OSDictionary> EFINVRAM::dictionaryWithProperties(void) const
{
    const struct nvram_caller caller = currentCaller();
    OSDictionary *copy;
    OSCollectionIterator *keys;
    const OSSymbol *key;

    if (!_lock)
        return NULL;
    IOLockLock(_lock);
    copy = OSDictionary::withDictionary(_variables);
    /* Walk the original and take out of the copy what this caller may not see. */
    keys = copy ? OSCollectionIterator::withCollection(_variables) : NULL;
    if (keys) {
        while ((key = OSDynamicCast(OSSymbol, keys->getNextObject()))) {
            if (!nvram_permitted(NVRAM_READ, NVRAM_COMMON, key->getCStringNoCopy(), &caller))
                copy->removeObject(key);
        }
        keys->release();
    }
    IOLockUnlock(_lock);
    return copy;
}

IOReturn EFINVRAM::getVarDict(OSSharedPtr<OSDictionary> &varDictCopy)
{
    OSDictionary *copy = dictionaryWithProperties();

    if (!copy)
        return kIOReturnNoMemory;
    varDictCopy.reset(copy, OSNoRetain);
    return kIOReturnSuccess;
}

bool EFINVRAM::serializeProperties(OSSerialize *s) const
{
    OSDictionary *copy = dictionaryWithProperties();
    bool ok = false;

    if (copy) {
        ok = copy->serialize(s);
        copy->release();
    }
    return ok;
}

OSPtr<OSObject> EFINVRAM::copyProperty(const OSSymbol *aKey) const
{
    if (aKey->isEqualTo(kVolatileKey) && _volatile) {
        kOSBooleanTrue->retain();
        return kOSBooleanTrue;
    }
    if (hidden(aKey))
        return NULL;
    return copyVariable(aKey->getCStringNoCopy());
}

OSPtr<OSObject> EFINVRAM::copyProperty(const char *aKey) const
{
    const OSSymbol *key = OSSymbol::withCString(aKey);
    OSObject *value = NULL;

    if (key) {
        value = copyProperty(key);
        key->release();
    }
    return value;
}

/* A pointer without a reference: only for what _variables keeps (EFINVRAM.h). */
OSObject *EFINVRAM::getProperty(const OSSymbol *aKey) const
{
    return getProperty(aKey->getCStringNoCopy());
}

OSObject *EFINVRAM::getProperty(const char *aKey) const
{
    struct Target target;
    OSObject *value;

    if (!resolve(aKey, &target) || !target.apple)
        return NULL;
    value = copyProperty(aKey);
    if (value)
        value->release();
    return value;
}

bool EFINVRAM::setProperty(const OSSymbol *aKey, OSObject *anObject)
{
    return setOne(aKey, anObject) == kIOReturnSuccess;
}

void EFINVRAM::removeProperty(const OSSymbol *aKey)
{
    if (!hidden(aKey))
        deleteVariable(aKey->getCStringNoCopy());
}

IOReturn EFINVRAM::setProperties(OSObject *properties)
{
    OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
    OSCollectionIterator *keys;
    IOReturn result = kIOReturnSuccess;
    const OSSymbol *key;

    if (!dict)
        return kIOReturnBadArgument;
    keys = OSCollectionIterator::withCollection(dict);
    if (!keys)
        return kIOReturnNoMemory;
    while (result == kIOReturnSuccess && (key = OSDynamicCast(OSSymbol, keys->getNextObject()))) {
        OSObject *value = dict->getObject(key);

        if (value)
            result = setOne(key, value);
    }
    keys->release();
    return result;
}

/* What IODTNVRAM still declares of Open Firmware's NVRAM, and answers the same way. */

IOReturn EFINVRAM::readXPRAM(IOByteCount offset, uint8_t *buffer, IOByteCount length)
{
    (void)offset;
    (void)buffer;
    (void)length;
    return kIOReturnUnsupported;
}

IOReturn EFINVRAM::writeXPRAM(IOByteCount offset, uint8_t *buffer, IOByteCount length)
{
    (void)offset;
    (void)buffer;
    (void)length;
    return kIOReturnUnsupported;
}

IOReturn EFINVRAM::readNVRAMProperty(IORegistryEntry *entry, const OSSymbol **name, OSData **value)
{
    (void)entry;
    (void)name;
    (void)value;
    return kIOReturnUnsupported;
}

IOReturn EFINVRAM::writeNVRAMProperty(IORegistryEntry *entry, const OSSymbol *name, OSData *value)
{
    (void)entry;
    (void)name;
    (void)value;
    return kIOReturnUnsupported;
}

OSDictionary *EFINVRAM::getNVRAMPartitions(void)
{
    return NULL;
}

IOReturn EFINVRAM::readNVRAMPartition(const OSSymbol *partitionID, IOByteCount offset,
                                      uint8_t *buffer, IOByteCount length)
{
    (void)partitionID;
    (void)offset;
    (void)buffer;
    (void)length;
    return kIOReturnUnsupported;
}

IOReturn EFINVRAM::writeNVRAMPartition(const OSSymbol *partitionID, IOByteCount offset,
                                       uint8_t *buffer, IOByteCount length)
{
    (void)partitionID;
    (void)offset;
    (void)buffer;
    (void)length;
    return kIOReturnUnsupported;
}

IOByteCount EFINVRAM::savePanicInfo(uint8_t *buffer, IOByteCount length)
{
    (void)buffer;
    (void)length;
    return 0;
}
