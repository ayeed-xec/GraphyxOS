// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include <stdint.h>

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port) : "memory");
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}

#define SERIAL_PORT 0x3f8

void serial_init(void)
{
    outb(SERIAL_PORT + 1, 0x00);
    outb(SERIAL_PORT + 3, 0x80);
    outb(SERIAL_PORT, 0x01);
    outb(SERIAL_PORT + 1, 0x00);
    outb(SERIAL_PORT + 3, 0x03);
    outb(SERIAL_PORT + 2, 0xc7);
    outb(SERIAL_PORT + 4, 0x0b);
}

void serial_putc(char c)
{
    while (!(inb(SERIAL_PORT + 5) & 0x20))
        ;
    outb(SERIAL_PORT, (uint8_t)c);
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
