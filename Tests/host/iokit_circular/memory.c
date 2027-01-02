// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "memory.h"

struct queue_answer answer;

enum { HEADER = 32, ENTRY_HEADER = 32 };

void answer_queue(uint32_t count, uint32_t data)
{
    const uint32_t entry = ((data + 15) & ~15u) + ENTRY_HEADER;
    const struct queue_layout layout = {
        0xa5a5a5a5a5a5a5a5, HEADER + count * entry, entry, count * entry, count, data, 0};
    // The state: no number yet, place 0, and the queue's first generation.
    const uint64_t state[2] = {UINT64_MAX, (uint64_t)1 << 32};

    answer_end();
    memcpy(answer.description, &layout, sizeof(layout));
    answer.description_size = sizeof(layout);
    answer.size = layout.total;
    answer.memory = calloc(1, layout.total);
    if (!answer.memory)
        abort();
    memcpy(answer.memory, &layout.sentinel, sizeof(layout.sentinel));
    memcpy(answer.memory + 16, state, sizeof(state));
}

struct queue_layout answer_layout(void)
{
    struct queue_layout layout;

    memcpy(&layout, answer.description, sizeof(layout));
    return layout;
}

void answer_end(void)
{
    if (answer.maps != 0)
        abort(); // one was left
    free(answer.memory);
    memset(&answer, 0, sizeof(answer));
}

mach_port_t mach_task_self(void)
{
    return 1;
}

kern_return_t io_connect_map_shared_memory(io_connect_t connection, uint32_t type, mach_port_t task,
                                           mach_vm_address_t *address, mach_vm_size_t *size,
                                           uint32_t flags, char *property, char *output,
                                           mach_msg_type_number_t *output_count)
{
    (void)connection, (void)type, (void)task, (void)flags, (void)property;
    if (answer.result != 0)
        return answer.result;
    memcpy(output, answer.description, answer.description_size);
    *output_count = answer.description_size;
    if (answer.size != 0) {
        *address = (mach_vm_address_t)(uintptr_t)answer.memory;
        *size = answer.size;
        answer.maps++;
    }
    return 0;
}

kern_return_t IOConnectUnmapMemory(io_connect_t connection, uint32_t type, mach_port_t task,
                                   mach_vm_address_t address)
{
    (void)connection, (void)type, (void)task;
    if (address != (mach_vm_address_t)(uintptr_t)answer.memory)
        abort();
    answer.maps--;
    return 0;
}
