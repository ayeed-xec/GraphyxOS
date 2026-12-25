// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include <stdint.h>

#define PL011_BASE 0x9000000ull

#define PL011_DR 0x00
#define PL011_FR 0x18
#define PL011_IBRD 0x24
#define PL011_FBRD 0x28
#define PL011_LCR_H 0x2c
#define PL011_CR 0x30

static inline void mmio_write32(uint64_t addr, uint32_t value)
{
    *(volatile uint32_t *)(uintptr_t)addr = value;
}

static inline uint32_t mmio_read32(uint64_t addr)
{
    return *(volatile uint32_t *)(uintptr_t)addr;
}

void serial_init(void)
{
    mmio_write32(PL011_BASE + PL011_CR, 0);
    mmio_write32(PL011_BASE + PL011_IBRD, 13);
    mmio_write32(PL011_BASE + PL011_FBRD, 37);
    mmio_write32(PL011_BASE + PL011_LCR_H, (3u << 5) | (1u << 4));
    mmio_write32(PL011_BASE + PL011_CR, (1u << 0) | (1u << 8) | (1u << 9));
}

void serial_putc(char c)
{
    while (mmio_read32(PL011_BASE + PL011_FR) & (1u << 5))
        ;
    mmio_write32(PL011_BASE + PL011_DR, (uint8_t)c);
}

void serial_puts(const char *s)
{
    while (*s) {
        if (*s == '\n')
            serial_putc('\r');
        serial_putc(*s++);
    }
}

void serial_hex16(uint32_t value)
{
    static const char digits[] = "0123456789abcdef";
    serial_puts("0x");
    for (int i = 28; i >= 0; i -= 4)
        serial_putc(digits[(value >> i) & 0xf]);
}

void serial_hex64(uint64_t value)
{
    static const char digits[] = "0123456789abcdef";
    serial_puts("0x");
    for (int i = 60; i >= 0; i -= 4)
        serial_putc(digits[(value >> i) & 0xf]);
}

void fill_bytes(void *dst, uint8_t value, uint64_t size)
{
    uint8_t *d = dst;
    while (size--)
        *d++ = value;
}

void copy_bytes(void *dst, const void *src, uint64_t size)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    while (size--)
        *d++ = *s++;
}

int streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

uint64_t string_length(const char *s)
{
    uint64_t n = 0;
    while (s[n])
        n++;
    return n;
}
