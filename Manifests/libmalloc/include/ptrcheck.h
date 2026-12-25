/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Stand-in for <ptrcheck.h>, the bounds-safety compiler header, which the
 * host clang release does not ship. Bounds safety is off, so the attributes
 * and the ABI pragma expand to nothing, matching malloc/_ptrcheck.h's own
 * fallback when the header is absent.
 */
#ifndef PTRCHECK_H
#define PTRCHECK_H
#define __has_ptrcheck 0
#define __single
#define __unsafe_indexable
#define __counted_by(N)
#define __counted_by_or_null(N)
#define __sized_by(N)
#define __sized_by_or_null(N)
#define __ended_by(E)
#define __terminated_by(T)
#define __null_terminated
#define __ptrcheck_abi_assume_single()
/* Bounds-safety forge builtins (Apple's clang extension); without bounds
 * safety a forge is a plain cast through uintptr_t. */
#define __unsafe_forge_single(TYPE, VALUE) ((TYPE)(__UINTPTR_TYPE__)(VALUE))
#define __unsafe_forge_bidi_indexable(TYPE, VALUE, SIZE) ((TYPE)(__UINTPTR_TYPE__)(VALUE))
#define __unsafe_null_terminated_from_indexable(PTR, END) ((__typeof__(PTR))(PTR))
#define __bidi_indexable
#endif
