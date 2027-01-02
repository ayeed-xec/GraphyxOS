// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "port.h"

mach_msg_header_t audio_port_header(mach_port_t to, mach_msg_type_name_t how, size_t size,
                                    mach_msg_id_t id)
{
    return (mach_msg_header_t){.msgh_bits = MACH_MSGH_BITS(how, 0),
                               .msgh_size = (mach_msg_size_t)size,
                               .msgh_remote_port = to,
                               .msgh_id = id};
}

mach_msg_port_descriptor_t audio_port_right(mach_port_t right, mach_msg_type_name_t how)
{
    return (mach_msg_port_descriptor_t){
        .name = right, .disposition = how, .type = MACH_MSG_PORT_DESCRIPTOR};
}

bool audio_port_is(const mach_msg_header_t *header, mach_msg_id_t id, size_t size, uint32_t rights)
{
    const bool complex = (header->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0;
    if (header->msgh_id != id || header->msgh_size != size || complex != (rights > 0)) {
        return false;
    }
    if (!complex) {
        return true;
    }
    const mach_msg_body_t *body = (const mach_msg_body_t *)(header + 1);
    const mach_msg_port_descriptor_t *first = (const mach_msg_port_descriptor_t *)(body + 1);
    if (body->msgh_descriptor_count != rights) {
        return false;
    }
    for (uint32_t i = 0; i < rights; i++) {
        if (first[i].type != MACH_MSG_PORT_DESCRIPTOR ||
            first[i].disposition != MACH_MSG_TYPE_PORT_SEND) {
            return false;
        }
    }
    return true;
}

void audio_port_release(mach_port_t port)
{
    if (MACH_PORT_VALID(port)) {
        mach_port_deallocate(mach_task_self(), port);
    }
}
