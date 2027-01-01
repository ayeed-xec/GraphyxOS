/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef ACPIPLATFORM_EFINVRAM_H
#define ACPIPLATFORM_EFINVRAM_H

#include <IOKit/IOLocks.h>
#include <IOKit/IONVRAM.h>
#include <libkern/c++/OSSharedPtr.h>

#include "../include/efi_memory_store.h"
#include "../include/efi_variables.h"

/*
 * NVRAM on x86_64: the firmware's variable store (Docs/design/platform-nvram.md,
 * ADR-770, ADR-771).
 *
 * xnu's IODTNVRAM has two lives. Made by the kernel for /options it keeps an
 * image the boot loader passed and writes it through an IONVRAMController,
 * which is how arm64 works. A subclass that does not run IODTNVRAM::init is
 * left alone by IODTNVRAM::start and is the whole NVRAM itself, which is what
 * the class was given for Intel machines. This is that subclass: a variable is
 * an EFI variable, read and written with the firmware's runtime services.
 *
 * A kext can call none of IODTNVRAM's own methods (only its metaclass,
 * constructor, destructor and vtable are exported), so every virtual it
 * declares is overridden here.
 *
 * The variables of Apple's GUID, which a client sees under their plain names,
 * are read once at start into _variables; a write goes to the firmware first
 * and into the dictionary when the firmware took it. "GUID:name" reaches any
 * other variable, through the firmware each time and with nothing kept: such
 * a value is the caller's own object, so copyProperty answers for it and
 * getProperty, which hands out a pointer without a reference, answers only
 * for what _variables holds (valid until that variable is next written, as
 * with any registry entry's property).
 *
 * Who may do what is xnu's own rule set, in ../include/nvram_rules.h. xnu's
 * GUID for system variables names the same variables here, as it does on
 * every machine without a partition for them.
 */
/* Read from /options: true when what is set is not kept over a restart. */
#define kVolatileKey "IONVRAMVolatile"

class EFINVRAM : public IODTNVRAM {
    OSDeclareDefaultStructors(EFINVRAM);

    IOLock *_lock;            /* the firmware, the scratch buffers and the dictionary */
    OSDictionary *_variables; /* plain name -> typed value, Apple's GUID */
    uint8_t *_data;           /* EFI_VAR_DATA_MAX + 1 bytes */
    uint16_t *_names;         /* EFI_VAR_NAME_UNITS units: one name, under the lock */
    struct efi_variable_services _firmware;
    /* Without the firmware's services: the store _firmware then reaches, and
     * its memory. Nothing in it outlasts a restart. */
    struct efi_memory_store _memory;
    uint8_t *_memoryBytes;
    bool _volatile;

    static int loadOne(void *context, const uint16_t *name, const struct efi_guid *guid);
    bool load(void);
    OSObject *valueFromBytes(const char *name, const uint8_t *data, size_t length) const;
    OSData *bytesFromValue(const char *name, OSObject *value, IOReturn *error) const;
    OSObject *copyVariable(const char *key) const;
    IOReturn writeVariable(const char *key, OSObject *value);
    IOReturn deleteVariable(const char *key);
    IOReturn setOne(const OSSymbol *key, OSObject *value);
    IOReturn flush(int operation);
    static bool hidden(const OSSymbol *key);

  public:
    /* The NVRAM object for the /options node of the device tree, started and
     * registered with the platform. When the kernel was given no runtime
     * services the object keeps its variables in memory, says so in the log
     * and answers true for the property kVolatileKey. */
    static EFINVRAM *create(IORegistryEntry *options, IOService *provider);

    virtual bool init(IORegistryEntry *old, const IORegistryPlane *plane) override;
    virtual bool start(IOService *provider) override;
    virtual void free(void) override;

    virtual void registerNVRAMController(IONVRAMController *controller) override;
    virtual IOReturn sync(void) override;
    virtual void reload(void) override;
    virtual IOReturn getVarDict(OSSharedPtr<OSDictionary> &varDictCopy) override;
    virtual bool serializeProperties(OSSerialize *s) const override;
    virtual OSPtr<OSDictionary> dictionaryWithProperties(void) const override;
    virtual OSPtr<OSObject> copyProperty(const OSSymbol *aKey) const override;
    virtual OSPtr<OSObject> copyProperty(const char *aKey) const override;
    virtual OSObject *getProperty(const OSSymbol *aKey) const override;
    virtual OSObject *getProperty(const char *aKey) const override;
    virtual bool setProperty(const OSSymbol *aKey, OSObject *anObject) override;
    virtual void removeProperty(const OSSymbol *aKey) override;
    virtual IOReturn setProperties(OSObject *properties) override;

    virtual IOReturn readXPRAM(IOByteCount offset, uint8_t *buffer, IOByteCount length) override;
    virtual IOReturn writeXPRAM(IOByteCount offset, uint8_t *buffer, IOByteCount length) override;
    virtual IOReturn readNVRAMProperty(IORegistryEntry *entry, const OSSymbol **name,
                                       OSData **value) override;
    virtual IOReturn writeNVRAMProperty(IORegistryEntry *entry, const OSSymbol *name,
                                        OSData *value) override;
    virtual OSDictionary *getNVRAMPartitions(void) override;
    virtual IOReturn readNVRAMPartition(const OSSymbol *partitionID, IOByteCount offset,
                                        uint8_t *buffer, IOByteCount length) override;
    virtual IOReturn writeNVRAMPartition(const OSSymbol *partitionID, IOByteCount offset,
                                         uint8_t *buffer, IOByteCount length) override;
    virtual IOByteCount savePanicInfo(uint8_t *buffer, IOByteCount length) override;
};

/* The firmware's three variable services, called through xnu's thunk. Returns
 * false when the kernel has no runtime services table. */
bool EFIRuntimeVariableServices(struct efi_variable_services *services);

#endif /* ACPIPLATFORM_EFINVRAM_H */
