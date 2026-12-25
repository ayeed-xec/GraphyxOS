// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include <stdint.h>

#define UART8250_BASE 0x10000000ull

#define UART_THR 0x00
#define UART_LSR 0x05
#define UART_LSR_THRE 0x20ull
#define UART_IER 0x01
#define UART_FCR 0x02
#define UART_LCR 0x03
#define UART_MCR 0x04
#define UART_LCR_8N1 0x03

static inline void mmio_write8(uint64_t addr, uint8_t value)
{
    *(volatile uint8_t *)(uintptr_t)addr = value;
}

static inline uint8_t mmio_read8(uint64_t addr)
{
    return *(volatile uint8_t *)(uintptr_t)addr;
}

void serial_init(void)
{
    mmio_write8(UART8250_BASE + UART_IER, 0);
    mmio_write8(UART8250_BASE + UART_LCR, UART_LCR_8N1);
    mmio_write8(UART8250_BASE + UART_FCR, 0x07);
    mmio_write8(UART8250_BASE + UART_MCR, 0x0b);
}

void serial_putc(char c)
{
    while (!(mmio_read8(UART8250_BASE + UART_LSR) & UART_LSR_THRE))
        ;
    mmio_write8(UART8250_BASE + UART_THR, (uint8_t)c);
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
