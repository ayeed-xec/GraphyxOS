// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <hello.h>
#include <stdio.h>

int main(void)
{
    return puts(hello_message()) < 0;
}
