/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* /usr/lib/libplugin.dylib, which images.c opens while it runs. */

#include <stdlib.h>
#include <string.h>

const char *plugin_message(void);
int *plugin_thread_value(void);

static char *message;
static _Thread_local int thread_value = 3;

__attribute__((constructor)) static void start(void)
{
    message = strdup("the plugin was started");
}

const char *plugin_message(void)
{
    return message;
}

int *plugin_thread_value(void)
{
    return &thread_value;
}
