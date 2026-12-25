// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * A freestanding stand-in for the kernel, with one item for every section the
 * kernel link flags of xnu's makedefs/MakeInc.def name: Tests/toolchain/
 * ld64-kernel-link/run.sh links it with those flags and reads the result back.
 * Nothing here runs.
 */

#define SECTION(seg, sect) __attribute__((used, section(seg "," sect)))

/* The hibernation restore code and data, placed with -segaddr __HIB (x86_64). */
SECTION("__HIB", "__text") int hib_restore(int x)
{
    return x + 1;
}
SECTION("__HIB", "__data") int hib_data = 3;

/* libsa's bootstrap objects are rewritten into __KLD by setsegname. */
SECTION("__KLD", "__text") int kld_bootstrap(void)
{
    return 2;
}
SECTION("__KLD", "__const") const int kld_const = 5;

/* lastkernelconstructor.o ends up in __LASTDATA_CONST the same way. */
SECTION("__LASTDATA_CONST", "__mod_init_func") void *const last_constructor = (void *)0;

/* -rename_section __DATA,__const __DATA_CONST,__const moves this one. */
const int *const data_const = &hib_data;
int data_var = 7;
int bss_var;

int target_function(void)
{
    return data_var + bss_var + *data_const;
}

/* A code pointer in constant data. On arm64e the compiler signs it (key IA,
 * no diversity) and the linker writes an authenticated chained fixup. */
__attribute__((used)) int (*const signed_function_pointer)(void) = target_function;

/* Defined by -alias_list: an alias of target_function. */
extern int alias_function(void);

/* Not in the exported symbols list: the arm64 link must turn it local. */
int unexported_function(void)
{
    return kld_bootstrap() + kld_const;
}

void _start(void)
{
    for (;;) {
        bss_var += hib_restore(alias_function());
        bss_var += unexported_function();
    }
}
