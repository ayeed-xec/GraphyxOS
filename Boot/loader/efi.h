// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_EFI_H
#define LOADER_EFI_H

#include <stdint.h>

typedef uint64_t efi_uintn;
typedef void *efi_handle;
typedef uint16_t efi_char16;

#define EFI_SUCCESS ((int64_t)0)
#define EFI_LOAD_ERROR ((int64_t)0x8000000000000001)
#define EFI_SECURITY_VIOLATION ((int64_t)0x800000000000001a)
#define EFI_INVALID_PARAMETER ((int64_t)0x8000000000000002)
#define EFI_UNSUPPORTED ((int64_t)0x8000000000000003)
#define EFI_BAD_BUFFER_SIZE ((int64_t)0x8000000000000004)
#define EFI_BUFFER_TOO_SMALL ((int64_t)0x8000000000000005)
#define EFI_NOT_FOUND ((int64_t)0x800000000000000e)
#define EFI_NO_MEDIA ((int64_t)0x8000000000000012)

typedef int64_t efi_status;

// UEFI 2.10, 2.3.4: on x86_64 every firmware interface uses the Microsoft x64
// calling convention. The loader is built for a Windows target, where that is
// the default; the test kernel is not, and it calls runtime services after the
// hand-off, so the interfaces a kernel can reach carry the convention in their
// type.
#if defined(__x86_64__)
#define EFIAPI __attribute__((ms_abi))
#else
#define EFIAPI
#endif

struct efi_table_header {
    uint64_t signature;
    uint32_t revision;
    uint32_t header_size;
    uint32_t crc32;
    uint32_t reserved;
};

struct efi_simple_text_output {
    void *reset;
    efi_status (*output_string)(struct efi_simple_text_output *, const efi_char16 *);
    void *test_string;
};

struct efi_memory_descriptor {
    uint32_t type;
    uint32_t pad;
    uint64_t physical_start;
    uint64_t virtual_start;
    uint64_t number_of_pages;
    uint64_t attribute;
};

enum efi_memory_type {
    EfiReservedMemoryType = 0,
    EfiLoaderCode = 1,
    EfiLoaderData = 2,
    EfiBootServicesCode = 3,
    EfiBootServicesData = 4,
    EfiRuntimeServicesCode = 5,
    EfiRuntimeServicesData = 6,
    EfiConventionalMemory = 7,
    EfiUnusableMemory = 8,
    EfiACPIReclaimMemory = 9,
    EfiACPIMemoryNVS = 10,
    EfiMemoryMappedIO = 11,
    EfiMemoryMappedIOPortSpace = 12,
    EfiPalCode = 13,
    EfiMaxMemoryType = 14
};

// UEFI 2.10, 7.2: memory the firmware needs mapped after ExitBootServices.
#define EFI_MEMORY_RUNTIME 0x8000000000000000ull
// UEFI 2.10, 4.6.4 (EFI_MEMORY_ATTRIBUTES_TABLE): what a page of a runtime
// region may be used for.
#define EFI_MEMORY_XP 0x0000000000004000ull // not executed
#define EFI_MEMORY_RO 0x0000000000020000ull // not written
#define EFI_MEMORY_DESCRIPTOR_VERSION 1u

#define EFI_PAGE_SHIFT 12
#define EFI_PAGE_SIZE (1UL << EFI_PAGE_SHIFT)
#define EFI_SIZE_TO_PAGES(a) (((a) + EFI_PAGE_SIZE - 1) >> EFI_PAGE_SHIFT)
#define EFI_ALLOCATE_ANY_PAGES 0
#define EFI_ALLOCATE_MAX_ADDRESS 1
#define EFI_ALLOCATE_ADDRESS 2
#define EFI_FILE_MODE_READ 0x1ull

struct efi_boot_services {
    struct efi_table_header hdr;
    void *raise_tpl;
    void *restore_tpl;
    efi_status (*allocate_pages)(int type, int memory_type, efi_uintn pages, uint64_t *memory);
    efi_status (*free_pages)(uint64_t memory, efi_uintn pages);
    efi_status (*get_memory_map)(efi_uintn *memory_map_size,
                                 struct efi_memory_descriptor *memory_map, efi_uintn *map_key,
                                 efi_uintn *descriptor_size, uint32_t *descriptor_version);
    efi_status (*allocate_pool)(int pool_type, efi_uintn size, void **buffer);
    efi_status (*free_pool)(void *buffer);
    void *create_event;
    void *set_timer;
    void *wait_for_event;
    void *signal_event;
    void *close_event;
    void *check_event;
    void *install_protocol_interface;
    void *reinstall_protocol_interface;
    void *uninstall_protocol_interface;
    efi_status (*handle_protocol)(efi_handle handle, const uint8_t *protocol, void **interface);
    void *reserved;
    void *register_protocol_notify;
    void *locate_handle;
    void *locate_device_path;
    void *install_configuration_table;
    void *load_image;
    void *start_image;
    void *exit;
    void *unload_image;
    efi_status (*exit_boot_services)(efi_handle image_handle, efi_uintn map_key);
    void *get_next_monotonic_count;
    efi_status (*stall)(efi_uintn microseconds);
    efi_status (*set_watchdog_timer)(efi_uintn timeout, uint64_t watchdog_code, efi_uintn data_size,
                                     efi_char16 *data);
    void *connect_controller;
    void *disconnect_controller;
    void *open_protocol;
    void *close_protocol;
    void *open_protocol_information;
    void *protocols_per_handle;
    efi_status (*locate_handle_buffer)(int search_type, const uint8_t *protocol, void *search_key,
                                       efi_uintn *count, efi_handle **buffer);
    efi_status (*locate_protocol)(const uint8_t *protocol, void *registration, void **interface);
    void *install_multiple_protocol_interfaces;
    void *uninstall_multiple_protocol_interfaces;
    void *calculate_crc32;
    void (*copy_mem)(void *destination, const void *source, efi_uintn length);
    void (*set_mem)(void *buffer, efi_uintn size, uint8_t value);
    void *create_event_ex;
};

// UEFI 2.10, 8.3.
struct efi_time {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t pad1;
    uint32_t nanosecond;
    int16_t time_zone;
    uint8_t daylight;
    uint8_t pad2;
};

// UEFI 2.10, 4.5 and chapter 8. SetVirtualAddressMap takes the sizes first and
// the map last; it may be called once, after ExitBootServices, with the map
// ExitBootServices accepted.
#define EFI_SYSTEM_TABLE_SIGNATURE 0x5453595320494249ull
#define EFI_RUNTIME_SERVICES_SIGNATURE 0x56524553544e5552ull

struct efi_runtime_services {
    struct efi_table_header hdr;
    efi_status(EFIAPI *get_time)(struct efi_time *time, void *capabilities);
    efi_status(EFIAPI *set_time)(struct efi_time *time);
    efi_status(EFIAPI *get_wakeup_time)(uint8_t *enabled, uint8_t *pending, struct efi_time *time);
    efi_status(EFIAPI *set_wakeup_time)(uint8_t enable, struct efi_time *time);
    efi_status(EFIAPI *set_virtual_address_map)(efi_uintn memory_map_size,
                                                efi_uintn descriptor_size,
                                                uint32_t descriptor_version,
                                                struct efi_memory_descriptor *virtual_map);
    efi_status(EFIAPI *convert_pointer)(efi_uintn debug_disposition, void **address);
    efi_status(EFIAPI *get_variable)(const efi_char16 *name, const uint8_t *vendor_guid,
                                     uint32_t *attributes, efi_uintn *data_size, void *data);
    efi_status(EFIAPI *get_next_variable_name)(efi_uintn *name_size, efi_char16 *name,
                                               uint8_t *vendor_guid);
    efi_status(EFIAPI *set_variable)(const efi_char16 *name, const uint8_t *vendor_guid,
                                     uint32_t attributes, efi_uintn data_size, const void *data);
    efi_status(EFIAPI *get_next_high_monotonic_count)(uint32_t *high_count);
    void(EFIAPI *reset_system)(int reset_type, efi_status status, efi_uintn data_size,
                               const void *data);
    efi_status(EFIAPI *update_capsule)(void **capsules, efi_uintn count, uint64_t scatter_gather);
    efi_status(EFIAPI *query_capsule_capabilities)(void **capsules, efi_uintn count,
                                                   uint64_t *maximum_size, int *reset_type);
    efi_status(EFIAPI *query_variable_info)(uint32_t attributes, uint64_t *maximum_storage,
                                            uint64_t *remaining_storage, uint64_t *maximum_size);
};

// UEFI 2.10, 4.6: one entry of the system table's configuration table.
struct efi_configuration_table {
    uint8_t guid[16];
    void *table;
};

struct efi_system_table {
    struct efi_table_header hdr;
    efi_char16 *firmware_vendor;
    uint32_t firmware_revision;
    uint32_t pad1;
    efi_handle console_in_handle;
    void *con_in;
    efi_handle console_out_handle;
    struct efi_simple_text_output *con_out;
    efi_handle standard_error_handle;
    void *std_err;
    struct efi_runtime_services *runtime_services;
    struct efi_boot_services *boot_services;
    efi_uintn number_of_table_entries;
    void *configuration_table;
};

struct efi_loaded_image_protocol {
    uint32_t revision;
    efi_handle parent_handle;
    struct efi_system_table *system_table;
    efi_handle device_handle;
    void *file_path;
    void *reserved;
    uint32_t load_options_size;
    void *load_options;
    void *image_base;
    uint64_t image_size;
    void *image_code_type;
    void *image_data_type;
    void *unload;
};

struct efi_simple_file_system_protocol {
    uint64_t revision;
    efi_status (*open_volume)(struct efi_simple_file_system_protocol *, void **root);
};

struct efi_file_protocol {
    uint64_t revision;
    efi_status (*open)(struct efi_file_protocol *, void **new_handle, const efi_char16 *name,
                       uint64_t mode, uint64_t attributes);
    efi_status (*close)(struct efi_file_protocol *);
    efi_status (*delete)(struct efi_file_protocol *);
    efi_status (*read)(struct efi_file_protocol *, efi_uintn *buffer_size, void *buffer);
    efi_status (*write)(struct efi_file_protocol *, efi_uintn *buffer_size, void *buffer);
    efi_status (*get_position)(struct efi_file_protocol *, uint64_t *position);
    efi_status (*set_position)(struct efi_file_protocol *, uint64_t position);
    void *get_info;
    void *set_info;
    void *flush;
};

// S04: boot_args.Video comes from the firmware's Graphics Output Protocol.
enum efi_graphics_pixel_format {
    PixelRedGreenBlueReserved8BitPerColor = 0,
    PixelBlueGreenRedReserved8BitPerColor = 1,
    PixelBitMask = 2,
    PixelBltOnly = 3,
    PixelFormatMax = 4
};

struct efi_pixel_bitmask {
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint32_t reserved_mask;
};

struct efi_graphics_output_mode_information {
    uint32_t version;
    uint32_t horizontal_resolution;
    uint32_t vertical_resolution;
    enum efi_graphics_pixel_format pixel_format;
    struct efi_pixel_bitmask pixel_information;
    uint32_t pixels_per_scan_line;
};

struct efi_graphics_output_mode {
    uint32_t max_mode;
    uint32_t mode;
    struct efi_graphics_output_mode_information *info;
    efi_uintn size_of_info;
    uint64_t frame_buffer_base;
    efi_uintn frame_buffer_size;
};

struct efi_graphics_output_protocol {
    efi_status (*query_mode)(struct efi_graphics_output_protocol *, uint32_t, efi_uintn *,
                             struct efi_graphics_output_mode_information **);
    efi_status (*set_mode)(struct efi_graphics_output_protocol *, uint32_t);
    void *blt;
    struct efi_graphics_output_mode *mode;
};

// UEFI 2.10, 12.9.2: the EDID the firmware uses for the display.
struct efi_edid_active_protocol {
    uint32_t size_of_edid;
    uint8_t *edid;
};

// UEFI 2.10, 37.5: EFI_RNG_PROTOCOL. A null algorithm asks for the firmware's
// default generator.
struct efi_rng_protocol {
    efi_status(EFIAPI *get_info)(struct efi_rng_protocol *, efi_uintn *algorithm_list_size,
                                 uint8_t *algorithm_list);
    efi_status(EFIAPI *get_rng)(struct efi_rng_protocol *, const uint8_t *algorithm,
                                efi_uintn value_length, uint8_t *value);
};

// 3152bca5-eade-433d-862e-c01cdc291f44
static const uint8_t EFI_RNG_PROTOCOL_GUID[16] = {0xa5, 0xbc, 0x52, 0x31, 0xde, 0xea, 0x3d, 0x43,
                                                  0x86, 0x2e, 0xc0, 0x1c, 0xdc, 0x29, 0x1f, 0x44};

// UEFI 2.10, 14.2. Only what the loader calls is typed.
struct efi_pci_root_bridge_io_protocol {
    efi_handle parent_handle;
    void *functions[16];
    efi_status (*configuration)(struct efi_pci_root_bridge_io_protocol *self, void **resources);
    uint32_t segment_number;
};
#define EFI_LOCATE_BY_PROTOCOL 2
// 2f707ebb-4a1a-11d4-9a38-0090273fc14d
static const uint8_t EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_GUID[16] = {
    0xbb, 0x7e, 0x70, 0x2f, 0x1a, 0x4a, 0xd4, 0x11, 0x9a, 0x38, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d};
static const uint8_t EFI_LOADED_IMAGE_PROTOCOL_GUID[16] = {
    0xa1, 0x31, 0x1b, 0x5b, 0x62, 0x95, 0xd2, 0x11, 0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b};

static const uint8_t EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID[16] = {
    0x22, 0x5b, 0x4e, 0x96, 0x59, 0x64, 0xd2, 0x11, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b};

static const uint8_t EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID[16] = {
    0xde, 0xa9, 0x42, 0x90, 0xdc, 0x23, 0x38, 0x4a, 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a};

// bd8c1056-9f36-44ec-92a8-a6337f817986
static const uint8_t EFI_EDID_ACTIVE_PROTOCOL_GUID[16] = {
    0x56, 0x10, 0x8c, 0xbd, 0x36, 0x9f, 0xec, 0x44, 0x92, 0xa8, 0xa6, 0x33, 0x7f, 0x81, 0x79, 0x86};

#endif
