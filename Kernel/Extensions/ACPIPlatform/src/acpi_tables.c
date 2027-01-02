/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "../include/acpi_tables.h"

#define SDT_HEADER_LEN 36u
#define RSDP_V1_LEN 20u
#define RSDP_V2_LEN 36u
#define FADT_MIN_LEN 116u
#define FADT_RESET_LEN 129u /* RESET_REG ends at 128, RESET_VALUE at 128 */

static uint32_t acpi_read32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t acpi_read64(const uint8_t *p)
{
    return (uint64_t)acpi_read32(p) | ((uint64_t)acpi_read32(p + 4) << 32);
}

static int acpi_signature_is(const uint8_t *p, const char *sig)
{
    for (unsigned i = 0; i < 4; i++) {
        if (p[i] != (uint8_t)sig[i])
            return 0;
    }
    return 1;
}

static int acpi_checksum_ok(const uint8_t *p, uint32_t len)
{
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; i++)
        sum = (uint8_t)(sum + p[i]);
    return sum == 0;
}

static int acpi_map_checked(acpi_map_fn map, uint64_t phys, uint32_t len, struct acpi_map *out)
{
    if (map(phys, len, out) != 0 || out->base == 0 || out->len < len)
        return ACPI_ERR_MAP;
    return ACPI_OK;
}

/* Map a complete SDT: its 36-byte header first, then the length the header
 * claims. Both the header and the whole table must be covered by the maps. */
static int acpi_map_table(acpi_map_fn map, uint64_t phys, struct acpi_map *out)
{
    struct acpi_map hdr;
    uint64_t total;

    int rc = acpi_map_checked(map, phys, SDT_HEADER_LEN, &hdr);
    if (rc != ACPI_OK)
        return rc;
    total = acpi_read32(hdr.base + 4);
    if (total < SDT_HEADER_LEN)
        return ACPI_ERR_ENTRY;
    rc = acpi_map_checked(map, phys, (uint32_t)total, out);
    if (rc != ACPI_OK)
        return rc;
    if (!acpi_checksum_ok(out->base, (uint32_t)total))
        return ACPI_ERR_TABLE_CHECKSUM;
    return ACPI_OK;
}

/*
 * Record one enabled processor. The APIC id is what names a processor (ACPI 6.5
 * 5.2.12.2 and 5.2.12.12): firmware repeats the ACPI UID, so two entries with
 * one UID and two ids are two processors.
 */
static void madt_add_cpu(struct acpi_platform *out, uint32_t apic_id, uint32_t uid, uint8_t x2apic)
{
    for (uint32_t i = 0; i < out->ncpus; i++) {
        struct acpi_cpu *cpu = &out->cpus[i];
        if (cpu->apic_id != apic_id)
            continue;
        if (i == 0 && !out->boot_cpu_listed) {
            out->boot_cpu_listed = 1;
            cpu->uid = uid;
            cpu->x2apic = x2apic;
        }
        else {
            out->cpus_duplicate++;
        }
        return;
    }
    if (out->ncpus >= ACPI_MAX_CPUS) {
        out->cpus_dropped++;
        return;
    }
    struct acpi_cpu *cpu = &out->cpus[out->ncpus++];
    cpu->apic_id = apic_id;
    cpu->uid = uid;
    cpu->x2apic = x2apic;
}

static int acpi_parse_madt(const struct acpi_map *table, struct acpi_platform *out)
{
    const uint8_t *base = table->base;
    const uint32_t total = acpi_read32(base + 4);
    if (total < 44)
        return ACPI_ERR_ENTRY;

    out->lapic_address = acpi_read32(base + 36);
    out->madt_flags = acpi_read32(base + 40);

    uint32_t off = 44;
    while (off < total) {
        if (total - off < 2)
            return ACPI_ERR_ENTRY;
        const uint8_t type = base[off];
        const uint8_t len = base[off + 1];
        if (len < 2 || (uint32_t)len > total - off)
            return ACPI_ERR_ENTRY;
        const uint8_t *entry = base + off;
        switch (type) {
        case 0: { /* processor local APIC */
            if (len < 8)
                return ACPI_ERR_ENTRY;
            if (!(acpi_read32(entry + 4) & 1)) {
                out->cpus_disabled++;
                break;
            }
            /* 255 is the broadcast id: the processor is in a type 9 entry. */
            if (entry[3] == 0xff)
                break;
            madt_add_cpu(out, entry[3], entry[2], 0);
            break;
        }
        case 1: { /* IO APIC */
            if (len < 12)
                return ACPI_ERR_ENTRY;
            if (out->nioapics >= ACPI_MAX_IOAPICS)
                return ACPI_ERR_TOO_MANY;
            struct acpi_ioapic *io = &out->ioapics[out->nioapics++];
            io->id = entry[2];
            io->address = acpi_read32(entry + 4);
            io->gsi_base = acpi_read32(entry + 8);
            break;
        }
        case 9: { /* processor local x2APIC */
            if (len < 16)
                return ACPI_ERR_ENTRY;
            if (!(acpi_read32(entry + 8) & 1)) {
                out->cpus_disabled++;
                break;
            }
            if (acpi_read32(entry + 4) == 0xffffffffu) /* broadcast */
                break;
            madt_add_cpu(out, acpi_read32(entry + 4), acpi_read32(entry + 12), 1);
            break;
        }
        default:
            break;
        }
        off += len;
    }
    return ACPI_OK;
}

static void acpi_parse_fadt(const struct acpi_map *table, struct acpi_platform *out)
{
    const uint8_t *base = table->base;
    const uint32_t total = acpi_read32(base + 4);
    if (total < FADT_MIN_LEN)
        return;
    out->century = base[108];
    out->irst = base[109];
    out->fadt_flags = acpi_read32(base + 112);
    if (total < FADT_RESET_LEN)
        return;
    out->reset_reg_present = 1;
    out->reset_reg.space_id = base[116];
    out->reset_reg.bit_width = base[117];
    out->reset_reg.bit_offset = base[118];
    out->reset_reg.access_width = base[119];
    out->reset_reg.address = acpi_read64(base + 120);
    out->reset_value = base[128];
}

int acpi_parse(acpi_map_fn map, uint64_t rsdp_phys, uint32_t boot_apic_id,
               struct acpi_platform *out)
{
    struct acpi_map rsdp, root;
    uint64_t root_phys;
    int xsdt = 0;

    if (out == 0 || map == 0)
        return ACPI_ERR_MAP;

    int rc = acpi_map_checked(map, rsdp_phys, RSDP_V1_LEN, &rsdp);
    if (rc != ACPI_OK)
        return rc;
    if (!acpi_signature_is(rsdp.base, "RSD PTR "))
        return ACPI_ERR_RSDP_SIGNATURE;
    if (!acpi_checksum_ok(rsdp.base, RSDP_V1_LEN))
        return ACPI_ERR_RSDP_CHECKSUM;

    const uint8_t revision = rsdp.base[15];
    if (revision >= 2) {
        rc = acpi_map_checked(map, rsdp_phys, RSDP_V2_LEN, &rsdp);
        if (rc != ACPI_OK)
            return rc;
        if (!acpi_checksum_ok(rsdp.base, RSDP_V2_LEN))
            return ACPI_ERR_RSDP_EXT_CHECKSUM;
        root_phys = acpi_read64(rsdp.base + 24);
        xsdt = root_phys != 0;
        if (!xsdt)
            root_phys = acpi_read32(rsdp.base + 16);
    }
    else {
        root_phys = acpi_read32(rsdp.base + 16);
    }

    rc = acpi_map_checked(map, root_phys, SDT_HEADER_LEN, &root);
    if (rc != ACPI_OK)
        return rc;
    if (!acpi_signature_is(root.base, xsdt ? "XSDT" : "RSDT"))
        return ACPI_ERR_ROOT_SIGNATURE;
    const uint32_t root_len = acpi_read32(root.base + 4);
    if (root_len < SDT_HEADER_LEN)
        return ACPI_ERR_ENTRY;
    rc = acpi_map_checked(map, root_phys, root_len, &root);
    if (rc != ACPI_OK)
        return rc;
    if (!acpi_checksum_ok(root.base, root_len))
        return ACPI_ERR_ROOT_CHECKSUM;

    const uint32_t entry_size = xsdt ? 8u : 4u;
    struct acpi_platform tmp;
    for (unsigned i = 0; i < sizeof(tmp); i++)
        ((uint8_t *)&tmp)[i] = 0;
    int have_madt = 0;
    tmp.rsdp_rev = revision;
    tmp.cpus[0].apic_id = boot_apic_id;
    tmp.ncpus = 1;

    for (uint32_t off = SDT_HEADER_LEN; off + entry_size <= root_len; off += entry_size) {
        const uint64_t phys =
            xsdt ? acpi_read64(root.base + off) : (uint64_t)acpi_read32(root.base + off);
        if (phys == 0)
            continue;
        /* Only the tables that are read have to be whole and sound: one
         * wrong checksum in a table of no concern here (firmware has them)
         * must not cost the machine its processors and its reset register. */
        struct acpi_map header, table;
        if (acpi_map_checked(map, phys, SDT_HEADER_LEN, &header) != ACPI_OK)
            continue;
        if (!acpi_signature_is(header.base, "APIC") && !acpi_signature_is(header.base, "FACP"))
            continue;
        rc = acpi_map_table(map, phys, &table);
        if (rc != ACPI_OK)
            return rc;
        if (acpi_signature_is(table.base, "APIC")) {
            rc = acpi_parse_madt(&table, &tmp);
            if (rc != ACPI_OK)
                return rc;
            have_madt = 1;
        }
        else if (acpi_signature_is(table.base, "FACP")) {
            acpi_parse_fadt(&table, &tmp);
        }
    }
    if (!have_madt)
        return ACPI_ERR_NO_MADT;

    for (unsigned i = 0; i < sizeof(tmp); i++)
        ((uint8_t *)out)[i] = ((const uint8_t *)&tmp)[i];
    return ACPI_OK;
}
