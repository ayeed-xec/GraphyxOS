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

/* Variables only the kernel reads and writes start with this. */
#define KERNEL_ONLY_PREFIX "krn."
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

static bool startsWith(const char *text, const char *prefix)
{
    while (*prefix != 0) {
        if (*text++ != *prefix++)
            return false;
    }
    return true;
}

bool EFINVRAM::mayRead(const char *name)
{
    return !startsWith(name, KERNEL_ONLY_PREFIX) || current_task() == kernel_task;
}

bool EFINVRAM::mayWrite(const char *name)
{
    if (current_task() == kernel_task)
        return true;
    if (startsWith(name, KERNEL_ONLY_PREFIX))
        return false;
    return IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) ==
           kIOReturnSuccess;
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
           key->isEqualTo(kIOBusyInterest);
}

EFINVRAM *EFINVRAM::create(IORegistryEntry *options, IOService *provider)
{
    struct efi_variable_services firmware;
    EFINVRAM *nvram;

    /* Asked before the node is taken: without the services the kernel's own
     * object stays in charge of it. */
    if (!EFIRuntimeVariableServices(&firmware)) {
        IOLog("EFINVRAM: the firmware gave the kernel no runtime services\n");
        return NULL;
    }
    nvram = new EFINVRAM;
    if (!nvram)
        return NULL;
    if (!nvram->init(options, gIODTPlane)) {
        nvram->release();
        return NULL;
    }
    nvram->_firmware = firmware;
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
    _others = OSDictionary::withCapacity(4);
    _data = (uint8_t *)IOMallocData(EFI_VAR_DATA_MAX + 1);
    _names = (uint16_t *)IOMallocData(3 * EFI_VAR_NAME_UNITS * sizeof(uint16_t));
    if (!_lock || !_variables || !_others || !_data || !_names) {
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
        IOFreeData(_names, 3 * EFI_VAR_NAME_UNITS * sizeof(uint16_t));
    OSSafeReleaseNULL(_variables);
    OSSafeReleaseNULL(_others);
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
    uint32_t count = 0;
    uint64_t status;

    _variables->flushCollection();
    _others->flushCollection();
    status = efi_variables_walk(&_firmware, _names, loadOne, this, &count);
    if (status != EFI_VAR_SUCCESS) {
        /* What was read before the fault is kept; writes still reach the firmware. */
        IOLog("EFINVRAM: the firmware's variable list ended with 0x%llx after %u names\n", status,
              count);
    }
    return true;
}

OSObject *EFINVRAM::copyVariable(const char *key) const
{
    struct efi_guid guid;
    const char *name = NULL;
    OSObject *value = NULL;
    uint16_t *units = _names + 2 * EFI_VAR_NAME_UNITS;
    uint64_t size = 0;

    if (!_lock || efi_nvram_key(key, &guid, &name) < 0 || !mayRead(name))
        return NULL;
    IOLockLock(_lock);
    if (efi_guid_equal(&guid, &efi_guid_apple_nvram)) {
        value = _variables->getObject(name);
        if (value)
            value->retain();
    }
    else if (efi_name_from_utf8(name, units, EFI_VAR_NAME_UNITS) > 0 &&
             efi_variable_read(&_firmware, units, &guid, _data, EFI_VAR_DATA_MAX, &size, NULL) ==
                 EFI_VAR_SUCCESS) {
        value = valueFromBytes(name, _data, (size_t)size);
        /* getProperty hands out a pointer without a reference; this one keeps it alive. */
        if (value)
            _others->setObject(key, value);
    }
    IOLockUnlock(_lock);
    return value;
}

IOReturn EFINVRAM::writeVariable(const char *key, OSObject *value)
{
    struct efi_guid guid;
    const char *name = NULL;
    uint16_t *units = _names + 2 * EFI_VAR_NAME_UNITS;
    IOReturn result = kIOReturnBadArgument;
    OSData *bytes;

    if (!_lock)
        return kIOReturnNotReady;
    if (efi_nvram_key(key, &guid, &name) < 0)
        return kIOReturnBadArgument;
    if (!mayWrite(name))
        return kIOReturnNotPrivileged;
    bytes = bytesFromValue(name, value, &result);
    if (!bytes)
        return result;
    if (bytes->getLength() == 0) {
        /* An empty value removes the variable, as on a Mac. */
        bytes->release();
        return deleteVariable(key);
    }
    IOLockLock(_lock);
    if (efi_name_from_utf8(name, units, EFI_VAR_NAME_UNITS) < 0) {
        result = kIOReturnBadArgument;
    }
    else {
        result = statusToIOReturn(efi_variable_write(&_firmware, units, &guid,
                                                     bytes->getBytesNoCopy(), bytes->getLength()));
        if (result == kIOReturnSuccess) {
            if (efi_guid_equal(&guid, &efi_guid_apple_nvram)) {
                OSObject *typed = valueFromBytes(name, (const uint8_t *)bytes->getBytesNoCopy(),
                                                 bytes->getLength());

                if (typed) {
                    _variables->setObject(name, typed);
                    typed->release();
                }
            }
            else {
                _others->removeObject(key);
            }
        }
    }
    IOLockUnlock(_lock);
    bytes->release();
    return result;
}

IOReturn EFINVRAM::deleteVariable(const char *key)
{
    struct efi_guid guid;
    const char *name = NULL;
    uint16_t *units = _names + 2 * EFI_VAR_NAME_UNITS;
    IOReturn result;

    if (!_lock)
        return kIOReturnNotReady;
    if (efi_nvram_key(key, &guid, &name) < 0)
        return kIOReturnBadArgument;
    if (!mayWrite(name))
        return kIOReturnNotPrivileged;
    IOLockLock(_lock);
    if (efi_name_from_utf8(name, units, EFI_VAR_NAME_UNITS) < 0) {
        result = kIOReturnBadArgument;
    }
    else {
        result = statusToIOReturn(efi_variable_write(&_firmware, units, &guid, NULL, 0));
        if (result == kIOReturnSuccess) {
            if (efi_guid_equal(&guid, &efi_guid_apple_nvram))
                _variables->removeObject(name);
            else
                _others->removeObject(key);
        }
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
            if (!mayRead(key->getCStringNoCopy()))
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

OSObject *EFINVRAM::getProperty(const OSSymbol *aKey) const
{
    OSObject *value = copyProperty(aKey);

    /* One of the two dictionaries still holds it. */
    if (value)
        value->release();
    return value;
}

OSObject *EFINVRAM::getProperty(const char *aKey) const
{
    OSObject *value = copyProperty(aKey);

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
