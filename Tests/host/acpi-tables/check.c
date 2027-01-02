/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host checks for the ACPI table reader and the CMOS calendar. Expected
 * values come from the ACPI specification layouts and the calendar
 * arithmetic, not from the implementation: the epoch constants were computed
 * with `date -u -d ... +%s`.
 */
#include <stdio.h>
#include <string.h>

#include "acpi_tables.h"
#include "cmos_time.h"

static int checks;
static int failures;

static void check(int ok, const char *name)
{
    checks++;
    if (!ok) {
        failures++;
        printf("FAIL %s\n", name);
    }
}

/* A fake physical map built from SDT tables laid out in one pool. */
struct table {
    uint64_t phys;
    uint8_t *data;
    uint32_t len;
    uint32_t map_len;
};

static struct table tables[8];
static int ntables;
static uint8_t pool[16384];
static size_t pool_used;

static void store_reset(void)
{
    ntables = 0;
    pool_used = 0;
    memset(pool, 0, sizeof(pool));
}

static uint8_t *pool_alloc(size_t n)
{
    size_t off = (pool_used + 7) & ~(size_t)7;
    pool_used = off + n;
    memset(pool + off, 0, n);
    return pool + off;
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void wr64(uint8_t *p, uint64_t v)
{
    wr32(p, (uint32_t)v);
    wr32(p + 4, (uint32_t)(v >> 32));
}

static struct table *remember(uint64_t phys, uint8_t *data, uint32_t len)
{
    struct table *t = &tables[ntables++];
    t->phys = phys;
    t->data = data;
    t->len = len;
    t->map_len = len;
    return t;
}

static struct table *add_sdt(uint64_t phys, const char *sig, uint32_t total)
{
    uint8_t *d = pool_alloc(total);
    memcpy(d, sig, 4);
    wr32(d + 4, total);
    d[8] = 2;
    return remember(phys, d, total);
}

static void fix_checksum(struct table *t)
{
    uint8_t sum = 0;
    t->data[9] = 0;
    for (uint32_t i = 0; i < t->len; i++)
        sum = (uint8_t)(sum + t->data[i]);
    t->data[9] = (uint8_t)(0u - sum);
}

static struct table *add_rsdp(uint64_t phys, int v2, uint64_t rsdt_phys, uint64_t xsdt_phys)
{
    uint32_t len = v2 ? 36 : 20;
    uint8_t *d = pool_alloc(len);
    uint8_t sum = 0;
    memcpy(d, "RSD PTR ", 8);
    d[15] = v2 ? 2 : 0;
    wr32(d + 16, (uint32_t)rsdt_phys);
    if (v2) {
        wr32(d + 20, 36);
        wr64(d + 24, xsdt_phys);
    }
    for (uint32_t i = 0; i < 20; i++)
        sum = (uint8_t)(sum + d[i]);
    d[8] = (uint8_t)(0u - sum);
    if (v2) {
        sum = 0;
        for (uint32_t i = 0; i < 36; i++)
            sum = (uint8_t)(sum + d[i]);
        d[32] = (uint8_t)(0u - sum);
    }
    return remember(phys, d, len);
}

static struct table *add_root(uint64_t phys, int xsdt, const uint64_t *members, int n)
{
    uint32_t esz = xsdt ? 8 : 4;
    struct table *t = add_sdt(phys, xsdt ? "XSDT" : "RSDT", 36 + (uint32_t)n * esz);
    for (uint32_t i = 0; i < (uint32_t)n; i++) {
        if (xsdt)
            wr64(t->data + 36 + i * esz, members[i]);
        else
            wr32(t->data + 36 + i * esz, (uint32_t)members[i]);
    }
    fix_checksum(t);
    return t;
}

static struct table *make_madt(uint64_t phys, uint32_t lapic, uint32_t flags, uint32_t body_len)
{
    struct table *t = add_sdt(phys, "APIC", 44 + body_len);
    wr32(t->data + 36, lapic);
    wr32(t->data + 40, flags);
    return t;
}

static uint32_t put_lapic(uint8_t *p, uint8_t id, uint8_t uid, uint32_t flags)
{
    p[0] = 0;
    p[1] = 8;
    p[2] = uid;
    p[3] = id;
    wr32(p + 4, flags);
    return 8;
}

static uint32_t put_x2apic(uint8_t *p, uint32_t id, uint32_t flags, uint32_t uid)
{
    p[0] = 9;
    p[1] = 16;
    wr32(p + 4, id);
    wr32(p + 8, flags);
    wr32(p + 12, uid);
    return 16;
}

static uint32_t put_ioapic(uint8_t *p, uint8_t id, uint32_t addr, uint32_t gsi)
{
    p[0] = 1;
    p[1] = 12;
    p[2] = id;
    wr32(p + 4, addr);
    wr32(p + 8, gsi);
    return 12;
}

static int fake_map(uint64_t phys, uint64_t len, struct acpi_map *out)
{
    for (int i = 0; i < ntables; i++) {
        if (tables[i].phys == phys && len <= tables[i].map_len) {
            out->base = tables[i].data;
            out->phys = phys;
            out->len = tables[i].map_len;
            return 0;
        }
    }
    return -1;
}

struct built {
    struct table *rsdp;
    struct table *root;
    struct table *madt;
    struct table *fadt;
    uint64_t rsdp_phys;
};

/* A minimal two-table platform: one enabled CPU, one IO APIC, a full FADT. */
static struct built build_std(int v2, uint32_t fadt_len)
{
    struct built b;
    uint64_t members[2];
    struct table *fadt;

    store_reset();
    fadt = add_sdt(0x50000, "FACP", fadt_len);
    if (fadt_len >= 116) {
        fadt->data[108] = 0x32;
        fadt->data[109] = 0x0F;
        wr32(fadt->data + 112, 0x0000A5A5u);
    }
    if (fadt_len >= 129) {
        fadt->data[116] = 1;
        fadt->data[117] = 8;
        fadt->data[118] = 0;
        fadt->data[119] = 1;
        wr64(fadt->data + 120, 0xCF9);
        fadt->data[128] = 0x06;
    }
    fix_checksum(fadt);

    b.madt = make_madt(0x40000, 0xFEE00000u, 3u, 8 + 12);
    uint8_t *e = b.madt->data + 44;
    e += put_lapic(e, 0, 0, 1);
    e += put_ioapic(e, 0, 0xFEC00000u, 0);
    fix_checksum(b.madt);

    members[0] = b.madt->phys;
    members[1] = fadt->phys;
    b.root = add_root(0x30000, v2, members, 2);
    b.rsdp = add_rsdp(0x20000, v2, b.root->phys, v2 ? b.root->phys : 0);
    b.rsdp_phys = 0x20000;
    b.fadt = fadt;
    return b;
}

static int all_bytes(const void *p, size_t n, uint8_t v)
{
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) {
        if (b[i] != v)
            return 0;
    }
    return 1;
}

static int parse_fails(uint64_t rsdp_phys, int want_code)
{
    struct acpi_platform p;
    memset(&p, 0xA5, sizeof(p));
    int rc = acpi_parse(fake_map, rsdp_phys, 0, &p);
    if (rc != want_code) {
        printf("  rc %d, wanted %d\n", rc, want_code);
        return 0;
    }
    if (!all_bytes(&p, sizeof(p), 0xA5)) {
        printf("  output written on failure\n");
        return 0;
    }
    return 1;
}

static void test_platform(void)
{
    struct acpi_platform p;
    struct built b = build_std(1, 244);
    memset(&p, 0, sizeof(p));
    int rc = acpi_parse(fake_map, b.rsdp_phys, 0, &p);
    check(rc == ACPI_OK, "xsdt full parse succeeds");
    check(p.lapic_address == 0xFEE00000u && p.madt_flags == 3, "madt header fields");
    check(p.ncpus == 1 && p.cpus[0].apic_id == 0 && p.cpus[0].uid == 0 && !p.cpus[0].x2apic,
          "one enabled lapic");
    check(p.nioapics == 1 && p.ioapics[0].id == 0 && p.ioapics[0].address == 0xFEC00000u &&
              p.ioapics[0].gsi_base == 0,
          "io apic recorded");
    check(p.century == 0x32 && p.irst == 0x0F && p.fadt_flags == 0xA5A5u, "fadt scalar fields");
    check(p.reset_reg_present && p.reset_reg.space_id == 1 && p.reset_reg.bit_width == 8 &&
              p.reset_reg.access_width == 1 && p.reset_reg.address == 0xCF9 && p.reset_value == 6,
          "fadt reset register");

    b = build_std(0, 116);
    memset(&p, 0, sizeof(p));
    rc = acpi_parse(fake_map, b.rsdp_phys, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 1, "rsdt v1 rsdp parses");
    check(p.century == 0x32 && p.irst == 0x0F && p.fadt_flags == 0xA5A5u && !p.reset_reg_present &&
              p.reset_value == 0,
          "fadt 116 has century but no reset fields");

    /* A v2 RSDP whose RSDT points at a broken table but whose XSDT is good:
     * the XSDT must be preferred. */
    b = build_std(1, 116);
    struct table *bad = add_sdt(0x60000, "FACP", 116);
    bad->data[9] = 0x55;
    struct table *rsdt = add_sdt(0x31000, "RSDT", 36 + 4);
    wr32(rsdt->data + 36, 0x60000);
    fix_checksum(rsdt);
    wr32(b.rsdp->data + 16, 0x31000);
    b.rsdp->data[8] = 0;
    uint8_t sum = 0;
    for (int i = 0; i < 20; i++)
        sum = (uint8_t)(sum + b.rsdp->data[i]);
    b.rsdp->data[8] = (uint8_t)(0u - sum);
    b.rsdp->data[32] = 0;
    sum = 0;
    for (int i = 0; i < 36; i++)
        sum = (uint8_t)(sum + b.rsdp->data[i]);
    b.rsdp->data[32] = (uint8_t)(0u - sum);
    memset(&p, 0, sizeof(p));
    rc = acpi_parse(fake_map, b.rsdp_phys, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 1, "xsdt preferred over rsdt");
}

static void test_madt_entries(void)
{
    store_reset();
    struct table *madt = make_madt(0x41000, 0xFEE00000u, 1u, 4 * 8 + 16 + 12);
    uint8_t *e = madt->data + 44;
    e += put_lapic(e, 0, 0, 1);
    e += put_lapic(e, 1, 1, 1);
    e += put_lapic(e, 2, 2, 1);
    e += put_lapic(e, 3, 3, 0); /* disabled */
    e += put_x2apic(e, 0x100, 1, 7);
    e += put_ioapic(e, 0, 0xFEC00000u, 0);
    fix_checksum(madt);
    struct table *root = add_root(0x32000, 1, (uint64_t[]){madt->phys}, 1);
    struct table *rsdp = add_rsdp(0x21000, 1, root->phys, root->phys);
    struct acpi_platform p;
    memset(&p, 0, sizeof(p));
    int rc = acpi_parse(fake_map, 0x21000, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 4, "disabled lapic not counted, x2apic counted");
    check(p.cpus[3].x2apic && p.cpus[3].apic_id == 0x100 && p.cpus[3].uid == 7,
          "x2apic recorded and flagged");
    check(p.madt_flags == 1 && p.century == 0 && !p.reset_reg_present, "fadt absent is allowed");

    /* An x2APIC entry with the enable bit clear is not counted either. */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 4 * 8 + 16);
    e = madt->data + 44;
    e += put_lapic(e, 0, 0, 1);
    e += put_lapic(e, 1, 1, 1);
    e += put_lapic(e, 2, 2, 1);
    e += put_lapic(e, 3, 3, 0);
    e += put_x2apic(e, 0x100, 0, 7);
    fix_checksum(madt);
    root = add_root(0x32000, 1, (uint64_t[]){madt->phys}, 1);
    rsdp = add_rsdp(0x21000, 1, root->phys, root->phys);
    memset(&p, 0, sizeof(p));
    rc = acpi_parse(fake_map, 0x21000, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 3, "four lapics one disabled is three cpus");
    (void)rsdp;
    (void)root;
}

static int parse_madt_table(struct table *madt, uint32_t boot, struct acpi_platform *p)
{
    fix_checksum(madt);
    struct table *root = add_root(0x32000, 1, (uint64_t[]){madt->phys}, 1);
    add_rsdp(0x21000, 1, root->phys, root->phys);
    memset(p, 0, sizeof(*p));
    return acpi_parse(fake_map, 0x21000, boot, p);
}

static void test_madt_rules(void)
{
    struct acpi_platform p;
    int rc;

    /* Type 0 carries the ACPI processor id first and the local APIC id second. */
    store_reset();
    struct table *madt = make_madt(0x41000, 0xFEE00000u, 1u, 8);
    uint8_t *e = madt->data + 44;
    e += put_lapic(e, 2, 9, 1);
    rc = parse_madt_table(madt, 2, &p);
    check(rc == ACPI_OK && p.ncpus == 1 && p.cpus[0].apic_id == 2 && p.cpus[0].uid == 9,
          "type 0 apic id and processor uid read in table order");

    /* Duplicate APIC id: one processor, counted once. */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 3 * 8);
    e = madt->data + 44;
    e += put_lapic(e, 0, 0, 1);
    e += put_lapic(e, 0, 0, 1);
    e += put_lapic(e, 1, 1, 1);
    rc = parse_madt_table(madt, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 2 && p.cpus_duplicate == 1,
          "duplicate lapic id counted once");

    /* Disabled lapic and x2APIC entries are counted as skipped. */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 2 * 8 + 2 * 16);
    e = madt->data + 44;
    e += put_lapic(e, 0, 0, 1);
    e += put_lapic(e, 1, 1, 0);
    e += put_x2apic(e, 0x101, 0, 1);
    e += put_x2apic(e, 0x102, 1, 2);
    rc = parse_madt_table(madt, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 2 && p.cpus_disabled == 2,
          "disabled lapic and x2apic counted as skipped");

    /* A type 0 entry with the broadcast id 255 names no processor; type 9 does. */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 8 + 2 * 16);
    e = madt->data + 44;
    e += put_lapic(e, 0xff, 7, 1);
    e += put_x2apic(e, 0xffffffffu, 1, 8);
    e += put_x2apic(e, 0x100, 1, 7);
    rc = parse_madt_table(madt, 0x100, &p);
    check(rc == ACPI_OK && p.ncpus == 1, "broadcast ids name no processor");
    check(p.cpus[0].x2apic && p.cpus[0].apic_id == 0x100 && p.cpus[0].uid == 7,
          "x2apic entry of the boot processor read");

    /* One APIC id in a type 0 and a type 9 entry is one processor. */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 2 * 8 + 16);
    e = madt->data + 44;
    e += put_lapic(e, 0, 0, 1);
    e += put_lapic(e, 5, 5, 1);
    e += put_x2apic(e, 5, 1, 5);
    rc = parse_madt_table(madt, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 2 && p.cpus_duplicate == 1,
          "one id in both types is one cpu");

    /* Firmware that gives every processor UID 0 still has five of them. */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 2 * 8 + 3 * 16);
    e = madt->data + 44;
    e += put_lapic(e, 0, 0, 1);
    e += put_lapic(e, 1, 0, 1);
    e += put_x2apic(e, 300, 1, 0);
    e += put_x2apic(e, 301, 1, 0);
    e += put_x2apic(e, 302, 1, 0);
    rc = parse_madt_table(madt, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 5 && p.cpus[0].apic_id == 0 && p.cpus[1].apic_id == 1 &&
              p.cpus[2].apic_id == 300 && p.cpus[4].apic_id == 302,
          "a repeated uid does not merge processors");

    /* The boot processor is first, wherever the table has it, */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 3 * 8);
    e = madt->data + 44;
    e += put_lapic(e, 0, 10, 1);
    e += put_lapic(e, 1, 11, 1);
    e += put_lapic(e, 2, 12, 1);
    rc = parse_madt_table(madt, 2, &p);
    check(rc == ACPI_OK && p.ncpus == 3 && p.boot_cpu_listed && p.cpus_duplicate == 0 &&
              p.cpus[0].apic_id == 2 && p.cpus[0].uid == 12 && p.cpus[1].apic_id == 0 &&
              p.cpus[2].apic_id == 1,
          "boot processor listed last comes first");

    /* and it is there when the table leaves it out or calls it disabled. */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 3 * 8);
    e = madt->data + 44;
    e += put_lapic(e, 0, 10, 1);
    e += put_lapic(e, 1, 11, 1);
    e += put_lapic(e, 2, 12, 1);
    rc = parse_madt_table(madt, 9, &p);
    check(rc == ACPI_OK && p.ncpus == 4 && !p.boot_cpu_listed && p.cpus[0].apic_id == 9,
          "boot processor added to a table without it");
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 2 * 8);
    e = madt->data + 44;
    e += put_lapic(e, 0, 0, 0);
    e += put_lapic(e, 1, 1, 1);
    rc = parse_madt_table(madt, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 2 && !p.boot_cpu_listed && p.cpus[0].apic_id == 0,
          "boot processor kept when its entry is disabled");

    /* A full table keeps its place for the boot processor. */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 70 * 8);
    e = madt->data + 44;
    for (int i = 0; i < 70; i++)
        e += put_lapic(e, (uint8_t)i, (uint8_t)i, 1);
    rc = parse_madt_table(madt, 69, &p);
    check(rc == ACPI_OK && p.ncpus == 64 && p.cpus[0].apic_id == 69 && p.boot_cpu_listed &&
              p.cpus_dropped == 6,
          "boot processor kept above the cap");

    /* 70 enabled entries: the first 64 are kept, the rest logged as dropped. */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 70 * 8);
    e = madt->data + 44;
    for (int i = 0; i < 70; i++)
        e += put_lapic(e, (uint8_t)i, (uint8_t)i, 1);
    rc = parse_madt_table(madt, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 64 && p.cpus_dropped == 6, "70 cpus capped at 64, 6 dropped");
    check(p.cpus[0].apic_id == 0 && p.cpus[63].apic_id == 63, "capped list keeps the first 64");

    /* A repeated id after the cap is a duplicate, not a drop. */
    store_reset();
    madt = make_madt(0x41000, 0xFEE00000u, 1u, 64 * 8 + 8);
    e = madt->data + 44;
    for (int i = 0; i < 64; i++)
        e += put_lapic(e, (uint8_t)i, (uint8_t)i, 1);
    e += put_lapic(e, 0, 0, 1);
    rc = parse_madt_table(madt, 0, &p);
    check(rc == ACPI_OK && p.ncpus == 64 && p.cpus_duplicate == 1 && p.cpus_dropped == 0,
          "duplicate after the cap is a duplicate");
}

static void test_bad_tables(void)
{
    struct built b;

    b = build_std(1, 116);
    b.rsdp->data[8] ^= 0x01;
    check(parse_fails(b.rsdp_phys, ACPI_ERR_RSDP_CHECKSUM), "bad rsdp checksum");

    b = build_std(1, 116);
    b.rsdp->data[32] ^= 0x01;
    check(parse_fails(b.rsdp_phys, ACPI_ERR_RSDP_EXT_CHECKSUM), "bad rsdp extended checksum");

    b = build_std(1, 116);
    b.rsdp->data[0] = 'X';
    b.rsdp->data[8] = 0;
    uint8_t sum = 0;
    for (int i = 0; i < 20; i++)
        sum = (uint8_t)(sum + b.rsdp->data[i]);
    b.rsdp->data[8] = (uint8_t)(0u - sum);
    check(parse_fails(b.rsdp_phys, ACPI_ERR_RSDP_SIGNATURE), "bad rsdp signature");

    b = build_std(1, 116);
    b.root->data[9] ^= 0x01;
    check(parse_fails(b.rsdp_phys, ACPI_ERR_ROOT_CHECKSUM), "bad root checksum");

    b = build_std(0, 116);
    memcpy(b.root->data, "XSDT", 4);
    fix_checksum(b.root);
    check(parse_fails(b.rsdp_phys, ACPI_ERR_ROOT_SIGNATURE), "root signature mismatch");

    b = build_std(1, 116);
    b.madt->data[9] ^= 0x01;
    check(parse_fails(b.rsdp_phys, ACPI_ERR_TABLE_CHECKSUM), "bad madt checksum");

    b = build_std(1, 116);
    b.madt->data[44 + 1] = 0; /* first entry length 0 */
    fix_checksum(b.madt);
    check(parse_fails(b.rsdp_phys, ACPI_ERR_ENTRY), "madt entry length zero");

    b = build_std(1, 116);
    uint8_t *e = b.madt->data + 44;
    e[0] = 0;
    e[1] = 9; /* runs past the 20-byte body */
    fix_checksum(b.madt);
    check(parse_fails(b.rsdp_phys, ACPI_ERR_ENTRY), "madt entry past table end");

    b = build_std(1, 116);
    wr16(b.madt->data + 4, 512); /* claims more than the map has */
    fix_checksum(b.madt);
    check(parse_fails(b.rsdp_phys, ACPI_ERR_MAP), "madt length past map");

    /* A table the platform does not read does not cost it the ones it does:
     * firmware with one wrong checksum in an SSDT still has its processors. */
    for (int damage = 0; damage < 4; damage++) {
        struct acpi_platform p;
        struct table *other, *root4, *rsdp4;

        b = build_std(1, 129);
        other = add_sdt(0x60000, "SSDT", 40);
        fix_checksum(other);
        if (damage == 0)
            other->data[9] ^= 0x01; /* a wrong checksum */
        else if (damage == 1)
            wr32(other->data + 4, 0x7fffffffu); /* a length far past what is there */
        else if (damage == 2)
            wr32(other->data + 4, 8); /* shorter than its own header */
        root4 = add_root(0x70000, 1,
                         (uint64_t[]){other->phys, b.madt->phys,
                                      damage == 3 ? 0x900000 : other->phys, b.fadt->phys},
                         4);
        rsdp4 = add_rsdp(0x80000, 1, root4->phys, root4->phys);
        memset(&p, 0, sizeof(p));
        check(acpi_parse(fake_map, rsdp4->phys, 0, &p) == ACPI_OK && p.ncpus == 1 &&
                  p.nioapics == 1 && p.century == 0x32,
              damage == 0   ? "an unread table with a wrong checksum is passed over"
              : damage == 1 ? "an unread table with an absurd length is passed over"
              : damage == 2 ? "an unread table shorter than a header is passed over"
                            : "an entry that points at nothing is passed over");
    }
    b = build_std(1, 129);
    b.fadt->data[9] ^= 0x01;
    check(parse_fails(b.rsdp_phys, ACPI_ERR_TABLE_CHECKSUM), "bad fadt checksum");

    store_reset();
    struct table *fadt = add_sdt(0x50000, "FACP", 116);
    fix_checksum(fadt);
    struct table *root = add_root(0x30000, 1, (uint64_t[]){fadt->phys}, 1);
    struct table *rsdp = add_rsdp(0x20000, 1, root->phys, root->phys);
    check(parse_fails(rsdp->phys, ACPI_ERR_NO_MADT), "missing madt");
}

static void regs_clear(uint8_t regs[14])
{
    memset(regs, 0, 14);
}

static void test_cmos(void)
{
    uint8_t r[14], century;
    int64_t t;

    /* 2026-12-18 09:15:30, BCD 24-hour */
    regs_clear(r);
    r[0] = 0x30;
    r[2] = 0x15;
    r[4] = 0x09;
    r[7] = 0x18;
    r[8] = 0x12;
    r[9] = 0x26;
    r[0x0B] = 0x02;
    century = 0x20;
    t = 0;
    check(cmos_decode(r, century, &t) == 0 && t == 1797585330LL, "bcd 24h decode");
    check(r[6] == 0, "decode leaves day of week alone");

    /* 1999-12-31 23:59:59, binary 24-hour */
    regs_clear(r);
    r[0] = 59;
    r[2] = 59;
    r[4] = 23;
    r[7] = 31;
    r[8] = 12;
    r[9] = 99;
    r[0x0B] = 0x06;
    century = 19;
    check(cmos_decode(r, century, &t) == 0 && t == 946684799LL, "binary 24h decode, century 19");

    /* 2026-12-18 19:15:30, BCD 12-hour with PM */
    regs_clear(r);
    r[0] = 0x30;
    r[2] = 0x15;
    r[4] = 0x87;
    r[7] = 0x18;
    r[8] = 0x12;
    r[9] = 0x26;
    r[0x0B] = 0x00;
    check(cmos_decode(r, 0x20, &t) == 0 && t == 1797621330LL, "bcd 12h pm decode");

    /* 12 AM is hour 0, 12 PM is hour 12. */
    regs_clear(r);
    r[0] = 0x30;
    r[2] = 0x15;
    r[4] = 0x12;
    r[7] = 0x18;
    r[8] = 0x12;
    r[9] = 0x26;
    r[0x0B] = 0x00;
    check(cmos_decode(r, 0x20, &t) == 0 && t == 1797552930LL, "12h midnight");
    r[4] = 0x92;
    check(cmos_decode(r, 0x20, &t) == 0 && t == 1797596130LL, "12h noon");

    /* Binary 12-hour: hour 12 with and without PM */
    regs_clear(r);
    r[0] = 0;
    r[2] = 0;
    r[4] = 12;
    r[7] = 18;
    r[8] = 12;
    r[9] = 26;
    r[0x0B] = 0x04;
    check(cmos_decode(r, 20, &t) == 0 && t == 1797552000LL, "binary 12h midnight");
    r[4] = 12 | 0x80;
    check(cmos_decode(r, 20, &t) == 0 && t == 1797595200LL, "binary 12h noon");

    /* Century 0 means 20xx. */
    regs_clear(r);
    r[0] = 0;
    r[2] = 0;
    r[4] = 0;
    r[7] = 0x01;
    r[8] = 0x01;
    r[9] = 0x00;
    r[0x0B] = 0x02;
    check(cmos_decode(r, 0, &t) == 0 && t == 946684800LL, "century byte zero is 2000");

    /* Leap day 2000-02-29 12:00:00 */
    regs_clear(r);
    r[0] = 0;
    r[2] = 0;
    r[4] = 0x12;
    r[7] = 0x29;
    r[8] = 0x02;
    r[9] = 0x00;
    r[0x0B] = 0x02;
    check(cmos_decode(r, 0x20, &t) == 0 && t == 951825600LL, "leap day 2000");

    /* Range and BCD errors leave the output alone. */
    t = 12345;
    r[8] = 0x13; /* month 13 */
    check(cmos_decode(r, 0x20, &t) == -1 && t == 12345, "month 13 rejected");
    r[8] = 0x1A; /* not BCD */
    check(cmos_decode(r, 0x20, &t) == -1 && t == 12345, "invalid bcd rejected");
    r[8] = 0x02;
    r[7] = 0x30; /* February 30 */
    check(cmos_decode(r, 0x20, &t) == -1 && t == 12345, "february 30 rejected");
    r[7] = 0x29;
    r[9] = 0x01; /* 2001 is not a leap year */
    check(cmos_decode(r, 0x20, &t) == -1 && t == 12345, "february 29 in 2001 rejected");
    r[9] = 0x00;
    r[0x0B] = 0x06;
    r[4] = 24;
    check(cmos_decode(r, 0x20, &t) == -1 && t == 12345, "24h hour 24 rejected");
    r[0x0B] = 0x00;
    r[4] = 0x13; /* 12-hour hour 13 */
    check(cmos_decode(r, 0x20, &t) == -1 && t == 12345, "12h hour 13 rejected");
    r[4] = 0x12;
    r[0] = 0x60;
    check(cmos_decode(r, 0x20, &t) == -1 && t == 12345, "second 60 rejected");

    /* Encode fields for 1999-12-31 23:59:59 BCD 24h. Friday is day 6. */
    regs_clear(r);
    check(cmos_encode(946684799LL, 0x02, r, &century) == 0, "encode succeeds");
    check(r[0] == 0x59 && r[2] == 0x59 && r[4] == 0x23 && r[6] == 0x06 && r[7] == 0x31 &&
              r[8] == 0x12 && r[9] == 0x99 && century == 0x19 && r[0x0B] == 0x02,
          "encode bcd 24h fields");
    regs_clear(r);
    check(cmos_encode(946684800LL, 0x06, r, &century) == 0 && r[0] == 0 && r[2] == 0 && r[4] == 0 &&
              r[6] == 7 && r[7] == 1 && r[8] == 1 && r[9] == 0 && century == 20,
          "encode binary 24h fields");
    check(cmos_encode(946684799LL, 0x82, r, &century) == 0 && r[0x0B] == 0x82,
          "encode preserves status B bits");
    check(cmos_encode(-1, 0x02, r, &century) == -1, "encode rejects before 1970");
    check(cmos_encode(4102444800LL, 0x02, r, &century) == -1, "encode rejects 2100");
    check(cmos_encode(0, 0x02, r, &century) == 0 && r[7] == 1 && r[8] == 1 && r[9] == 0x70 &&
              century == 0x19 && r[6] == 5,
          "encode epoch is Thursday day 5");

    /* Round-trip every hour from 1970 through 2099 in all four formats. */
    static const uint8_t modes[] = {0x00, 0x02, 0x04, 0x06};
    int roundtrip = 1;
    for (unsigned m = 0; m < sizeof(modes); m++) {
        for (t = 0; t < 4102444800LL; t += 3600) {
            int64_t back = -1;
            regs_clear(r);
            if (cmos_encode(t, modes[m], r, &century) != 0 || cmos_decode(r, century, &back) != 0 ||
                back != t) {
                roundtrip = 0;
                break;
            }
        }
    }
    check(roundtrip, "round-trip 1970..2099 hourly in bcd/binary x 12h/24h");
}

int main(void)
{
    test_platform();
    test_madt_entries();
    test_madt_rules();
    test_bad_tables();
    test_cmos();
    printf("acpi-tables: %d passed, %d failed\n", checks - failures, failures);
    return failures == 0 ? 0 : 1;
}
