/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * The compiler's <ptrauth.h>, with the names that Apple's compiler also defines
 * for a target without pointer authentication, where they do nothing. LLVM's
 * header has the qualifiers for the runtime's structures only for arm64e.
 */
#ifndef OBJC_COMPILER_PTRAUTH_H
#define OBJC_COMPILER_PTRAUTH_H

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wgnu-include-next"
#include_next <ptrauth.h>
#pragma clang diagnostic pop

#if !__has_feature(ptrauth_calls)
#define __ptrauth_objc_method_list_imp
#define __ptrauth_objc_method_list_pointer
#define __ptrauth_objc_sel
#define __ptrauth_objc_class_ro
#define __ptrauth_cxx_vtable_pointer
#define ptrauth_function_pointer_type_discriminator(type) ((ptrauth_extra_data_t)0)
#endif

#endif
