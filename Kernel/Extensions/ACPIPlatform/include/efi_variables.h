/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The firmware's variable store as EFINVRAM uses it (UEFI 2.10, 8.2 Variable
 * Services). Everything here is plain C with no kernel header: the firmware
 * is reached through three function pointers, so the same code runs in a host
 * suite against a firmware that returns anything at all
 * (Tests/host/efi-variables).
 *
 * Nothing the firmware returns is trusted: a name has to end inside the
 * buffer it was written to, a size has to fit the buffer it describes, and a
 * walk over the names ends after a fixed number of steps.
 */
#ifndef EFI_VARIABLES_H
#define EFI_VARIABLES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* EFI_STATUS values (UEFI 2.10, appendix D). */
#define EFI_VAR_SUCCESS 0ull
#define EFI_VAR_ERROR(n) (0x8000000000000000ull | (n))
#define EFI_VAR_INVALID_PARAMETER EFI_VAR_ERROR(2)
#define EFI_VAR_UNSUPPORTED EFI_VAR_ERROR(3)
#define EFI_VAR_BUFFER_TOO_SMALL EFI_VAR_ERROR(5)
#define EFI_VAR_DEVICE_ERROR EFI_VAR_ERROR(7)
#define EFI_VAR_WRITE_PROTECTED EFI_VAR_ERROR(8)
#define EFI_VAR_OUT_OF_RESOURCES EFI_VAR_ERROR(9)
#define EFI_VAR_NOT_FOUND EFI_VAR_ERROR(14)
#define EFI_VAR_SECURITY_VIOLATION EFI_VAR_ERROR(26)

/* Variable attributes (UEFI 2.10, 8.2.1). */
#define EFI_VAR_NON_VOLATILE 0x01u
#define EFI_VAR_BOOTSERVICE_ACCESS 0x02u
#define EFI_VAR_RUNTIME_ACCESS 0x04u
#define EFI_VAR_HARDWARE_ERROR_RECORD 0x08u
#define EFI_VAR_AUTHENTICATED_WRITE_ACCESS 0x10u
#define EFI_VAR_TIME_BASED_AUTHENTICATED_WRITE_ACCESS 0x20u
#define EFI_VAR_APPEND_WRITE 0x40u
#define EFI_VAR_ENHANCED_AUTHENTICATED_ACCESS 0x80u
/* What a variable NVRAM creates gets. */
#define EFI_VAR_NVRAM_ATTRIBUTES                                                                   \
    (EFI_VAR_NON_VOLATILE | EFI_VAR_BOOTSERVICE_ACCESS | EFI_VAR_RUNTIME_ACCESS)

/* The longest name taken, in UCS-2 units with the terminator, and in UTF-8
 * bytes with the terminator (one unit is at most three bytes). */
#define EFI_VAR_NAME_UNITS 256u
#define EFI_VAR_NAME_UTF8 (3u * (EFI_VAR_NAME_UNITS - 1u) + 1u)
/* The largest value read or written. */
#define EFI_VAR_DATA_MAX 65536u
/* The longest name a walk can step over, in units with the terminator: more
 * than the largest variable of edk2 firmware (33 KiB, name and value). */
#define EFI_VAR_WALK_UNITS 32768u
/* A walk over the names gives up after this many. */
#define EFI_VAR_WALK_MAX 4096u

/* An EFI_GUID as the firmware holds it: the first three fields little-endian. */
struct efi_guid {
    uint8_t bytes[16];
};

/* Apple's NVRAM variables: 7C436110-AB2A-4BBB-A880-FE41995C9F82. */
extern const struct efi_guid efi_guid_apple_nvram;
/* The GUID xnu gives its system variables, and the one of the wireless
 * network's. A machine without a partition for system variables keeps the
 * first under efi_guid_apple_nvram. */
extern const struct efi_guid efi_guid_apple_system;
extern const struct efi_guid efi_guid_apple_wifi;

/* A program's write leaves this much of the firmware's store free for the
 * kernel's own: the smaller of EFI_VAR_RESERVE_MAX and an eighth of the store. */
#define EFI_VAR_RESERVE_MAX 16384u
/* What a variable takes in the store beside its name and value: the record
 * header of edk2's authenticated store (60 bytes), rounded up. */
#define EFI_VAR_RECORD_OVERHEAD 64u

/* The services. size counts bytes, as in the specification. query is NULL
 * when the firmware's table has no QueryVariableInfo (before UEFI 2.0). */
struct efi_variable_services {
    void *context;
    uint64_t (*get)(void *context, const uint16_t *name, const struct efi_guid *guid,
                    uint32_t *attributes, uint64_t *size, void *data);
    uint64_t (*next)(void *context, uint64_t *name_size, uint16_t *name, struct efi_guid *guid);
    uint64_t (*set)(void *context, const uint16_t *name, const struct efi_guid *guid,
                    uint32_t attributes, uint64_t size, const void *data);
    uint64_t (*query)(void *context, uint32_t attributes, uint64_t *store, uint64_t *remaining,
                      uint64_t *largest);
};

/*
 * The addresses of GetVariable, GetNextVariableName and SetVariable in an
 * EFI_RUNTIME_SERVICES table (UEFI 2.10, 4.5): 24 bytes of header, then one
 * 64-bit entry for each service. Returns 0, or -1 when the signature is not
 * the table's, its header says it ends before SetVariable, or an entry is
 * null. The caller has the first 96 bytes of the table mapped.
 * *query is QueryVariableInfo's, or 0 when the table ends before it or holds
 * none.
 */
int efi_runtime_variable_entries(const void *table, uint64_t *get, uint64_t *next, uint64_t *set,
                                 uint64_t *query);

/* "7C436110-AB2A-4BBB-A880-FE41995C9F82", either case, exactly 36 characters.
 * Returns 0, or -1 when text is not a GUID. */
int efi_guid_parse(const char *text, size_t length, struct efi_guid *guid);
/* Upper case, with the terminator. */
void efi_guid_format(const struct efi_guid *guid, char text[37]);
int efi_guid_equal(const struct efi_guid *a, const struct efi_guid *b);

/*
 * An NVRAM key is "name" (Apple's GUID) or "GUID:name". Writes the GUID and
 * the name's start inside key. Returns 1 when the key named a GUID, 0 when it
 * did not, and -1 when the name is empty or too long for EFI_VAR_NAME_UTF8.
 */
int efi_nvram_key(const char *key, struct efi_guid *guid, const char **name);

/*
 * UTF-8 to the firmware's UCS-2 with a terminator. Returns the units written,
 * terminator included, or -1 for malformed UTF-8, a character outside the
 * basic plane, an empty name or one that does not fit units.
 */
int efi_name_from_utf8(const char *name, uint16_t *out, size_t units);
/*
 * The reverse, for a name of at most units units that must hold its
 * terminator. Returns the bytes written, terminator excluded, or -1 for a
 * name without an end, an empty one, a surrogate or one that does not fit.
 */
int efi_name_to_utf8(const uint16_t *name, size_t units, char *out, size_t size);

/*
 * Read one variable into data, which holds capacity bytes. On success *size
 * is the length, never above capacity whatever the firmware said. On
 * EFI_VAR_BUFFER_TOO_SMALL *size is what the firmware asked for.
 */
uint64_t efi_variable_read(const struct efi_variable_services *fw, const uint16_t *name,
                           const struct efi_guid *guid, void *data, uint64_t capacity,
                           uint64_t *size, uint32_t *attributes);

/*
 * Write a variable, or delete it with size 0. A variable that exists keeps its
 * attributes; a new one gets EFI_VAR_NVRAM_ATTRIBUTES. An authenticated
 * variable or a hardware error record is not ours to write:
 * EFI_VAR_WRITE_PROTECTED. Deleting a variable that is not there is
 * EFI_VAR_NOT_FOUND.
 */
uint64_t efi_variable_write(const struct efi_variable_services *fw, const uint16_t *name,
                            const struct efi_guid *guid, const void *data, uint64_t size);

/*
 * Whether the store has room for a program's variable of size bytes under a
 * name of name_units units: EFI_VAR_SUCCESS, or EFI_VAR_OUT_OF_RESOURCES when
 * the write would leave less than the reserve. A replace counts in full, as
 * the firmware keeps the old record until it reclaims. The kernel's own writes are
 * not asked about: the reserve is what is kept for them (a sleep image's
 * keys, a panic's record), so that no program can use the store up and leave
 * the kernel without. A firmware that cannot say how full it is holds nothing
 * back; its own refusal is then the only limit.
 */
uint64_t efi_variable_room(const struct efi_variable_services *fw, size_t name_units,
                           uint64_t size);
/* The reserve of a store of that many bytes. */
uint64_t efi_variable_reserve(uint64_t store);

/* Called for each variable of a walk; a return other than 0 ends the walk. */
typedef int (*efi_variable_visit)(void *context, const uint16_t *name, const struct efi_guid *guid);

/*
 * Walk every variable name. work is a buffer of 2 * units units, units at
 * least EFI_VAR_NAME_UNITS, the walk keeps the current name and the one
 * before it in. Returns EFI_VAR_SUCCESS at the end of the list or when visit
 * stopped the walk, with the number visited in *count. A name of
 * EFI_VAR_NAME_UNITS units or more is not visited and counted in *skipped;
 * the walk goes on behind it. A name with no terminator or no characters, or
 * one that repeats the one before it, ends the walk with
 * EFI_VAR_DEVICE_ERROR, and so does a list longer than EFI_VAR_WALK_MAX. Any
 * other status is the firmware's: for a name longer than units that is
 * EFI_VAR_BUFFER_TOO_SMALL, and the names behind it are not reached.
 */
uint64_t efi_variables_walk(const struct efi_variable_services *fw, uint16_t *work, size_t units,
                            efi_variable_visit visit, void *context, uint32_t *count,
                            uint32_t *skipped);

/* How a variable's bytes are shown to a client. */
enum efi_nvram_type {
    EFI_NVRAM_DATA = 0,
    EFI_NVRAM_BOOLEAN,
    EFI_NVRAM_NUMBER,
    EFI_NVRAM_STRING,
};

/* The type of a variable of Apple's GUID by its name; data when unknown. */
enum efi_nvram_type efi_nvram_type_of(const char *name);

/* "true" or "false". Returns 0 and the value, or -1. */
int efi_nvram_boolean_parse(const uint8_t *data, size_t length, int *value);
/*
 * A number as NVRAM keeps it: "-1" for 0xffffffff, decimal below 1000,
 * else "0x" and hexadecimal. Returns the length written, no terminator.
 */
size_t efi_nvram_number_format(uint32_t value, char text[12]);
/*
 * The reverse: optional sign, then decimal, "0x" hexadecimal or "0" octal,
 * over the whole of data. Returns 0 and the value truncated to 32 bits, or -1
 * when data is empty or holds anything else.
 */
int efi_nvram_number_parse(const uint8_t *data, size_t length, uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif
