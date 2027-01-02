// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// WS-11: two programs and the server play one script, and the server dies before any one of its
// messages.

#include "wires.h"

int main(void)
{
    static const char *const names[FAULTS] = {"none", "server dies", "connection breaks",
                                              "connection stale", "server dies twice"};
    CHECK(script_play() == SCRIPT_PICTURE);
    CHECK(programs_offline == 0);
    size_t messages = script_messages;
    CHECK(messages > 150);
    for (trouble.fault = FAULT_SERVER_DIES; trouble.fault < FAULTS; trouble.fault++) {
        size_t stops = 0;
        for (trouble.at = 1; trouble.at <= messages; trouble.at++) {
            trouble.also = trouble.at + 1 + trouble.at * 7 % 37;
            unsigned long before = failures;
            programs_offline = 0;
            CHECK(script_play() == SCRIPT_PICTURE);
            CHECK(programs_offline <= (trouble.fault == FAULT_TWICE ? 2 : 1));
            stops++;
            if (failures != before) {
                fprintf(stderr, "with: %s, before message %zu\n", names[trouble.fault], trouble.at);
                if (failures > 20)
                    return 1;
            }
        }
        printf("%s: before each of %zu messages\n", names[trouble.fault], stops);
    }
    printf("skylight_joined: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
