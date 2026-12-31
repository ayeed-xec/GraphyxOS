// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_CPU_ARM64_H
#define LOADER_CPU_ARM64_H

#include <stdint.h>

#include "adt-arm64.h"
#include "efi.h"

/*
 * Starts every processor of platform->cpus without a fault, but the one that
 * runs, on a stub that reports and turns the processor off again (ADR-572).
 * One that does not do so gets the fault that says why, and xnu, which cannot
 * go on without a processor of its tree, never hears of it.
 *
 * `below` is the kernel's lowest physical address. The stub stays in memory
 * below it, which arm64 xnu never uses, for a processor that starts too late.
 * Needs boot services.
 */
void cpu_arm64_probe(struct efi_boot_services *bs, uint64_t below, struct arm64_platform *platform);

// Cleans and invalidates [start, end) to the point of coherency, and the
// instruction caches.
void arm64_flush(uint64_t start, uint64_t end);

#endif
