// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "acpi.h"
#if defined(__aarch64__)
#include "adt-arm64.h"
#include "cpu-arm64.h"
#endif
#include "boot_args.h"
#include "boot_epoch.h"
#include "cmdline.h"
#include "dtree.h"
#include "efi.h"
#include "epoch.h"
#include "kernelimg.h"
#include "keys.h"
#include "manifest.h"
#include "memmap.h"
#include "nvram.h"
#include "pci.h"
#include "placement.h"
#include "policy.h"
#include "rng.h"
#include "runtime.h"
#include "slide.h"
#include "tsc.h"
#include "util.h"
#include "video.h"
#include <corecrypto/cc.h>

struct efi_boot_services *gBS;
struct efi_system_table *gST;

static void boot_fail(const char *where, efi_status status)
{
    serial_puts("LOADER ERR ");
    serial_puts(where);
    serial_puts(" ");
    serial_hex64((uint64_t)status);
    serial_puts("\n");
}

#if defined(__x86_64__)
#define LOADER_ARCHITECTURE MANIFEST_ARCH_X86_64
#elif defined(__aarch64__)
#define LOADER_ARCHITECTURE MANIFEST_ARCH_ARM64
#else
#define LOADER_ARCHITECTURE MANIFEST_ARCH_RISCV64
#endif

// A whole line for the serial port and, when the machine has a screen, for
// the firmware's console on it. Without a screen that console is the serial
// port itself, and the line would only be written there twice.
static void announce(const char *line)
{
    serial_puts(line);
    static struct video_mode screen;
    if (gST->con_out == 0 || !video_find(gBS, &screen))
        return;
    efi_char16 wide[96];
    efi_uintn n = 0;
    for (efi_uintn i = 0; line[i] != 0 && n + 3 < sizeof(wide) / sizeof(wide[0]); i++) {
        if (line[i] == '\n')
            wide[n++] = '\r';
        wide[n++] = (efi_char16)(uint8_t)line[i];
    }
    wide[n] = 0;
    gST->con_out->output_string(gST->con_out, wide);
}

// A refusal of the boot chain (Docs/design/BOOT-TRUST.md, "Messages"). The
// loader then returns to the firmware; it has no other way to load.
static efi_status trust_fail(struct trust_verdict verdict)
{
    char line[64];
    uint32_t n = 0;
    const char *const parts[] = {"LOADER ERR trust ", trust_subject_text(verdict.subject), " ",
                                 trust_reason_text(verdict.reason), "\n"};
    for (uint32_t p = 0; p < sizeof(parts) / sizeof(parts[0]); p++) {
        for (uint32_t i = 0; parts[p][i] != 0 && n + 1 < sizeof(line); i++)
            line[n++] = parts[p][i];
    }
    line[n] = 0;
    announce(line);
    return EFI_SECURITY_VIOLATION;
}

static efi_status trust_refuse(enum trust_subject subject, enum trust_reason reason)
{
    struct trust_verdict verdict = {subject, reason};
    return trust_fail(verdict);
}

static void serial_field(const char *key, uint64_t value)
{
    serial_puts(key);
    serial_hex64(value);
}

#define MAX_PATH 128
#define BELOW_4G 0xffffffffull

__attribute__((noreturn)) static void halt_forever(void)
{
    for (;;)
#if defined(__x86_64__)
        __asm__ volatile("cli; hlt");
#else
        __asm__ volatile("wfi");
#endif
}

static int to_utf16(efi_char16 *dst, efi_uintn cap, const char *src)
{
    efi_uintn i = 0;
    for (; src[i] != '\0'; i++) {
        if (i + 1 >= cap)
            return -1;
        dst[i] = (efi_char16)(uint8_t)src[i];
    }
    dst[i] = 0;
    return 0;
}

static int open_file(struct efi_simple_file_system_protocol *sfs, const char *path, void **file_out)
{
    efi_char16 wpath[MAX_PATH];
    if (to_utf16(wpath, MAX_PATH, path) != 0)
        return -1;
    void *root = 0;
    if (sfs->open_volume(sfs, &root) != EFI_SUCCESS)
        return -1;
    struct efi_file_protocol *rootf = root;
    if (rootf->open(root, file_out, wpath, EFI_FILE_MODE_READ, 0) != EFI_SUCCESS) {
        rootf->close(root);
        return -1;
    }
    rootf->close(root);
    return 0;
}

static int read_all(void *file, uint8_t **data_out, uint64_t *size_out)
{
    struct efi_file_protocol *f = file;
    uint64_t end = 0;
    // SetPosition() with all bits set moves to the end of the file.
    if (f->set_position(f, UINT64_MAX) != EFI_SUCCESS)
        return -1;
    if (f->get_position(f, &end) != EFI_SUCCESS)
        return -1;
    if (f->set_position(f, 0) != EFI_SUCCESS)
        return -1;
    if (end == 0)
        return -1;
    uint8_t *buf = 0;
    if (gBS->allocate_pool(EfiBootServicesData, end, (void **)&buf) != EFI_SUCCESS)
        return -1;
    efi_uintn remaining = (efi_uintn)end;
    uint8_t *cursor = buf;
    while (remaining) {
        efi_uintn chunk = remaining;
        if (f->read(f, &chunk, cursor) != EFI_SUCCESS) {
            gBS->free_pool(buf);
            return -1;
        }
        if (chunk == 0)
            break;
        cursor += chunk;
        remaining -= chunk;
    }
    if (remaining) {
        gBS->free_pool(buf);
        return -1;
    }
    *data_out = buf;
    *size_out = end;
    return 0;
}

// Size of a file open for reading, leaving it at offset 0.
static int query_file_size(void *file, uint64_t *size_out)
{
    struct efi_file_protocol *f = file;
    uint64_t end = 0;
    if (f->set_position(f, UINT64_MAX) != EFI_SUCCESS)
        return -1;
    if (f->get_position(f, &end) != EFI_SUCCESS)
        return -1;
    if (f->set_position(f, 0) != EFI_SUCCESS)
        return -1;
    if (end == 0)
        return -1;
    *size_out = end;
    return 0;
}

// What the chain costs (BOOT-TRUST.md section 7): the ticks spent reading
// files, hashing them and checking the signature, by the processor's own
// counter. They are reported once its frequency is known.
static uint64_t ticks_read, ticks_hash, ticks_verify;
// And in checking the kernel's relocation records and moving the kernel.
#if defined(__x86_64__) || defined(__aarch64__)
static uint64_t ticks_slide;
#endif

static uint64_t ticks_now(void)
{
#if defined(__x86_64__)
    return read_tsc();
#elif defined(__aarch64__)
    uint64_t now;
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(now)::"memory");
    return now;
#else
    return 0;
#endif
}

// riscv64 has no counter the loader reads, and so no report.
#if defined(__x86_64__) || defined(__aarch64__)
static void report_trust_time(uint64_t hz)
{
    if (hz == 0)
        return;
    // Ticks are far below 2^44 here, so the product does not wrap.
    serial_field("LOADER time read-us=", ticks_read * 1000000 / hz);
    serial_field(" hash-us=", ticks_hash * 1000000 / hz);
    serial_field(" verify-us=", ticks_verify * 1000000 / hz);
    serial_field(" total-us=", (ticks_read + ticks_hash + ticks_verify) * 1000000 / hz);
    serial_field(" slide-us=", ticks_slide * 1000000 / hz);
    serial_puts("\n");
}
#endif

// Reads a whole file into memory the caller already owns: no pool block the
// firmware could place inside the range the arena is about to take.
static int read_into(void *file, void *dst, uint64_t size)
{
    struct efi_file_protocol *f = file;
    efi_uintn remaining = (efi_uintn)size;
    uint8_t *cursor = dst;
    uint64_t began = ticks_now();
    int result = 0;
    while (remaining) {
        efi_uintn chunk = remaining;
        if (f->read(f, &chunk, cursor) != EFI_SUCCESS || chunk == 0) {
            result = -1;
            break;
        }
        cursor += chunk;
        remaining -= chunk;
    }
    ticks_read += ticks_now() - began;
    return result;
}

// The static trust cache region xnu's load_static_trust_cache() reads
// (bsd/kern/kern_trustcache.c): a trust_cache_offsets_t, {uint32_t num_caches,
// uint32_t offsets[num_caches]} packed (bsd/sys/trust_caches.h), then the
// modules. The loader carries one module, the TCHE image, right after it.
#define TRUST_CACHE_OFFSETS_BYTES 8u
// TCHE v1 holds at most 4096 entries: 64 + 4096 * 32 + 64 bytes.
#define TRUST_CACHE_MAX_BYTES 131200u

// The image is read whole as soon as the file is open, so the handle is closed
// on every path, and copied into the arena once it is laid out.
static uint8_t trust_cache_image[TRUST_CACHE_MAX_BYTES];

// Fills the trust cache region at dst: the offsets table, then the image.
static void place_trust_cache(void *dst, uint64_t size)
{
    uint32_t *offsets = dst;
    offsets[0] = 1;
    offsets[1] = TRUST_CACHE_OFFSETS_BYTES;
    copy_bytes((uint8_t *)dst + TRUST_CACHE_OFFSETS_BYTES, trust_cache_image, size);
}

// The manifest the boot chain was proved against; filled once, by
// load_manifest, before anything else is read from the volume.
static struct boot_manifest manifest;

// The command line the kernel boots with: the line the manifest signed.
// Only when its policy has the operator-arguments bit is the operator's text
// added after it: the firmware's LoadOptions when it passed any, else the
// `boot-args` line of \boot.cfg on the boot volume. There is no built-in
// line (ADR-813).
static char command_line[COMMAND_LINE_LENGTH];

#if defined(__x86_64__)
// 1 when the boot arguments hold a word that starts with `word`.
static int boot_args_have(const char *word)
{
    uint64_t n = string_length(word);
    for (uint64_t i = 0; command_line[i] != 0; i++) {
        if (i != 0 && command_line[i - 1] != ' ')
            continue;
        uint64_t k = 0;
        while (k < n && command_line[i + k] == word[k])
            k++;
        if (k == n)
            return 1;
    }
    return 0;
}
#endif
static char config_text[4096];
static uint32_t config_len;

static int read_config(struct efi_simple_file_system_protocol *sfs)
{
    static const char paths[] = "\\boot.cfg\0\\BOOT.CFG\0";
    for (const char *p = paths; *p != 0; p += string_length(p) + 1) {
        void *file = 0;
        if (open_file(sfs, p, &file) != 0)
            continue;
        struct efi_file_protocol *f = file;
        uint64_t size = sizeof(config_text);
        if (f->read(f, &size, config_text) != EFI_SUCCESS) {
            f->close(file);
            return -1;
        }
        f->close(file);
        config_len = (uint32_t)size;
        serial_puts("LOADER config ");
        serial_puts(p);
        serial_puts(" size=");
        serial_hex16(config_len);
        serial_puts("\n");
        return 0;
    }
    return -1;
}

static int set_command_line(struct efi_simple_file_system_protocol *sfs,
                            const struct efi_loaded_image_protocol *loaded)
{
    uint32_t n = manifest.command_line_length;
    copy_bytes(command_line, manifest.command_line, n);
    command_line[n] = 0;
    if ((manifest.policy & POLICY_OPERATOR_ARGUMENTS) != 0) {
        static char operator_text[COMMAND_LINE_LENGTH];
        const char *source = "load-options";
        int have =
            cmdline_from_utf16((const uint16_t *)loaded->load_options, loaded->load_options_size,
                               operator_text, COMMAND_LINE_LENGTH);
        if (have == CMDLINE_NOT_TEXT) {
            // Firmware may put data of its own there; it is not a command line.
            serial_puts("LOADER load options ignored: not text\n");
            have = CMDLINE_NONE;
        }
        if (have == CMDLINE_NONE && read_config(sfs) == 0) {
            source = "boot.cfg";
            have = cmdline_from_config(config_text, config_len, operator_text, COMMAND_LINE_LENGTH);
        }
        uint64_t extra = have == CMDLINE_TEXT ? string_length(operator_text) : 0;
        // A line that does not fit is refused, never cut, and a file that is
        // not text is not repaired.
        if (have < 0 || n + 1 + extra >= COMMAND_LINE_LENGTH) {
            serial_puts("LOADER ERR operator arguments ");
            serial_puts(source);
            serial_puts(have == CMDLINE_NOT_TEXT ? " not-text\n" : " too-long\n");
            return -1;
        }
        if (extra != 0) {
            if (n != 0)
                command_line[n++] = ' ';
            copy_bytes(command_line + n, operator_text, extra);
            n += (uint32_t)extra;
            command_line[n] = 0;
        }
        // The operator's words answer to the same policy as the signed ones.
        if (policy_check(manifest.key_id, manifest.policy, command_line, n) != POLICY_OK)
            return -1;
    }
    else if (loaded->load_options_size != 0) {
        serial_puts("LOADER load options ignored\n");
    }
    serial_puts("LOADER cmdline ");
    serial_puts(command_line);
    serial_puts("\n");
    return 0;
}

// Reads \system\boot.manifest whole and proves it. Nothing else has been
// read from the volume yet.
static efi_status load_manifest(struct efi_simple_file_system_protocol *sfs)
{
    static uint8_t bytes[MANIFEST_MAX_BYTES];
    void *file = 0;
    if (open_file(sfs, "\\system\\boot.manifest", &file) != 0)
        return trust_refuse(TRUST_MANIFEST, TRUST_MISSING);
    uint64_t size = 0;
    int bad = query_file_size(file, &size) != 0 || size > MANIFEST_MAX_BYTES;
    if (!bad)
        bad = read_into(file, bytes, size) != 0;
    ((struct efi_file_protocol *)file)->close(file);
    if (bad)
        return trust_refuse(TRUST_MANIFEST, TRUST_SIZE);
    uint64_t began = ticks_now();
    struct trust_verdict verdict =
        manifest_verify(bytes, size, boot_keys, BOOT_KEY_SLOTS, LOADER_ARCHITECTURE, &manifest);
    ticks_verify += ticks_now() - began;
    if (verdict.reason != TRUST_OK)
        return trust_fail(verdict);
    serial_puts("LOADER trust manifest key=");
    serial_hex16(manifest.key_id);
    serial_field(" epoch=", manifest.epoch);
    serial_field(" policy=", manifest.policy);
    serial_puts("\n");
    if ((manifest.policy & POLICY_DEVELOPER) != 0)
        announce("LOADER developer-mode\n");
    return EFI_SUCCESS;
}

// The stored epoch (BOOT-TRUST.md section 6): a firmware variable under the
// loader's own vendor GUID (0100fc27-693e-4d12-ba37-b1056d938422), non-volatile and
// reachable from boot services only, so nothing that runs after
// ExitBootServices can read or lower it.
#define EFI_VARIABLE_NON_VOLATILE 0x1u
#define EFI_VARIABLE_BOOTSERVICE_ACCESS 0x2u
#define EPOCH_ATTRIBUTES (EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS)
static const uint8_t epoch_guid[16] = {0x27, 0xfc, 0x00, 0x01, 0x3e, 0x69, 0x12, 0x4d,
                                       0xba, 0x37, 0xb1, 0x05, 0x6d, 0x93, 0x84, 0x22};
static const efi_char16 epoch_name[] = {'B', 'o', 'o', 't', 'E', 'p', 'o', 'c', 'h', 0};
static int epoch_to_store;

static efi_status check_epoch(void)
{
    uint8_t bytes[sizeof(uint64_t) + 1];
    efi_uintn size = sizeof(bytes);
    uint32_t attributes = 0;
    uint64_t stored = 0;
    enum epoch_store state = EPOCH_STORE_UNREADABLE;
    efi_status status =
        gST->runtime_services->get_variable(epoch_name, epoch_guid, &attributes, &size, bytes);
    if (status == EFI_NOT_FOUND) {
        state = EPOCH_STORE_ABSENT;
    }
    else if (status == EFI_SUCCESS && size == sizeof(uint64_t) && attributes == EPOCH_ATTRIBUTES) {
        // A variable of another size or with other access is not ours.
        for (uint32_t i = 0; i < sizeof(uint64_t); i++)
            stored |= (uint64_t)bytes[i] << (8 * i);
        state = EPOCH_STORE_VALUE;
    }
    uint64_t floor = 0;
    enum epoch_verdict verdict =
        epoch_decide(manifest.key_id, manifest.epoch, BOOT_EPOCH, state, stored, &floor);
    serial_puts("LOADER trust epoch store=");
    serial_puts(state == EPOCH_STORE_VALUE    ? "value"
                : state == EPOCH_STORE_ABSENT ? "absent"
                                              : "unreadable");
    if (verdict != EPOCH_NO_STORE)
        serial_field(" floor=", floor);
    serial_puts("\n");
    if (verdict == EPOCH_NO_STORE)
        return trust_refuse(TRUST_EPOCH, TRUST_STORE);
    if (verdict == EPOCH_OLD)
        return trust_refuse(TRUST_EPOCH, TRUST_OLD);
    epoch_to_store = verdict == EPOCH_ACCEPT_AND_STORE;
    return EFI_SUCCESS;
}

// Called once every file is proved, before ExitBootServices: the machine
// remembers the epoch of a production chain before that chain runs.
static efi_status store_epoch(void)
{
    if (!epoch_to_store)
        return EFI_SUCCESS;
    uint8_t bytes[sizeof(uint64_t)];
    for (uint32_t i = 0; i < sizeof(bytes); i++)
        bytes[i] = (uint8_t)(manifest.epoch >> (8 * i));
    if (gST->runtime_services->set_variable(epoch_name, epoch_guid, EPOCH_ATTRIBUTES, sizeof(bytes),
                                            bytes) != EFI_SUCCESS)
        return trust_refuse(TRUST_EPOCH, TRUST_STORE);
    serial_field("LOADER trust epoch stored=", manifest.epoch);
    serial_puts("\n");
    return EFI_SUCCESS;
}

// 1 when the firmware says it verified this loader (UEFI 2.10 section 3.3,
// the SecureBoot global variable).
static uint32_t firmware_secure_boot(void)
{
    static const uint8_t global_guid[16] = {0x61, 0xdf, 0xe4, 0x8b, 0xca, 0x93, 0xd2, 0x11,
                                            0xaa, 0x0d, 0x00, 0xe0, 0x98, 0x03, 0x2b, 0x8c};
    static const efi_char16 name[] = {'S', 'e', 'c', 'u', 'r', 'e', 'B', 'o', 'o', 't', 0};
    uint8_t value = 0;
    efi_uintn size = sizeof(value);
    if (gST->runtime_services->get_variable(name, global_guid, 0, &size, &value) != EFI_SUCCESS)
        return 0;
    return size == 1 && value == 1;
}

// Opens the one file of an object the manifest names and compares its size
// with the signed one before a byte of it is read.
static efi_status open_object(struct efi_simple_file_system_protocol *sfs,
                              enum manifest_object object, enum trust_subject subject,
                              const char *path, void **file_out)
{
    if (open_file(sfs, path, file_out) != 0)
        return trust_refuse(subject, TRUST_MISSING);
    uint64_t size = 0;
    if (query_file_size(*file_out, &size) != 0 || size != manifest.objects[object].size) {
        ((struct efi_file_protocol *)*file_out)->close(*file_out);
        *file_out = 0;
        return trust_refuse(subject, TRUST_SIZE);
    }
    return EFI_SUCCESS;
}

// Compares an object, whole in memory, with its digest in the manifest.
static efi_status prove_object(enum manifest_object object, const void *data, uint64_t size)
{
    uint64_t began = ticks_now();
    struct trust_verdict verdict = manifest_object_check(&manifest, object, data, size);
    ticks_hash += ticks_now() - began;
    if (verdict.reason != TRUST_OK)
        return trust_fail(verdict);
    serial_puts("LOADER trust ok ");
    serial_puts(trust_subject_text(verdict.subject));
    serial_puts("\n");
    return EFI_SUCCESS;
}

// The RAM disk is proved where it was read, in the arena. Nothing has used
// those bytes; a RAM disk that is refused is cleared before the loader
// returns to the firmware.
static efi_status prove_ramdisk(void *data, uint64_t size)
{
    efi_status status = prove_object(MANIFEST_RAMDISK, data, size);
    if (status != EFI_SUCCESS)
        fill_bytes(data, 0, size);
    return status;
}

#define PAGE_MASK ((uint64_t)EFI_PAGE_SIZE - 1)

// What the loader says of a kernel that cannot run at a drawn address. The
// scripts that start a machine look for the first words (Boot/run-xnu.sh).
#define FIXED_KERNEL_REFUSAL                                                                       \
    "LOADER ERR slide fixed-kernel: this kernel cannot be moved (no relocation records, or kexts " \
    "without chained fixups); it starts only with policy bit 3, a fixed address\n"

// Cleared for a kernel that lies at a drawn address unless the policy is a
// developer's: the lines that would tell the address are then left out.
static int show_addresses = 1;

// The page-aligned span the image's segments cover.
static int image_span(const struct kernel_image *image, uint64_t *start_out, uint64_t *end_out)
{
    if (image->segment_count == 0)
        return -1;
    uint64_t page_start = UINT64_MAX;
    uint64_t page_end = 0;
    for (uint32_t i = 0; i < image->segment_count; i++) {
        const struct image_segment *seg = &image->segments[i];
        if (seg->paddr + seg->mem_size < seg->paddr ||
            seg->paddr + seg->mem_size > UINT64_MAX - PAGE_MASK)
            return -1;
        uint64_t start = seg->paddr & ~PAGE_MASK;
        uint64_t end = (seg->paddr + seg->mem_size + PAGE_MASK) & ~PAGE_MASK;
        if (start < page_start)
            page_start = start;
        if (end > page_end)
            page_end = end;
    }
    *start_out = page_start;
    *end_out = page_end;
    return 0;
}

/*
 * Where everything goes (Docs/BootArgs.md, "Placement").
 *
 * Direct: the firmware gives the loader the kernel's own pages and the image
 * and the arena are written where the kernel will find them. That is how the
 * ELF test kernels and the arm64 and riscv64 kernels are loaded.
 *
 * Staged: an x86_64 Mach-O kernel runs at the address it was linked for plus
 * the slide the loader chose (slide.h), and the firmware may still be using
 * part of that range for its own boot-services data. The loader then builds the image and the arena
 * in memory of its own and the hand-off code moves them into place once boot services are gone and
 * paging is off (handoff.S).
 */
struct boot_plan {
    struct kernel_image image;
    uint64_t image_start;
    uint64_t image_end;
    struct boot_arena arena;
    int staged;
    uint64_t stage; // staged: where [image_start, arena.end) is built
};

// The address to write to for something the kernel will read at `final`.
static void *staged_address(const struct boot_plan *plan, uint64_t final)
{
    if (plan->staged)
        return (void *)(uintptr_t)(final - plan->image_start + plan->stage);
    return (void *)(uintptr_t) final;
}

static void copy_segments(const struct boot_plan *plan, const uint8_t *data)
{
    fill_bytes(staged_address(plan, plan->image_start), 0, plan->image_end - plan->image_start);
    for (uint32_t i = 0; i < plan->image.segment_count; i++) {
        const struct image_segment *seg = &plan->image.segments[i];
        copy_bytes(staged_address(plan, seg->paddr), data + seg->file_offset, seg->file_size);
    }
}

// A copy of the firmware's memory map as it stands, in pool memory the caller
// frees. Nothing here outlives boot services.
static efi_status take_memory_map(struct firmware_memory_map *snap)
{
    for (int attempt = 0; attempt < 4; attempt++) {
        efi_uintn size = 0, key = 0, descriptor_size = 0;
        uint32_t version = 0;
        efi_status status = gBS->get_memory_map(&size, 0, &key, &descriptor_size, &version);
        if (status != EFI_BUFFER_TOO_SMALL || descriptor_size == 0)
            return EFI_LOAD_ERROR;
        // The pool allocation below may split a descriptor or two.
        size += 16 * descriptor_size;
        void *buf = 0;
        status = gBS->allocate_pool(EfiLoaderData, size, &buf);
        if (status != EFI_SUCCESS)
            return status;
        fill_bytes(snap, 0, sizeof(*snap));
        snap->buf = buf;
        snap->capacity = size;
        snap->fixed = 1;
        status = memory_map_read(gBS, snap);
        if (status == EFI_SUCCESS)
            return EFI_SUCCESS;
        gBS->free_pool(buf);
        if (status != EFI_BUFFER_TOO_SMALL)
            return status;
    }
    return EFI_BUFFER_TOO_SMALL;
}

/*
 * The memory map on serial, for whoever has to decide where a kernel can go
 * (X1): one line per run of adjacent descriptors with the same type and
 * attributes, at most MMAP_DUMP_LINES of them, and a closing line that
 * says how many descriptors and runs there were, so a truncated dump shows.
 */
#define MMAP_DUMP_LINES 192u

static void dump_memory_map(const struct firmware_memory_map *map)
{
    efi_uintn count = memory_map_count(map);
    uint32_t runs = 0;
    uint32_t printed = 0;
    for (efi_uintn i = 0; i < count;) {
        const struct efi_memory_descriptor *d = memory_map_at(map, i);
        uint64_t pages = d->number_of_pages;
        efi_uintn j = i + 1;
        for (; j < count; j++) {
            const struct efi_memory_descriptor *n = memory_map_at(map, j);
            if (n->type != d->type || n->attribute != d->attribute ||
                n->physical_start != d->physical_start + pages * EFI_PAGE_SIZE)
                break;
            pages += n->number_of_pages;
        }
        runs++;
        if (printed < MMAP_DUMP_LINES) {
            serial_puts("LOADER mmap type=");
            serial_hex16(d->type);
            serial_field(" start=", d->physical_start);
            serial_field(" pages=", pages);
            serial_field(" attr=", d->attribute);
            serial_puts("\n");
            printed++;
        }
        i = j;
    }
    serial_puts("LOADER mmap-end descriptors=");
    serial_hex16((uint32_t)count);
    serial_puts(" runs=");
    serial_hex16(runs);
    serial_puts(" printed=");
    serial_hex16(printed);
    serial_puts(" descriptor-size=");
    serial_hex16((uint32_t)map->descriptor_size);
    serial_puts("\n");
}

/*
 * The device tree (Docs/BootArgs.md, "Device tree"). XNU finds a node's
 * children through the "name" property and treats a node with no properties
 * as a leaf (Kernel/xnu/pexpert/gen/device_tree.c), so every node carries at
 * least that one; the builder adds it. Only facts the loader knows go in.
 *
 * The builder works in storage that is part of the loader image, so building
 * the tree allocates nothing and cannot disturb the memory the kernel is
 * about to be placed in. The hand-off arena is sized from the finished tree;
 * a tree that outgrows the storage is refused, never truncated.
 */
#define DT_STORAGE_WORDS (8192u + NVRAM_BANK_SIZE / 8u) // a tree, and the NVRAM image in it
#define DT_MAX_NODES 96u
static uint64_t dt_storage[DT_STORAGE_WORDS];

struct boot_tree {
    struct device_tree dt;
    int root;
    int options;
    int chosen;
    int memory_map;
    int runtime_services;
    int platform;
    const struct video_mode *video; // the firmware's framebuffer, or null
    int video_on_pci;               // a PCI device has its memory
    uint64_t panic_region;          // arm64: where a panic goes, or 0
};

// A blank CHRP v2 NVRAM bank for /chosen/nvram-proxy-data, for a machine
// whose variable store is not handed over in the tree. IONVRAM's CHRP
// handler parses the bank header and the common and system partitions from it
// (IONVRAMCHRPHandler.cpp:415), and without an image it would walk its
// variable regions from a null base. xnu checks each header's checksum and
// the adler32 over everything from the generation field to the bank's end.
#define CHRP_BANK_SIZE 0x2000u
#define CHRP_COMMON_SIZE 0x1000u
static uint8_t chrp_bank[CHRP_BANK_SIZE];

static void nvram_partition(uint8_t *p, uint16_t blocks, const char *name)
{
    uint16_t sum;
    uint32_t i;
    p[0] = 0x5a;
    p[1] = 0;
    p[2] = (uint8_t)blocks;
    p[3] = (uint8_t)(blocks >> 8);
    fill_bytes(p + 4, 0, 12);
    for (i = 0; name[i] != '\0' && i < 12; i++)
        p[4 + i] = (uint8_t)name[i];
    sum = p[0];
    for (i = 2; i < 16; i++)
        sum = (uint16_t)(sum + p[i]);
    while (sum > 0xff)
        sum = (uint16_t)((sum & 0xff) + (sum >> 8));
    p[1] = (uint8_t)sum;
}

static uint32_t adler32_checksum(const uint8_t *p, uint32_t length)
{
    uint32_t low = 1, high = 0, i;
    for (i = 0; i < length; i++) {
        low = (low + p[i]) % 65521u;
        high = (high + low) % 65521u;
    }
    return (high << 16) | low;
}

static void nvram_blank(void)
{
    const uint16_t bank_blocks = CHRP_BANK_SIZE / 16u;
    const uint16_t common_blocks = (uint16_t)((16u + CHRP_COMMON_SIZE) / 16u);
    const uint16_t system_blocks = (uint16_t)(bank_blocks - 2u - common_blocks);
    uint32_t adler;

    fill_bytes(chrp_bank, 0, sizeof(chrp_bank));
    nvram_partition(chrp_bank, 2u, "2nvram");
    nvram_partition(chrp_bank + 0x20, common_blocks, "2common");
    nvram_partition(chrp_bank + 0x20 + 16u + CHRP_COMMON_SIZE, system_blocks, "2system");
    chrp_bank[20] = 1; // generation
    adler = adler32_checksum(chrp_bank + 20, CHRP_BANK_SIZE - 20);
    chrp_bank[16] = (uint8_t)adler;
    chrp_bank[17] = (uint8_t)(adler >> 8);
    chrp_bank[18] = (uint8_t)(adler >> 16);
    chrp_bank[19] = (uint8_t)(adler >> 24);
}

// NVRAM geometry and contents for IONVRAM's CHRP handler (IONVRAM.cpp:1304
// reads these from /chosen). Open Firmware Macs pass them from boot; the
// blank bank gives the handler an empty variable store. On x86_64 the
// variables are the firmware's and the kernel reads them there
// (ACPIPlatform's EFINVRAM), so this store is only what xnu falls back to.
static int tree_nvram_blank(struct device_tree *dt, int chosen)
{
    nvram_blank();
    if (dt_u32(dt, chosen, "nvram-bank-size", CHRP_BANK_SIZE) != 0 ||
        dt_u32(dt, chosen, "nvram-bank-count", 1u) != 0 ||
        dt_u32(dt, chosen, "nvram-current-bank", 0u) != 0 ||
        dt_prop(dt, chosen, "nvram-proxy-data", chrp_bank, sizeof(chrp_bank)) != 0)
        return -1;
    return 0;
}

// What the kernel is told about the chain that started it (BOOT-TRUST.md
// section 8). xnu reads boot-manifest-hash (IOGetBootManifestHash); the
// boot-policy node is ours, and says plainly when the chain is a developer's
// or rests on test keys.
static int tree_trust(struct boot_tree *tree)
{
    struct device_tree *dt = &tree->dt;
    int node = dt_node(dt, tree->chosen, "boot-policy");
    if (dt_prop(dt, tree->chosen, "boot-manifest-hash", manifest.hash, sizeof(manifest.hash)) !=
            0 ||
        dt_u64(dt, node, "epoch", manifest.epoch) != 0 ||
        dt_u64(dt, node, "policy", manifest.policy) != 0 ||
        dt_u32(dt, node, "key-id", manifest.key_id) != 0 ||
        dt_prop(dt, node, "build-id", manifest.build_id, sizeof(manifest.build_id)) != 0 ||
        dt_u32(dt, node, "developer", (manifest.policy & POLICY_DEVELOPER) != 0) != 0 ||
        dt_u32(dt, node, "test-keys", (uint32_t)boot_key_is_test(manifest.key_id)) != 0 ||
        dt_u32(dt, node, "secure-boot", firmware_secure_boot()) != 0)
        return -1;
    return 0;
}

static int tree_begin(struct boot_tree *tree)
{
    dt_init(&tree->dt, dt_storage, sizeof(dt_storage), DT_MAX_NODES);
    tree->root = dt_root(&tree->dt, "/");
    tree->options = dt_node(&tree->dt, tree->root, "options");
    tree->chosen = dt_node(&tree->dt, tree->root, "chosen");
    tree->memory_map = -1;
    tree->runtime_services = -1;
    tree->platform = -1;
    tree->video_on_pci = 0;
    tree->panic_region = 0;
    if (tree->root < 0 || tree->options < 0 || tree->chosen < 0)
        return -1;
#if defined(__x86_64__)
    static const char compatible_acpi[] = "ACPI\0graphyx,vm";
    static const char compatible_plain[] = "graphyx,vm";
    int acpi = acpi_present(gST);
    if (dt_prop(&tree->dt, tree->root, "compatible", acpi ? compatible_acpi : compatible_plain,
                acpi ? sizeof(compatible_acpi) : sizeof(compatible_plain)) != 0)
        return -1;
#elif !defined(__aarch64__)
    // (arm64 names the root once it knows whether the firmware described an
    // VIRTBOARD machine: tree_arm64.)
    if (dt_string(&tree->dt, tree->root, "compatible", "graphyx,vm") != 0)
        return -1;
#endif
    if (dt_string(&tree->dt, tree->chosen, "boot-args", command_line) != 0)
        return -1;
#if !defined(__aarch64__)
    // (arm64 first finds out whether the board has a variable store: tree_arm64.)
    if (tree_nvram_blank(&tree->dt, tree->chosen) != 0)
        return -1;
#endif
    return 0;
}

#if defined(__aarch64__)
// EFI_DTB_TABLE_GUID b1b621d5-f19c-41a5-830b-d9152c69aae0, as stored.
static const uint8_t dtb_guid[16] = {0xd5, 0x21, 0xb6, 0xb1, 0x9c, 0xf1, 0xa5, 0x41,
                                     0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0};

static const void *firmware_dtb(void)
{
    const struct efi_configuration_table *tables = gST->configuration_table;
    efi_uintn count = tables != 0 ? gST->number_of_table_entries : 0;
    for (efi_uintn i = 0; i < count; i++) {
        uint32_t same = 1;
        for (uint32_t b = 0; b < 16; b++)
            same &= tables[i].guid[b] == dtb_guid[b];
        if (same)
            return tables[i].table;
    }
    return 0;
}

/*
 * The board's variable store for /chosen (Docs/design/platform-nvram.md,
 * section 6): a copy of the current bank of the flash, read while the
 * firmware still maps it, as iBoot hands over its NVRAM partition. A board
 * with no such flash gets the blank store, and its variables last one boot.
 */
static int tree_nvram_flash(struct device_tree *dt, int chosen, const struct arm64_platform *p)
{
    static uint8_t image[NVRAM_BANK_SIZE];
    uint8_t headers[NVRAM_BANK_COUNT][NVRAM_STORE_HEADER];
    struct nvram_store store;

    if (p->nvram_size == 0) {
        serial_puts("LOADER nvram none\n");
        return tree_nvram_blank(dt, chosen);
    }
    const uint8_t *banks = (const uint8_t *)(uintptr_t)p->nvram;
    for (uint32_t bank = 0; bank < NVRAM_BANK_COUNT; bank++)
        for (uint32_t i = 0; i < NVRAM_STORE_HEADER; i++)
            headers[bank][i] = banks[(uint64_t)bank * NVRAM_BANK_SIZE + i];
    nvram_choose(headers, &store);
    const uint32_t end =
        nvram_image(&store, banks + (uint64_t)store.current_bank * NVRAM_BANK_SIZE, image);
    serial_field("LOADER nvram banks=", p->nvram);
    serial_puts(store.fresh ? " store=fresh" : " store=bank");
    if (!store.fresh)
        serial_hex16(store.current_bank);
    if (end != NVRAM_BANK_SIZE)
        serial_field(" cut=", end);
    serial_puts("\n");
    return adt_nvram(dt, chosen, store.current_bank, image);
}

/*
 * The VIRTBOARD Apple device tree (design-arm64-board.md 4.3) when the firmware
 * publishes QEMU virt's FDT (it does with -machine virt,acpi=off). Without
 * one the tree keeps the minimal shape the arm64 test kernels check.
 * *virtboard says which was built. kernel_base is the kernel's lowest address.
 */
static int tree_arm64(struct boot_tree *tree, uint64_t kernel_base, int *virtboard)
{
    struct device_tree *dt = &tree->dt;
    const void *blob = firmware_dtb();
    *virtboard = 0;
    if (blob == 0) {
        serial_puts("LOADER fdt none\n");
        if (tree_nvram_blank(dt, tree->chosen) != 0)
            return -1;
        return dt_string(dt, tree->root, "compatible", "graphyx,vm");
    }
    struct fdt fdt;
    // The table holds the blob and nothing says how big it may be; the
    // header's totalsize bounds every read, so 16 MiB is only a ceiling.
    if (fdt_open(&fdt, blob, 16ull << 20) != 0) {
        serial_puts("LOADER ERR fdt header\n");
        return -1;
    }
    static struct arm64_platform platform;
    uint64_t mpidr = 0;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    int err = arm64_platform_from_fdt(&fdt, mpidr, &platform);
    if (err != ARM64_FDT_OK) {
        serial_puts("LOADER ERR fdt platform=");
        serial_hex16((uint32_t)err);
        serial_puts("\n");
        return -1;
    }
    cpu_arm64_probe(gBS, kernel_base, &platform);
    // Four independent draws fill the 256 bytes arm64 xnu asks for. Each
    // must find a firmware or CPU source, as the one x86_64 draw must: a
    // failed draw leaves its 64 bytes zero, and QEMU's /chosen rng-seed only
    // covers the first 32 bytes, so it is mixed in but never stands in for
    // a draw.
    static uint8_t seed[ADT_SEED_LENGTH];
    uint32_t sources = 0;
    int draw_failed = 0;
    for (uint32_t at = 0; at < ADT_SEED_LENGTH; at += RANDOM_SEED_LENGTH) {
        uint32_t draw = random_seed(gBS, seed + at);
        if (draw == 0)
            draw_failed = 1;
        sources |= draw;
    }
    for (uint32_t i = 0; i < platform.fdt_seed_len; i++)
        seed[i] ^= platform.fdt_seed[i];
    if (platform.fdt_seed_len != 0)
        sources |= 0x100u; // QEMU's /chosen rng-seed, mixed in
    serial_puts("LOADER random-seed sources=");
    serial_hex16(sources);
    serial_puts("\n");
    if (draw_failed) {
        serial_puts("LOADER ERR random-seed\n");
        return -1;
    }
    uint64_t cntfrq = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(cntfrq));
    // Both come from the signed policy, never from the command line
    // (ADR-813): strict unless the manifest says otherwise.
    int debug_enabled = (manifest.policy & POLICY_KERNEL_DEBUG) != 0;
    int unsealed_root = (manifest.policy & POLICY_UNSEALED_ROOT) != 0;
    int have_mask = (manifest.policy & POLICY_INTEGRITY_MASK) != 0;
    int result = adt_arm64_build(dt, tree->root, tree->chosen, &platform, (uint32_t)cntfrq, seed,
                                 debug_enabled, unsealed_root, have_mask, manifest.policy >> 32);
    // The tree holds the seed now; the working copies are cleared.
    cc_clear(sizeof(seed), seed);
    cc_clear(sizeof(platform.fdt_seed), platform.fdt_seed);
    if (result != 0)
        return -1;
    tree->video_on_pci = tree->video != 0 && pci_host_has(&platform.pci, tree->video->base);
    if (tree_nvram_flash(dt, tree->chosen, &platform) != 0)
        return -1;
    const uint64_t kernel_page = 0x4000;
    // Without this region arm64 xnu has nowhere to write a panic, and its
    // report of one fails in turn, again and again (ADR-615). The kernel looks
    // at the memory before it clears it.
    if (gBS->allocate_pages(EFI_ALLOCATE_ANY_PAGES, EfiReservedMemoryType,
                            EFI_SIZE_TO_PAGES(ADT_PANIC_LOG_SIZE + kernel_page),
                            &tree->panic_region) != EFI_SUCCESS) {
        serial_puts("LOADER ERR panic region\n");
        return -1;
    }
    tree->panic_region = (tree->panic_region + kernel_page - 1) & ~(kernel_page - 1);
    fill_bytes((void *)(uintptr_t)tree->panic_region, 0, ADT_PANIC_LOG_SIZE);
    if (adt_panic_region(dt, tree->root, tree->chosen, tree->panic_region) != 0)
        return -1;
    // /chosen/memory-map: {physical address, length} as two 64-bit words
    // (DTMemoryMapRange); filled in once the arena is laid out.
    static const uint64_t no_range[2] = {0, 0};
    tree->memory_map = dt_node(dt, tree->chosen, "memory-map");
    if (tree->memory_map < 0 ||
        dt_prop(dt, tree->memory_map, "DeviceTree", no_range, sizeof(no_range)) != 0)
        return -1;
    serial_field("LOADER adt virtboard soc-base=", platform.soc_base);
    serial_field(" gicd=", platform.gicd);
    serial_field(" uart=", platform.uart);
    serial_field(" cntfrq=", cntfrq);
    serial_puts(debug_enabled ? " debug-enabled=1\n" : " debug-enabled=0\n");
    *virtboard = 1;
    return 0;
}
#endif

static int tree_cpus(struct boot_tree *tree)
{
#if defined(__x86_64__)
    // XNU takes the processors from the MADT and has no use for a firmware DT.
    (void)tree;
    return 0;
#else
    int cpus = dt_node(&tree->dt, tree->root, "cpus");
    int cpu = dt_node(&tree->dt, cpus, "cpu@0");
    if (cpus < 0 || cpu < 0)
        return -1;
    if (dt_u32(&tree->dt, cpu, "reg", 0) != 0 ||
        dt_string(&tree->dt, cpu, "device_type", "cpu") != 0)
        return -1;
    return 0;
#endif
}

#if defined(__x86_64__)
/*
 * What the loader has to read from the firmware while boot services still
 * run, for the x86_64 tree: the firmware's identity, its configuration tables
 * (ACPI, SMBIOS and the rest), a random seed, and the plan for measuring the
 * time-stamp counter.
 */
#define MAX_CONFIG_TABLES 32u
#define VENDOR_CHARS 64u

struct firmware_info {
    efi_char16 vendor[VENDOR_CHARS];
    uint32_t vendor_bytes; // with the terminating NUL
    uint32_t revision;
    uint32_t table_count;
    struct efi_configuration_table tables[MAX_CONFIG_TABLES];
    uint8_t seed[RANDOM_SEED_LENGTH];
    uint64_t initial_tsc;
    struct tsc_plan tsc;
};

static void firmware_read(struct firmware_info *fw)
{
    uint32_t n = 0;
    if (gST->firmware_vendor != 0)
        for (; n + 1 < VENDOR_CHARS && gST->firmware_vendor[n] != 0; n++)
            fw->vendor[n] = gST->firmware_vendor[n];
    fw->vendor[n] = 0;
    fw->vendor_bytes = (n + 1) * (uint32_t)sizeof(efi_char16);
    fw->revision = gST->firmware_revision;

    const struct efi_configuration_table *tables = gST->configuration_table;
    efi_uintn count = tables != 0 ? gST->number_of_table_entries : 0;
    fw->table_count = 0;
    for (efi_uintn i = 0; i < count && fw->table_count < MAX_CONFIG_TABLES; i++)
        fw->tables[fw->table_count++] = tables[i];
    serial_puts("LOADER firmware revision=");
    serial_hex16(fw->revision);
    serial_puts(" tables=");
    serial_hex16((uint32_t)count);
    serial_puts(" recorded=");
    serial_hex16(fw->table_count);
    serial_puts("\n");
}

// A GUID the way the registry writes it: three little-endian fields, then
// eight bytes in order.
static void guid_string(const uint8_t *guid, char *out)
{
    static const char digits[] = "0123456789ABCDEF";
    static const uint8_t order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    uint32_t o = 0;
    for (uint32_t i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            out[o++] = '-';
        out[o++] = digits[guid[order[i]] >> 4];
        out[o++] = digits[guid[order[i]] & 0xf];
    }
    out[o] = '\0';
}

// The names boot loaders for XNU give the tables an operating system looks
// for first.
static const char *table_alias(const char *guid)
{
    static const char *const known[][2] = {
        {"8868E871-E4F1-11D3-BC22-0080C73C8881", "ACPI_20"},
        {"EB9D2D30-2D88-11D3-9A16-0090273FC14D", "ACPI"},
        {"EB9D2D31-2D88-11D3-9A16-0090273FC14D", "SMBIOS"},
        {"F2FD1544-9794-4A2C-992E-E5BBCF20E394", "SMBIOS3"},
    };
    for (uint32_t i = 0; i < sizeof(known) / sizeof(known[0]); i++)
        if (streq(guid, known[i][0]))
            return known[i][1];
    return 0;
}

/*
 * A node for each PCI host bridge (ADR-201). MCFG says where configuration
 * space is and each EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL which buses and windows
 * are its own; the windows are otherwise only in AML. A bridge of another
 * segment than MCFG's window is left out.
 */
static int tree_pci(struct boot_tree *tree)
{
    struct pci_window window = {0, 0, 0};
    efi_handle *handles = 0;
    efi_uintn count = 0;
    int result = 0;

    if (acpi_pci_window(gST, &window) == 0 ||
        gBS->locate_handle_buffer(EFI_LOCATE_BY_PROTOCOL, EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_GUID, 0,
                                  &count, &handles) != EFI_SUCCESS) {
        serial_puts("LOADER pci-hosts none\n");
        return 0;
    }
    if (count > PCI_MAX_HOSTS) {
        serial_field("LOADER ERR pci-hosts count=", count);
        serial_puts("\n");
        count = PCI_MAX_HOSTS;
    }
    for (efi_uintn i = 0; i < count && result == 0; i++) {
        struct efi_pci_root_bridge_io_protocol *io = 0;
        void *resources = 0;
        static struct pci_host host;
        fill_bytes(&host, 0, sizeof(host));
        if (gBS->handle_protocol(handles[i], EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_GUID, (void **)&io) !=
                EFI_SUCCESS ||
            io->configuration(io, &resources) != EFI_SUCCESS || resources == 0 ||
            pci_from_resources(resources, PCI_RESOURCES_MAX, &host) != 0 ||
            io->segment_number != 0 || host.bus_start < window.start_bus ||
            host.bus_end > window.end_bus) {
            serial_puts("LOADER ERR pci-host resources\n");
            continue;
        }
        // MCFG's address is bus 0's, whatever bus its window starts at (PCI
        // Firmware Specification 3.3, 4.1.2).
        host.ecam = window.base + ((uint64_t)host.bus_start << 20);
        host.ecam_size = (uint64_t)(host.bus_end - host.bus_start + 1) << 20;
        result = pci_host_node(&tree->dt, tree->root, &host);
        if (tree->video != 0 && pci_host_has(&host, tree->video->base))
            tree->video_on_pci = 1;
        serial_field("LOADER pci-host ecam=", host.ecam);
        serial_field(" size=", host.ecam_size);
        serial_puts("\n");
        for (uint32_t w = 0; w < host.window_count; w++) {
            serial_field("LOADER pci-window space=", host.windows[w].space);
            serial_field(" cpu=", host.windows[w].cpu);
            serial_field(" size=", host.windows[w].size);
            serial_puts("\n");
        }
    }
    gBS->free_pool(handles);
    return result;
}

static int tree_x86_64(struct boot_tree *tree, const struct firmware_info *fw)
{
    struct device_tree *dt = &tree->dt;

    if (dt_prop(dt, tree->chosen, "random-seed", fw->seed, RANDOM_SEED_LENGTH) != 0)
        return -1;
    // /chosen/memory-map: one property per range of loader memory, {physical
    // address, length}: RAMDisk and TrustCache are filled in once the arena is
    // laid out. There is no DeviceTree entry (ADR-165): IODeviceTreeAlloc reads
    // it as two vm_offset_t (iokit/Kernel/IODeviceTreeSupport.cpp:124) but
    // accepts only an 8-byte property (:189-192), so on x86_64 it took
    // {paddr | size << 32, the next property's bytes} and ml_static_mfree freed
    // live kernel memory. Without the entry xnu keeps the flattened tree, which
    // load_static_trust_cache reads; the tree's arena pages are never reused.
    tree->memory_map = dt_node(dt, tree->chosen, "memory-map");
    if (tree->memory_map < 0)
        return -1;

    int efi = dt_node(dt, tree->root, "efi");
    if (efi < 0 || dt_prop(dt, efi, "firmware-vendor", fw->vendor, fw->vendor_bytes) != 0 ||
        dt_u32(dt, efi, "firmware-revision", fw->revision) != 0 ||
        dt_string(dt, efi, "firmware-abi", "EFI64") != 0)
        return -1;
    // The runtime services table's virtual address exists only after
    // SetVirtualAddressMap.
    tree->runtime_services = dt_node(dt, efi, "runtime-services");
    if (tree->runtime_services < 0 || dt_u64(dt, tree->runtime_services, "table", 0) != 0)
        return -1;

    int tables = dt_node(dt, efi, "configuration-table");
    if (tables < 0)
        return -1;
    for (uint32_t i = 0; i < fw->table_count; i++) {
        char name[40];
        guid_string(fw->tables[i].guid, name);
        int node = dt_node(dt, tables, name);
        if (node < 0 || dt_prop(dt, node, "guid", fw->tables[i].guid, 16) != 0 ||
            dt_u64(dt, node, "table", (uint64_t)(uintptr_t)fw->tables[i].table) != 0)
            return -1;
        const char *alias = table_alias(name);
        if (alias != 0 && dt_string(dt, node, "alias", alias) != 0)
            return -1;
    }

    // /efi/platform: the two frequencies are measured after ExitBootServices.
    tree->platform = dt_node(dt, efi, "platform");
    if (tree->platform < 0 || dt_u64(dt, tree->platform, "FSBFrequency", 0) != 0 ||
        dt_u64(dt, tree->platform, "TSCFrequency", 0) != 0 ||
        dt_u64(dt, tree->platform, "InitialTSC", fw->initial_tsc) != 0)
        return -1;
    if (fw->tsc.art_hz != 0 && dt_u64(dt, tree->platform, "ARTFrequency", fw->tsc.art_hz) != 0)
        return -1;
    return tree_pci(tree);
}

static void cpu_report(void)
{
    uint32_t a, b, c, d;
    char vendor[13];
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    uint32_t max_leaf = a;
    uint32_t words[3] = {b, d, c};
    for (uint32_t i = 0; i < 12; i++)
        vendor[i] = (char)(words[i / 4] >> (8 * (i % 4)));
    vendor[12] = '\0';
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    serial_puts("LOADER cpu vendor=");
    serial_puts(vendor);
    serial_puts(" signature=");
    serial_hex16(a);
    serial_puts(" max-leaf=");
    serial_hex16(max_leaf);
    serial_puts(" hypervisor=");
    serial_hex16((c >> 31) & 1);
    serial_puts("\n");
}

/*
 * XNU builds its first page tables in the memory straight above
 * kaddr + ksize before it has read the memory map (osfmk/i386/i386_init.c,
 * Idle_PTs_init and physmap_init: 506 pages, a few for the double map, and
 * one or two for every gigabyte of physical address space). The loader does
 * not own that memory, but it checks that the firmware keeps nothing there
 * for good.
 */
#define XNU_BOOTSTRAP_PAGES 1024u

static uint64_t bootstrap_bytes(const struct firmware_memory_map *map)
{
    uint64_t gigabytes = (physical_memory_top(map) >> 30) + 1;
    return (XNU_BOOTSTRAP_PAGES + 2 * gigabytes) * EFI_PAGE_SIZE;
}

static void placement_report(const char *what, const struct boot_plan *plan,
                             const struct kernel_placement *place)
{
    static const char *const kinds[] = {"free", "reclaim", "blocked"};
    serial_puts(what);
    serial_puts(kinds[place->kind]);
    serial_field(" start=", plan->image_start);
    serial_field(" end=", plan->arena.end);
    if (place->kind == PLACEMENT_BLOCKED) {
        serial_field(" at=", place->blocked_at);
        serial_puts(" type=");
        serial_hex16(place->blocked_type);
    }
    else {
        serial_field(" free-pages=", place->free_pages);
        serial_field(" reclaim-pages=", place->reclaim_pages);
    }
    serial_puts("\n");
}

// Takes the free pages of [start, end) from the firmware, so nothing it
// allocates from here on can land in the kernel's range.
static efi_status reserve_free(const struct firmware_memory_map *snap, uint64_t start, uint64_t end)
{
    for (efi_uintn i = 0; i < memory_map_count(snap); i++) {
        const struct efi_memory_descriptor *d = memory_map_at(snap, i);
        if (d->type != EfiConventionalMemory)
            continue;
        uint64_t lo = d->physical_start;
        uint64_t hi = lo + d->number_of_pages * EFI_PAGE_SIZE;
        if (lo < start)
            lo = start;
        if (hi > end)
            hi = end;
        if (lo >= hi)
            continue;
        uint64_t addr = lo;
        efi_status status = gBS->allocate_pages(EFI_ALLOCATE_ADDRESS, EfiLoaderData,
                                                (hi - lo) / EFI_PAGE_SIZE, &addr);
        if (status != EFI_SUCCESS)
            return status;
    }
    return EFI_SUCCESS;
}

extern const uint8_t enter_kernel32[];
extern const uint8_t handoff32_end[];

// handoff.S: one record of the list the hand-off code works through.
struct range_move {
    uint32_t dst;
    uint32_t src;
    uint32_t length;
    uint32_t zero;
};
typedef void (*handoff32_fn)(uint64_t entry, uint64_t bootargs, uint64_t base, uint64_t moves);
#define HANDOFF_MOVES_OFFSET 2048u

// The 64-to-32-bit switch runs in compatibility mode, where only the low
// 32 bits of an address exist, and the firmware may have loaded this image
// above 4 GB; so the switch runs from its own copy on a page below 4 GB. The
// second half of the page holds the move list.
static efi_status place_handoff32(uint64_t *page_out)
{
    uint64_t size = (uint64_t)(handoff32_end - enter_kernel32);
    if (size > HANDOFF_MOVES_OFFSET)
        return EFI_BAD_BUFFER_SIZE;
    uint64_t page = BELOW_4G;
    efi_status status = gBS->allocate_pages(EFI_ALLOCATE_MAX_ADDRESS, EfiLoaderCode, 1, &page);
    if (status != EFI_SUCCESS)
        return status;
    fill_bytes((void *)page, 0, EFI_PAGE_SIZE);
    copy_bytes((void *)page, enter_kernel32, size);
    *page_out = page;
    return EFI_SUCCESS;
}

static int ranges_overlap(uint64_t a, uint64_t a_end, uint64_t b, uint64_t b_end)
{
    return a < b_end && b < a_end;
}

/*
 * Staged placement, before ExitBootServices: refuse a range the firmware
 * keeps, take what is free in it, and only then allocate the stage and the
 * hand-off page, which the firmware therefore cannot put inside the range.
 */
static efi_status stage_kernel(struct boot_plan *plan, const struct firmware_memory_map *snap,
                               uint64_t *handoff32)
{
    struct kernel_placement place;
    placement_check(snap, plan->image_start, plan->arena.end + bootstrap_bytes(snap), &place);
    if (place.kind == PLACEMENT_BLOCKED) {
        placement_report("LOADER ERR placement ", plan, &place);
        return EFI_LOAD_ERROR;
    }
    if (show_addresses)
        placement_report("LOADER placement ", plan, &place);
    efi_status status = reserve_free(snap, plan->image_start, plan->arena.end);
    if (status != EFI_SUCCESS)
        return status;

    uint64_t bytes = plan->arena.end - plan->image_start;
    uint64_t stage = BELOW_4G;
    status = gBS->allocate_pages(EFI_ALLOCATE_MAX_ADDRESS, EfiLoaderData, EFI_SIZE_TO_PAGES(bytes),
                                 &stage);
    if (status != EFI_SUCCESS)
        return status;
    status = place_handoff32(handoff32);
    if (status != EFI_SUCCESS)
        return status;
    if (ranges_overlap(stage, stage + bytes, plan->image_start, plan->arena.end) ||
        ranges_overlap(*handoff32, *handoff32 + EFI_PAGE_SIZE, plan->image_start, plan->arena.end))
        return EFI_LOAD_ERROR;
    plan->stage = stage;
    serial_field("LOADER stage=", stage);
    serial_field(" bytes=", bytes);
    serial_puts("\n");
    return EFI_SUCCESS;
}

/*
 * After ExitBootServices, for a kernel entered the way XNU is: give the
 * firmware's runtime regions their place in the kernel's address space and
 * tell the firmware (runtime.h). Fills the fields of boot_args that describe
 * the result. Nothing may call a runtime service through the system table
 * after this; the kernel does, through the new addresses.
 */
static int runtime_handoff(const struct boot_plan *plan, struct firmware_memory_map *map,
                           struct xnu_boot_args *ba, struct boot_tree *tree)
{
    struct runtime_window window = {
        .phys = plan->arena.runtime,
        .pages = plan->arena.runtime_pages,
        .virt = KERNEL_BASE_X86_64 + plan->arena.runtime,
    };
    if (runtime_assign(map, &window) != 0) {
        serial_field("LOADER ERR runtime-window pages=", window.pages);
        serial_field(" needed=", count_runtime_pages(map));
        serial_puts("\n");
        return -1;
    }
    // The firmware rewrites the system table's pointers during the call, so
    // the addresses the kernel needs are worked out first.
    struct efi_runtime_services *rt = gST->runtime_services;
    uint64_t cfg_physical = (uint64_t)(uintptr_t)gST->configuration_table;
    uint64_t cfg_count = gST->number_of_table_entries;
    uint64_t system_table = runtime_virtual(map, (uint64_t)(uintptr_t)gST);
    uint64_t runtime_table = runtime_virtual(map, (uint64_t)(uintptr_t)rt);
    if (system_table == 0 || runtime_table == 0) {
        serial_field("LOADER ERR runtime-tables system=", (uint64_t)(uintptr_t)gST);
        serial_field(" runtime=", (uint64_t)(uintptr_t)rt);
        serial_puts("\n");
        return -1;
    }
    // Read before the firmware moves its pointers; the table itself stays
    // where it is.
    const struct efi_memory_attributes_table *attributes = runtime_attributes(
        (const struct efi_configuration_table *)(uintptr_t)cfg_physical, (efi_uintn)cfg_count);
    efi_status status = apply_virtual_address_map(rt, map);
    if (status != EFI_SUCCESS) {
        boot_fail("set-virtual-address-map", status);
        return -1;
    }
    // The kernel maps runtime code so that it cannot be written: give it the
    // firmware's code and data apart, or no runtime services (runtime.h).
    uint64_t code_pages = 0, data_pages = 0;
    // What the firmware says of its runtime pages, for the log: the split
    // below goes by it.
    const struct efi_memory_descriptor *entry;
    for (uint32_t i = 0; i < 64 && (entry = runtime_attributes_entry(attributes, i)) != 0; i++) {
        serial_puts("LOADER mat type=");
        serial_hex16(entry->type);
        serial_field(" start=", entry->physical_start);
        serial_field(" pages=", entry->number_of_pages);
        serial_field(" attr=", entry->attribute);
        serial_puts("\n");
    }
    // efi-runtime=0 in the boot arguments: the firmware is not to be called
    // once the kernel runs, whatever it says of its pages.
    const int refused = boot_args_have("efi-runtime=0");
    enum runtime_split_result split = RUNTIME_SPLIT_NO_TABLE;
    if (!refused)
        split = runtime_split(map, attributes, &code_pages, &data_pages);
    if (refused) {
        serial_puts("LOADER runtime services withheld: efi-runtime=0\n");
        runtime_withhold(gST);
        runtime_table = 0;
    }
    else if (split == RUNTIME_SPLIT_OK) {
        serial_puts("LOADER rt-split entries=");
        serial_hex16(attributes->number_of_entries);
        serial_field(" code-pages=", code_pages);
        serial_field(" data-pages=", data_pages);
        serial_puts("\n");
    }
    else {
        serial_puts("LOADER WARN runtime services withheld: the firmware does not say which "
                    "pages of its runtime code are written, reason=");
        serial_hex16((uint32_t)split);
        serial_puts("\n");
        runtime_withhold(gST);
        runtime_table = 0;
    }
    // R1 (Docs/design/w2d/design-platform-kexts.md 9): XNU counts the MADT
    // processors before efi_init maps the runtime regions, reading the system
    // table and configuration table through the static map at the low 32 bits
    // of their new addresses. Put the post-SVAM tables at the physical pages
    // those addresses name so that read finds them.
    uint64_t window_bytes = (uint64_t)window.pages * EFI_PAGE_SIZE;
    uint64_t est_pa = 0;
    uint64_t est_size = sizeof(*gST);
    if (static_map_physical(system_table, est_size, &est_pa) != 0 || est_pa < window.phys ||
        est_pa + est_size > window.phys + window_bytes) {
        boot_fail("runtime-table-window", EFI_BAD_BUFFER_SIZE);
        return -1;
    }
    copy_bytes(staged_address(plan, est_pa), gST, est_size);
    uint64_t cfg = (uint64_t)(uintptr_t)gST->configuration_table;
    if (cfg >= KERNEL_BASE_X86_64) {
        uint64_t cfg_pa = 0;
        uint64_t cfg_size = cfg_count * sizeof(struct efi_configuration_table);
        if (static_map_physical(cfg, cfg_size, &cfg_pa) != 0 || cfg_pa < window.phys ||
            cfg_pa + cfg_size > window.phys + window_bytes) {
            boot_fail("runtime-cfg-window", EFI_BAD_BUFFER_SIZE);
            return -1;
        }
        copy_bytes(staged_address(plan, cfg_pa), (const void *)(uintptr_t)cfg_physical, cfg_size);
    }
    for (efi_uintn i = 0; i < memory_map_count(map); i++) {
        const struct efi_memory_descriptor *d = memory_map_at(map, i);
        if ((d->attribute & EFI_MEMORY_RUNTIME) == 0)
            continue;
        serial_puts("LOADER rt type=");
        serial_hex16(d->type);
        serial_field(" phys=", d->physical_start);
        serial_field(" pages=", d->number_of_pages);
        serial_field(" virt=", d->virtual_start);
        serial_puts("\n");
    }
    serial_puts("LOADER svam-ok regions=");
    serial_hex16(window.regions);
    serial_field(" pages=", window.used);
    serial_field(" window=", window.virt);
    serial_field(" window-pages=", window.pages);
    serial_field(" system-table=", system_table);
    serial_field(" runtime-services=", runtime_table);
    serial_puts("\n");

    ba->efiRuntimeServicesPageStart = (uint32_t)(window.phys / EFI_PAGE_SIZE);
    ba->efiRuntimeServicesPageCount = (uint32_t)window.pages;
    ba->efiRuntimeServicesVirtualPageStart = window.virt / EFI_PAGE_SIZE;
    // XNU reads this through its static map (address | KERNEL_BASE), so the
    // field carries the low half of the table's new virtual address.
    ba->efiSystemTable = (uint32_t)system_table;
    if (dt_set_u64(&tree->dt, tree->runtime_services, "table", runtime_table) != 0)
        return -1;
    return 0;
}

// Runtime regions the firmware adds between the snapshot and the final map.
#define RUNTIME_SLACK_PAGES 64u
#endif

// Descriptors the loader's own allocations may add between the snapshot the
// arena is sized from and the map ExitBootServices accepts.
#define MAP_SLACK_DESCRIPTORS 64u

static int parse_any(const uint8_t *data, uint64_t size, struct kernel_image *image)
{
    if (parse_elf(data, size, image) == 0)
        return 0;
    return parse_macho(data, size, image);
}

// The part of boot_args that does not depend on the final memory map.
static void boot_args_begin(const struct boot_plan *plan, const struct video_mode *video,
                            struct xnu_boot_args *ba)
{
    ba->Version = BOOT_ARGS_VERSION;
    ba->Revision = BOOT_ARGS_REVISION;
    for (uint32_t i = 0; i < sizeof(command_line) && i < COMMAND_LINE_LENGTH; i++)
        ba->CommandLine[i] = command_line[i];
#if defined(__aarch64__)
    ba->physBase = plan->image.base_paddr;
    // Where the kernel runs: the address it was linked for plus the slide.
    ba->virtBase = plan->image.base_vaddr + plan->image.slide;
    // A whole 16 KiB kernel page past the arena (efi_main sizes it so).
    ba->topOfKernelData = plan->arena.end;
#else
    ba->efiMode = BOOT_ARGS_EFIMODE64;
    // System integrity protection is fully on unless the signed policy
    // relaxes it (bsd/kern/kern_csr.c reads csrActiveConfig only with the
    // flag); nothing on the command line does (ADR-813).
    if ((manifest.policy & (POLICY_UNSEALED_ROOT | POLICY_INTEGRITY_MASK)) != 0) {
        ba->flags |= BOOT_ARGS_FLAG_CSR_ACTIVE_CONFIG;
        if ((manifest.policy & POLICY_INTEGRITY_MASK) != 0)
            ba->csrActiveConfig = (uint32_t)(manifest.policy >> 32);
        if ((manifest.policy & POLICY_UNSEALED_ROOT) != 0)
            ba->csrActiveConfig |= CSR_ALLOW_UNAUTHENTICATED_ROOT;
    }
    // kaddr is the lowest segment's physical address and ksize reaches the end
    // of the arena, so XNU's first free page is the one after the loader's
    // last (BUG-25). kslide is how far the image lies from where it was
    // linked; xnu checks it against kaddr (i386_vm_init.c).
    ba->kslide = (uint32_t)plan->image.slide;
    ba->kaddr = (uint32_t)plan->image.base_paddr;
    ba->ksize = (uint32_t)(plan->arena.end - plan->image.base_paddr);
    // A kernel collection names its own header region so xnu can read the
    // prelink info from the mapped collection; a bare kernel has none.
    if (plan->image.from_fileset)
        ba->KC_hdrs_vaddr = plan->image.kc_hdrs_paddr;
    ba->bootMemStart = plan->arena.base;
    ba->bootMemSize = plan->arena.end - plan->arena.base;
    // Until SetVirtualAddressMap says otherwise the table is where the
    // firmware built it; the field cannot name a table above 4 GB and stays
    // zero then.
    uint32_t system_table = 0;
    if (phys32((uint64_t)(uintptr_t)gST, &system_table) == 0)
        ba->efiSystemTable = system_table;
    // S04: the PCI configuration window is the ECAM range the firmware's ACPI
    // MCFG table describes; a firmware that describes none leaves it zero.
    struct pci_window pci = {0, 0, 0};
    if (acpi_pci_window(gST, &pci) != 0) {
        ba->pciConfigSpaceBaseAddress = pci.base;
        ba->pciConfigSpaceStartBusNumber = pci.start_bus;
        ba->pciConfigSpaceEndBusNumber = pci.end_bus;
    }
    serial_puts("LOADER pci ");
    serial_hex64(pci.base);
    serial_puts(" ");
    serial_hex16(pci.start_bus);
    serial_puts(" ");
    serial_hex16(pci.end_bus);
    serial_puts("\n");
#endif
    // S04: boot_args.Video is the firmware's GOP mode.
    if (video != 0)
        video_boot_args(video, ba);
}

efi_status efi_main(efi_handle image_handle, struct efi_system_table *system_table)
{
#if defined(__x86_64__)
    static struct firmware_info fw;
    // As early as the loader can read it: XNU counts time from this value
    // (osfmk/i386/tsc.c, tsc_at_boot).
    fw.initial_tsc = read_tsc();
#endif
    gST = system_table;
    gBS = system_table->boot_services;

    serial_init();
    serial_puts("LOADER start\n");
    gBS->set_watchdog_timer(0, 0, 0, 0);

    struct efi_loaded_image_protocol *loaded = 0;
    if (gBS->handle_protocol(image_handle, EFI_LOADED_IMAGE_PROTOCOL_GUID, (void **)&loaded) !=
        EFI_SUCCESS) {
        boot_fail("loaded-image", EFI_NOT_FOUND);
        return EFI_LOAD_ERROR;
    }

    struct efi_simple_file_system_protocol *sfs = 0;
    if (gBS->handle_protocol(loaded->device_handle, EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID,
                             (void **)&sfs) != EFI_SUCCESS) {
        boot_fail("filesystem", EFI_NOT_FOUND);
        return EFI_LOAD_ERROR;
    }
    efi_status trust = load_manifest(sfs);
    if (trust != EFI_SUCCESS)
        return trust;
    trust = check_epoch();
    if (trust != EFI_SUCCESS)
        return trust;
    if (set_command_line(sfs, loaded) != 0)
        return trust_refuse(TRUST_COMMAND_LINE, TRUST_NOT_ALLOWED);

    // The kernel has one name, whatever its format.
    static const char kernel_path[] = "\\system\\kernelcache";
    void *file = 0;
    trust = open_object(sfs, MANIFEST_KERNEL, TRUST_KERNEL, kernel_path, &file);
    if (trust != EFI_SUCCESS)
        return trust;
    serial_puts("LOADER kernel ");
    serial_puts(kernel_path);
    serial_puts("\n");

    uint8_t *data = 0;
    uint64_t size = 0;
    uint64_t read_began = ticks_now();
    int read_status = read_all(file, &data, &size);
    ticks_read += ticks_now() - read_began;
    ((struct efi_file_protocol *)file)->close(file);
    if (read_status != 0) {
        boot_fail("read", EFI_LOAD_ERROR);
        return EFI_LOAD_ERROR;
    }
    // Proved before it is parsed.
    trust = prove_object(MANIFEST_KERNEL, data, size);
    if (trust != EFI_SUCCESS) {
        gBS->free_pool(data);
        return trust;
    }

    // A RAM disk for the kernel to mount as root, when the manifest names
    // one: read directly into its place in the arena once that exists, so no
    // pool block can sit there, and proved there.
    void *ramdisk_file = 0;
    uint64_t ramdisk_size = 0;
    // The static trust cache (ADR-165), when the manifest names one: a TCHE
    // image built with the kernel. The loader proves its bytes; Image4 checks
    // its own signature when xnu's load_static_trust_cache() hands it over.
    uint64_t trust_cache_size = 0;
    int have_trust_cache = 0;
#if defined(__x86_64__) || defined(__aarch64__)
    if (manifest.objects[MANIFEST_RAMDISK].present) {
        static const char ramdisk_path[] = "\\system\\ramdisk.dmg";
        trust = open_object(sfs, MANIFEST_RAMDISK, TRUST_RAMDISK, ramdisk_path, &ramdisk_file);
        if (trust != EFI_SUCCESS)
            return trust;
        ramdisk_size = manifest.objects[MANIFEST_RAMDISK].size;
        serial_puts("LOADER ramdisk ");
        serial_puts(ramdisk_path);
        serial_field(" size=", ramdisk_size);
        serial_puts("\n");
    }
    if (manifest.objects[MANIFEST_TRUST_CACHE].present) {
        static const char trust_cache_path[] = "\\system\\trustcache.img";
        void *trust_cache_file = 0;
        trust = open_object(sfs, MANIFEST_TRUST_CACHE, TRUST_TRUST_CACHE, trust_cache_path,
                            &trust_cache_file);
        if (trust != EFI_SUCCESS)
            return trust;
        trust_cache_size = manifest.objects[MANIFEST_TRUST_CACHE].size;
        int tc_status = read_into(trust_cache_file, trust_cache_image, trust_cache_size);
        ((struct efi_file_protocol *)trust_cache_file)->close(trust_cache_file);
        if (tc_status != 0) {
            boot_fail("trust-cache-read", EFI_LOAD_ERROR);
            return EFI_LOAD_ERROR;
        }
        trust = prove_object(MANIFEST_TRUST_CACHE, trust_cache_image, trust_cache_size);
        if (trust != EFI_SUCCESS)
            return trust;
        have_trust_cache = 1;
        serial_puts("LOADER trust cache ");
        serial_puts(trust_cache_path);
        serial_field(" size=", trust_cache_size);
        serial_puts("\n");
    }
#else
    // This loader hands neither to its kernel, so it accepts neither.
    if (manifest.objects[MANIFEST_RAMDISK].present)
        return trust_refuse(TRUST_RAMDISK, TRUST_NOT_ALLOWED);
    if (manifest.objects[MANIFEST_TRUST_CACHE].present)
        return trust_refuse(TRUST_TRUST_CACHE, TRUST_NOT_ALLOWED);
#endif

    static struct boot_plan plan;
    fill_bytes(&plan, 0, sizeof(plan));
    if (parse_any(data, size, &plan.image) != 0) {
        boot_fail("parse", EFI_UNSUPPORTED);
        return EFI_LOAD_ERROR;
    }
    serial_puts("LOADER parsed kind=");
    serial_hex16((uint32_t)plan.image.kind);
    serial_puts(" entry=");
    serial_hex64(plan.image.entry_paddr);
    serial_puts(" base=");
    serial_hex64(plan.image.base_paddr);
    serial_puts("\n");
    if (plan.image.from_fileset) {
        serial_puts("LOADER fileset com.apple.kernel\n");
        serial_puts("LOADER fileset kexts=");
        serial_hex16(plan.image.fileset_kexts);
        serial_puts("\n");
        serial_puts("LOADER kc hdr=");
        serial_hex64(plan.image.kc_hdrs_paddr);
        serial_puts(" members=");
        serial_hex16(plan.image.fileset_members);
        serial_puts(" prelink=");
        serial_hex64(plan.image.prelink_paddr);
        serial_puts("+");
        serial_hex64(plan.image.prelink_size);
        serial_puts(" linkedit=");
        serial_hex64(plan.image.linkedit_paddr);
        serial_puts("+");
        serial_hex64(plan.image.linkedit_size);
        serial_puts("\n");
    }
    // Refuse what boot_args cannot describe before copying anything.
    uint32_t kaddr, ksize;
    if (boot_args_range(&plan.image, &kaddr, &ksize) != 0 ||
        image_span(&plan.image, &plan.image_start, &plan.image_end) != 0) {
        boot_fail("boot-args-range", EFI_BAD_BUFFER_SIZE);
        return EFI_LOAD_ERROR;
    }

    // The tree, from what the firmware can tell the loader now.
    static struct boot_tree tree;
    static struct video_mode video;
    tree.video = video_find(gBS, &video) ? &video : 0;
    int tree_ok = tree_begin(&tree) == 0 && tree_trust(&tree) == 0;
#if defined(__x86_64__)
    int xnu_entry = plan.image.kind == KERNEL_MACHO;
    cpu_report();
    firmware_read(&fw);
    uint32_t seed_sources = random_seed(gBS, fw.seed);
    serial_puts("LOADER random-seed sources=");
    serial_hex16(seed_sources);
    serial_puts("\n");
    if (seed_sources == 0) {
        // XNU panics without a seed and a made-up one would be worse.
        boot_fail("random-seed", EFI_UNSUPPORTED);
        return EFI_LOAD_ERROR;
    }
    tsc_plan(gST, &fw.tsc);
    tree_ok = tree_ok && tree_x86_64(&tree, &fw) == 0;
    // xnu reads RAMDisk as two uintptr_t: base and size (IOKitBSDInit.cpp).
    static const uint64_t ramdisk_zero[2] = {0, 0};
    if (tree_ok && ramdisk_size != 0 &&
        dt_prop(&tree.dt, tree.memory_map, "RAMDisk", ramdisk_zero, sizeof(ramdisk_zero)) != 0)
        tree_ok = 0;
    // load_static_trust_cache() reads TrustCache as a DTTrustCacheRange,
    // {vm_offset_t paddr, size_t length} (bsd/sys/trust_caches.h).
    static const uint64_t trust_cache_zero[2] = {0, 0};
    if (tree_ok && trust_cache_size != 0 &&
        dt_prop(&tree.dt, tree.memory_map, "TrustCache", trust_cache_zero,
                sizeof(trust_cache_zero)) != 0)
        tree_ok = 0;
#else
    tree_ok = tree_ok && dt_string(&tree.dt, tree.chosen, "firmware-vendor", "GRAPHYX") == 0;
#endif
#if defined(__aarch64__)
    int virtboard = 0;
    tree_ok = tree_ok && tree_arm64(&tree, plan.image.base_paddr, &virtboard) == 0;
    static const uint64_t ramdisk_zero64[2] = {0, 0};
    if (tree_ok && virtboard && ramdisk_size != 0 &&
        dt_prop(&tree.dt, tree.memory_map, "RAMDisk", ramdisk_zero64, sizeof(ramdisk_zero64)) != 0)
        tree_ok = 0;
    // The trust cache rides on the VIRTBOARD board only (ADR-173): the same
    // {u64 paddr, u64 length} DTTrustCacheRange as on x86_64.
    if (tree_ok && trust_cache_size != 0 &&
        (!virtboard || dt_prop(&tree.dt, tree.memory_map, "TrustCache", ramdisk_zero64,
                               sizeof(ramdisk_zero64)) != 0))
        tree_ok = 0;
    if (!virtboard)
#endif
        tree_ok = tree_ok && tree_cpus(&tree) == 0;
#if defined(__aarch64__)
    int xnu_tree = virtboard;
#elif defined(__x86_64__)
    int xnu_tree = xnu_entry;
#else
    int xnu_tree = 0;
#endif
    if (tree_ok && xnu_tree && tree.video != 0 &&
        video_node(&tree.dt, tree.root, tree.video, tree.video_on_pci) != 0)
        tree_ok = 0;
    uint32_t tree_size = tree_ok ? dt_size(&tree.dt) : 0;
    if (tree_size == 0) {
        boot_fail("device-tree", EFI_BAD_BUFFER_SIZE);
        return EFI_LOAD_ERROR;
    }

    // The arena is sized from what goes into it: the tree, the memory map as
    // it stands plus room for what the loader's own allocations add, and, for
    // XNU, a page of address space for every page of runtime region.
    struct firmware_memory_map snap;
    efi_status status = take_memory_map(&snap);
    if (status != EFI_SUCCESS) {
        boot_fail("memory-map", status);
        return status;
    }
    dump_memory_map(&snap);
    uint64_t runtime_pages = 0;
#if defined(__x86_64__)
    if (xnu_entry)
        runtime_pages = count_runtime_pages(&snap) + RUNTIME_SLACK_PAGES;
#endif
    uint64_t map_bytes = snap.size + MAP_SLACK_DESCRIPTORS * snap.descriptor_size;
    uint64_t trust_cache_bytes =
        trust_cache_size != 0 ? TRUST_CACHE_OFFSETS_BYTES + trust_cache_size : 0;
#if defined(__aarch64__)
    // XNU maps a RAMDisk root in kernel pages, 16 KiB on arm64 (mockfs).
    const uint64_t ramdisk_align = 0x4000;
#else
    const uint64_t ramdisk_align = EFI_PAGE_SIZE;
#endif
    if (arena_layout_aligned(plan.image_end, tree_size, map_bytes, ramdisk_size, ramdisk_align,
                             trust_cache_bytes, runtime_pages, &plan.arena) != 0) {
        gBS->free_pool(snap.buf);
        // boot_args describes memory in 32-bit fields: files this large have
        // no hand-off, and the boot stops here, with boot services still up.
        serial_field("LOADER ERR arena image-end=", plan.image_end);
        serial_field(" ramdisk-size=", ramdisk_size);
        serial_field(" trust-cache-size=", trust_cache_size);
        serial_puts("\n");
        boot_fail("arena", EFI_BAD_BUFFER_SIZE);
        return EFI_LOAD_ERROR;
    }
#if defined(__x86_64__)
    // The kernel's address (BOOT-TRUST.md section 10, slide.h). xnu runs at
    // the address it was linked for only when the signed policy says so.
    // Otherwise the loader draws a slide, the image and the arena move up by
    // it, and a kernel that cannot be moved is not started.
    if (xnu_entry && (manifest.policy & POLICY_FIXED_ADDRESS) == 0) {
        uint8_t draw[RANDOM_SEED_LENGTH];
        uint64_t random = 0;
        uint64_t slide = 0;
        uint32_t choices = 0;
        uint64_t began = ticks_now();
        int movable = plan.image.can_slide && slide_records_check(data, size, &plan.image) == 0;
        ticks_slide += ticks_now() - began;
        // A draw of its own: the seed goes to the kernel, which need not be
        // able to tell where it is from it.
        if (movable && random_seed(gBS, draw) != 0) {
            for (uint32_t i = 0; i < 8; i++)
                random |= (uint64_t)draw[i] << (8 * i);
            struct slide_request request = {
                .start = plan.image_start,
                .end = plan.arena.end + bootstrap_bytes(&snap),
                .map_bytes = STATIC_MAP_BYTES,
            };
            choices = slide_pick(&snap, &request, random, &slide);
        }
        cc_clear(sizeof(draw), draw);
        random = 0;
        if (choices != 0) {
            slide_image(&plan.image, slide);
            slide = 0;
        }
        if (choices == 0 || image_span(&plan.image, &plan.image_start, &plan.image_end) != 0 ||
            arena_layout_aligned(plan.image_end, tree_size, map_bytes, ramdisk_size, ramdisk_align,
                                 trust_cache_bytes, runtime_pages, &plan.arena) != 0) {
            gBS->free_pool(snap.buf);
            serial_puts(movable ? "LOADER ERR slide no-place\n" : FIXED_KERNEL_REFUSAL);
            boot_fail("slide", EFI_UNSUPPORTED);
            return EFI_LOAD_ERROR;
        }
        // How many places there were says nothing of the one taken. The
        // addresses below do, and are shown to a developer only.
        serial_puts("LOADER slide choices=");
        serial_hex16(choices);
        serial_puts("\n");
        show_addresses = (manifest.policy & POLICY_DEVELOPER) != 0;
    }
    else if (xnu_entry) {
        serial_puts("LOADER slide fixed\n");
    }
    // xnu fills its first page tables for everything below the first page it
    // takes for itself, and has them for the early map only (Idle_PTs_init,
    // placement.h). A slide was chosen inside it; the fixed address is
    // checked here.
    if (xnu_entry && plan.arena.end + bootstrap_bytes(&snap) > STATIC_MAP_BYTES) {
        gBS->free_pool(snap.buf);
        // Sizes, not addresses: what is loaded and what xnu can reach.
        serial_puts("LOADER ERR early-map: the kernel, RAM disk and trust cache end at mib=");
        serial_hex16((plan.arena.end + bootstrap_bytes(&snap) + 0xfffff) >> 20);
        serial_puts(", and xnu maps the first mib=");
        serial_hex16(STATIC_MAP_BYTES >> 20);
        serial_puts(" before it has its own page tables\n");
        boot_fail("early-map", EFI_BAD_BUFFER_SIZE);
        return EFI_LOAD_ERROR;
    }
    // xnu reads the firmware's tables in the window through its early map
    // (placement.h), so a window outside that map is refused now and not
    // found out after ExitBootServices.
    uint64_t window_pa = 0;
    if (xnu_entry && static_map_physical(KERNEL_BASE_X86_64 + plan.arena.runtime,
                                         runtime_pages * EFI_PAGE_SIZE, &window_pa) != 0) {
        gBS->free_pool(snap.buf);
        serial_field("LOADER ERR runtime-window outside the early map start=", plan.arena.runtime);
        serial_field(" pages=", runtime_pages);
        serial_puts("\n");
        return EFI_LOAD_ERROR;
    }
#endif
#if defined(__aarch64__)
    // arm_vm_physmap_init (arm_vm_init.c, ARM_LARGE_MEMORY) maps the physical
    // aperture in two runs, each moved up to agree with its physical address
    // modulo 32 MiB, and asserts they end within physBase + memSize from a
    // randomly slid start. That holds when topOfKernelData lies at least
    // 32 MiB above the kernel's lowest page, so the arena reaches that far
    // (the extra pages are reserved with it and stay unused) and ends on a
    // 16 KiB kernel page.
    // The kernel's address (BOOT-TRUST.md section 10, slide.h): xnu runs
    // where it was linked only when the signed policy says so. The slide is
    // virtual, so nothing the loader places moves.
    if (plan.image.kind == KERNEL_MACHO && (manifest.policy & POLICY_FIXED_ADDRESS) == 0) {
        uint8_t draw[RANDOM_SEED_LENGTH];
        uint64_t random = 0;
        int drawn = plan.image.can_slide && random_seed(gBS, draw) != 0;
        if (!drawn) {
            gBS->free_pool(snap.buf);
            serial_puts(plan.image.can_slide ? "LOADER ERR slide no-random-source\n"
                                             : FIXED_KERNEL_REFUSAL);
            boot_fail("slide", EFI_UNSUPPORTED);
            return EFI_LOAD_ERROR;
        }
        for (uint32_t i = 0; i < 8; i++)
            random |= (uint64_t)draw[i] << (8 * i);
        plan.image.slide = slide_virtual(random);
        cc_clear(sizeof(draw), draw);
        random = 0;
        serial_puts("LOADER slide choices=");
        serial_hex16(SLIDE_STEPS);
        serial_puts("\n");
    }
    else if (plan.image.kind == KERNEL_MACHO) {
        serial_puts("LOADER slide fixed\n");
    }
    {
        uint64_t floor = plan.image.base_paddr + 0x2000000ull;
        uint64_t end = (plan.arena.end + 0x3fffull) & ~0x3fffull;
        plan.arena.end = end > floor ? end : floor;
    }
#endif
    if (show_addresses) {
        serial_field("LOADER arena base=", plan.arena.base);
        serial_field(" device-tree=", plan.arena.device_tree);
        serial_field(" memory-map=", plan.arena.memory_map);
        serial_field(" ramdisk=", plan.arena.ramdisk);
        serial_field(" ramdisk-pages=", plan.arena.ramdisk_pages);
        serial_field(" trust-cache=", plan.arena.trust_cache);
        serial_field(" runtime=", plan.arena.runtime);
        serial_field(" end=", plan.arena.end);
        serial_puts("\n");
    }

#if defined(__x86_64__)
    uint64_t handoff32 = 0;
    if (xnu_entry) {
        plan.staged = 1;
        status = stage_kernel(&plan, &snap, &handoff32);
        gBS->free_pool(snap.buf);
        if (status != EFI_SUCCESS) {
            boot_fail("placement", status);
            return status;
        }
        serial_field("LOADER image=", (uint64_t)(uintptr_t)loaded->image_base);
        serial_field(" handoff32=", handoff32);
        serial_puts("\n");
        fill_bytes((void *)(uintptr_t)plan.stage, 0, plan.arena.end - plan.image_start);
        copy_segments(&plan, data);
        if (plan.image.slide != 0) {
            uint64_t began = ticks_now();
            slide_rebase(data, &plan.image, (uint8_t *)(uintptr_t)plan.stage, plan.image_start);
            ticks_slide += ticks_now() - began;
        }
        gBS->free_pool(data);
        if (ramdisk_file) {
            struct efi_file_protocol *rf = ramdisk_file;
            int rd_status = read_into(rf, staged_address(&plan, plan.arena.ramdisk), ramdisk_size);
            rf->close(ramdisk_file);
            if (rd_status != 0) {
                boot_fail("ramdisk-read", EFI_LOAD_ERROR);
                return EFI_LOAD_ERROR;
            }
            trust = prove_ramdisk(staged_address(&plan, plan.arena.ramdisk), ramdisk_size);
            if (trust != EFI_SUCCESS)
                return trust;
        }
        if (have_trust_cache)
            place_trust_cache(staged_address(&plan, plan.arena.trust_cache), trust_cache_size);
    }
#endif
    if (!plan.staged) {
        gBS->free_pool(snap.buf);
        uint64_t addr = plan.image_start;
        status = gBS->allocate_pages(EFI_ALLOCATE_ADDRESS, EfiLoaderCode,
                                     (plan.image_end - plan.image_start) / EFI_PAGE_SIZE, &addr);
        if (status == EFI_SUCCESS)
            copy_segments(&plan, data);
        // Release the file image before the arena claims the pages just past
        // the kernel; the pool block from reading the file often lands there.
        gBS->free_pool(data);
        if (status != EFI_SUCCESS) {
            boot_fail("alloc-copy", status);
            return status;
        }
        // Loader data: XNU treats usable memory below kaddr + ksize as taken
        // whatever its type (osfmk/i386/i386_vm_init.c; arm64 goes by
        // topOfKernelData), and can free the device tree's pages later, which
        // it could not do with memory typed for runtime services.
        addr = plan.arena.base;
        status = gBS->allocate_pages(EFI_ALLOCATE_ADDRESS, EfiLoaderData,
                                     (plan.arena.end - plan.arena.base) / EFI_PAGE_SIZE, &addr);
        if (status != EFI_SUCCESS) {
            boot_fail("boot-args", status);
            return status;
        }
        fill_bytes((void *)(uintptr_t)plan.arena.base, 0, plan.arena.end - plan.arena.base);
        if (ramdisk_file) {
            struct efi_file_protocol *rf = ramdisk_file;
            int rd_status = read_into(rf, (void *)(uintptr_t)plan.arena.ramdisk, ramdisk_size);
            rf->close(ramdisk_file);
            if (rd_status != 0) {
                boot_fail("ramdisk-read", EFI_LOAD_ERROR);
                return EFI_LOAD_ERROR;
            }
            trust = prove_ramdisk((void *)(uintptr_t)plan.arena.ramdisk, ramdisk_size);
            if (trust != EFI_SUCCESS)
                return trust;
        }
        if (have_trust_cache)
            place_trust_cache((void *)(uintptr_t)plan.arena.trust_cache, trust_cache_size);
    }

    trust = store_epoch();
    if (trust != EFI_SUCCESS)
        return trust;
#if defined(__aarch64__)
    {
        uint64_t counter_hz = 0;
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(counter_hz));
        report_trust_time(counter_hz);
    }
#endif

    struct xnu_boot_args *ba = staged_address(&plan, plan.arena.boot_args);
    boot_args_begin(&plan, tree.video, ba);
#if defined(__aarch64__)
    // S04: the kernel reads the tree through its own virtual base.
    ba->deviceTreeP = ba->virtBase + (plan.arena.device_tree - ba->physBase);
#else
    ba->deviceTreeP = (uint32_t)plan.arena.device_tree;
#endif
    ba->deviceTreeLength = tree_size;
#if defined(__aarch64__)
    if (virtboard) {
        const uint64_t tree_range[2] = {plan.arena.device_tree, tree_size};
        if (dt_set(&tree.dt, tree.memory_map, "DeviceTree", tree_range, sizeof(tree_range)) != 0) {
            boot_fail("device-tree-range", EFI_BAD_BUFFER_SIZE);
            return EFI_LOAD_ERROR;
        }
        if (ramdisk_size != 0) {
            // ADR-130's rule on arm64 too: mdevadd registers whole pages.
            const uint64_t ramdisk_range[2] = {plan.arena.ramdisk,
                                               plan.arena.ramdisk_pages * EFI_PAGE_SIZE};
            if (dt_set(&tree.dt, tree.memory_map, "RAMDisk", ramdisk_range,
                       sizeof(ramdisk_range)) != 0) {
                boot_fail("ramdisk-range", EFI_BAD_BUFFER_SIZE);
                return EFI_LOAD_ERROR;
            }
        }
        if (trust_cache_size != 0) {
            // The exact length, as on x86_64 (ADR-165). It lies above the
            // kernel, past segLOWEST: a DEVELOPMENT kernel accepts that
            // (arm_vm_init.c), a RELEASE one would panic (ADR-173).
            const uint64_t trust_cache_range[2] = {plan.arena.trust_cache, trust_cache_bytes};
            if (dt_set(&tree.dt, tree.memory_map, "TrustCache", trust_cache_range,
                       sizeof(trust_cache_range)) != 0) {
                boot_fail("trust-cache-range", EFI_BAD_BUFFER_SIZE);
                return EFI_LOAD_ERROR;
            }
            if (show_addresses)
                serial_field("LOADER trust cache range paddr=", plan.arena.trust_cache);
            else
                serial_puts("LOADER trust cache range");
            serial_field(" length=", trust_cache_bytes);
            serial_puts(" modules=1\n");
        }
    }
#endif
#if defined(__x86_64__)
    if (ramdisk_size != 0) {
        // xnu's mdevadd registers whole pages and mockfs reports that size, so
        // hand it the padded region; the arena zero-fills the tail of the page.
        const uint64_t ramdisk_range[2] = {plan.arena.ramdisk,
                                           plan.arena.ramdisk_pages * EFI_PAGE_SIZE};
        if (dt_set(&tree.dt, tree.memory_map, "RAMDisk", ramdisk_range, sizeof(ramdisk_range)) !=
            0) {
            boot_fail("ramdisk-range", EFI_BAD_BUFFER_SIZE);
            return EFI_LOAD_ERROR;
        }
    }
    if (trust_cache_size != 0) {
        // The exact length: xnu hands the module everything from its offset to
        // the end of the range, and TCHE refuses trailing bytes.
        const uint64_t trust_cache_range[2] = {plan.arena.trust_cache, trust_cache_bytes};
        if (dt_set(&tree.dt, tree.memory_map, "TrustCache", trust_cache_range,
                   sizeof(trust_cache_range)) != 0) {
            boot_fail("trust-cache-range", EFI_BAD_BUFFER_SIZE);
            return EFI_LOAD_ERROR;
        }
        if (show_addresses)
            serial_field("LOADER trust cache range paddr=", plan.arena.trust_cache);
        else
            serial_puts("LOADER trust cache range");
        serial_field(" length=", trust_cache_bytes);
        serial_puts(" modules=1\n");
    }
#endif

    // The map the kernel receives is the one ExitBootServices accepts, read
    // straight into its place in the arena, which cannot grow.
    struct firmware_memory_map map;
    fill_bytes(&map, 0, sizeof(map));
    map.buf = staged_address(&plan, plan.arena.memory_map);
    map.capacity = plan.arena.memory_map_pages * EFI_PAGE_SIZE;
    map.fixed = 1;
    status = leave_boot_services(gBS, image_handle, &map);
    if (status != EFI_SUCCESS) {
        boot_fail("exit-boot-services", status);
        if (map.exit_called)
            halt_forever();
        return status;
    }
    // Boot services are gone: from here on a failure can only stop.

#if defined(__x86_64__)
    if (plan.staged) {
        struct kernel_placement place;
        placement_check(&map, plan.image_start, plan.arena.end + bootstrap_bytes(&map), &place);
        if (place.kind == PLACEMENT_BLOCKED) {
            placement_report("LOADER ERR placement ", &plan, &place);
            halt_forever();
        }
    }
    struct tsc_result tsc;
    if (tsc_calibrate(&fw.tsc, &tsc) != 0) {
        boot_fail("tsc-calibrate", (efi_status)fw.tsc.source);
        halt_forever();
    }
    report_trust_time(tsc.tsc_hz);
    serial_puts("LOADER tsc source=");
    serial_hex16((uint32_t)tsc.source);
    serial_field(" hz=", tsc.tsc_hz);
    serial_puts(" error-ppm=");
    serial_hex16(tsc.tsc_error_ppm);
    serial_field(" bus-hz=", tsc.bus_hz);
    serial_puts(" bus-error-ppm=");
    serial_hex16(tsc.bus_error_ppm);
    serial_field(" initial=", fw.initial_tsc);
    serial_puts("\n");
    if (dt_set_u64(&tree.dt, tree.platform, "FSBFrequency", tsc.bus_hz) != 0 ||
        dt_set_u64(&tree.dt, tree.platform, "TSCFrequency", tsc.tsc_hz) != 0) {
        boot_fail("device-tree-platform", EFI_BAD_BUFFER_SIZE);
        halt_forever();
    }
    ba->FSBFrequency = tsc.bus_hz;
    if (xnu_entry && runtime_handoff(&plan, &map, ba, &tree) != 0)
        halt_forever();
#endif

#if defined(__aarch64__)
    // arm_vm_init.c takes the memory window as [physBase, physBase + memSize).
    uint64_t memory_top = physical_memory_top(&map);
    ba->memSizeActual = memory_top - ba->physBase;
    uint64_t window =
        memory_window_end(memory_top, plan.arena.end, tree.video != 0 ? tree.video->base : 0);
    window = memory_window_end(window, plan.arena.end, tree.panic_region);
    if (window == 0) {
        boot_fail("memory-window", EFI_BAD_BUFFER_SIZE);
        halt_forever();
    }
    ba->memSize = window - ba->physBase;
#else
    ba->MemoryMap = (uint32_t)plan.arena.memory_map;
    ba->MemoryMapSize = (uint32_t)map.size;
    ba->MemoryMapDescriptorSize = (uint32_t)map.descriptor_size;
    ba->MemoryMapDescriptorVersion = map.descriptor_version;
    ba->PhysicalMemorySize = physical_memory_size(&map);
#endif

    if (dt_build(&tree.dt, staged_address(&plan, plan.arena.device_tree),
                 (uint32_t)(plan.arena.device_tree_pages * EFI_PAGE_SIZE)) != tree_size) {
        boot_fail("device-tree-build", EFI_BAD_BUFFER_SIZE);
        halt_forever();
    }
    // The kernel's copy of the random seed is in the tree just written. The
    // loader's own copies are of no further use and are cleared (BOOT-TRUST.md
    // section 14).
    cc_clear(sizeof(dt_storage), dt_storage);
#if defined(__x86_64__)
    cc_clear(sizeof(fw.seed), fw.seed);
#endif

    uint64_t bootargs = plan.arena.boot_args;
    serial_puts("LOADER ebs-ok");
    if (show_addresses) {
        serial_puts(" entry=");
        serial_hex64(plan.image.entry_paddr);
        serial_puts(" bootargs=");
        serial_hex64(bootargs);
    }
    serial_puts("\n");

#if defined(__x86_64__)
    if (plan.staged) {
        struct range_move *moves =
            (struct range_move *)(uintptr_t)(handoff32 + HANDOFF_MOVES_OFFSET);
        moves[0].dst = (uint32_t)plan.image_start;
        moves[0].src = (uint32_t)plan.stage;
        moves[0].length = (uint32_t)(plan.arena.end - plan.image_start);
        moves[0].zero = 0;
        moves[1].length = 0;
        ((handoff32_fn)handoff32)(plan.image.entry_paddr, bootargs, handoff32,
                                  (uint64_t)(uintptr_t)moves);
    }
#elif defined(__aarch64__)
    // S04: every byte the kernel and the loader wrote goes to the point of
    // coherency before the hand-off turns the MMU and the caches off; after
    // that nothing can write back.
    arm64_flush(plan.image.base_paddr, plan.arena.end);
    if (tree.panic_region != 0)
        arm64_flush(tree.panic_region, tree.panic_region + ADT_PANIC_LOG_SIZE);
    if (plan.image.kind == KERNEL_MACHO)
        macho_handoff(plan.image.entry_paddr, bootargs);
#endif
    elf_handoff(plan.image.entry_paddr, bootargs);
    halt_forever();
}
