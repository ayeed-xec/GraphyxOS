// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_port_io.h"

#include <mach/mach_host.h>
#include <mach/ndr.h>
#include <stdio.h>
#include <string.h>

#include "device.h"

mach_port_t ws_io_main(void)
{
    mach_port_t io = MACH_PORT_NULL;
    const mach_port_t host = mach_host_self();
    host_get_io_main(host, &io);
    mach_port_deallocate(mach_task_self(), host);
    return io;
}

kern_return_t ws_io_open(io_object_t service, uint32_t type, mach_port_t *out)
{
    kern_return_t result = KERN_FAILURE;
    mach_port_t connection = MACH_PORT_NULL;
    const kern_return_t kr = io_service_open_extended(service, mach_task_self(), type, NDR_record,
                                                      NULL, 0, &result, &connection);
    if (kr == KERN_SUCCESS && result == KERN_SUCCESS)
        *out = connection;
    return kr != KERN_SUCCESS ? kr : result;
}

void ws_io_close(mach_port_t connection)
{
    if (connection == MACH_PORT_NULL)
        return;
    io_service_close(connection);
    mach_port_deallocate(mach_task_self(), connection);
}

void ws_io_release(io_object_t object)
{
    if (object != MACH_PORT_NULL)
        mach_port_deallocate(mach_task_self(), object);
}

mach_port_t ws_io_port_create(void)
{
    mach_port_t port = MACH_PORT_NULL;
    return mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS
               ? port
               : MACH_PORT_NULL;
}

void ws_io_port_destroy(mach_port_t port)
{
    if (port != MACH_PORT_NULL)
        mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
}

mach_port_t ws_io_notify(mach_port_t io, const char *kind, const char *class_name, mach_port_t port)
{
    char matching[160];
    char name[64];
    io_async_ref64_t reference = {0};
    kern_return_t result = KERN_FAILURE;
    mach_port_t iterator = MACH_PORT_NULL;
    const int length =
        snprintf(matching, sizeof matching,
                 "<dict><key>IOProviderClass</key><string>%s</string></dict>", class_name);
    if (length < 0 || (size_t)length >= sizeof matching ||
        strlcpy(name, kind, sizeof name) >= sizeof name ||
        io_service_add_notification_ool(io, name, matching, (mach_msg_type_number_t)length + 1,
                                        port, reference, 1, &result, &iterator) != KERN_SUCCESS ||
        result != KERN_SUCCESS)
        return MACH_PORT_NULL;
    return iterator;
}
