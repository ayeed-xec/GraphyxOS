/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * kernelmanagerd against a kernel that takes its check-in, refuses it, or cannot be reached.
 * The program is the one of the system, with its main under another name.
 */

#include <mach/mach.h>
#include <stdio.h>
#include <string.h>

static int checks, failures;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            printf("check.c:%d: failed: %s\n", __LINE__, #condition);                              \
        }                                                                                          \
    } while (0)

int kernelmanagerd_main(void);

enum { kHost = 0x1234, kRefused = (int)0xdc008017, kUnreachable = 0x10000003 };

static kern_return_t sent, answer;
static int calls;
static char seen[1024];
static mach_msg_type_number_t seen_size;
static mach_port_t seen_host;
static user_log_flags_t seen_flags;
static int outputs_were_there;

mach_port_t mach_host_self(void)
{
    return kHost;
}

const char *mach_error_string(kern_return_t error)
{
    return error == kRefused ? "not privileged" : "no such host";
}

kern_return_t kext_request(host_priv_t host, user_log_flags_t flags, vm_offset_t request,
                           mach_msg_type_number_t request_size, vm_offset_t *response,
                           mach_msg_type_number_t *response_size, vm_offset_t *log,
                           mach_msg_type_number_t *log_size, kern_return_t *result)
{
    calls++;
    seen_host = host;
    seen_flags = flags;
    seen_size = request_size;
    memset(seen, 0x55, sizeof(seen));
    if (request_size <= sizeof(seen))
        memcpy(seen, (const void *)request, request_size);
    outputs_were_there = response && response_size && log && log_size && result;
    /* The kernel writes the result only when the message came back. */
    if (sent == KERN_SUCCESS && result)
        *result = answer;
    return sent;
}

/* The text between `open` and `close` after `from`, copied to `out`; where it ends, or NULL. */
static const char *between(const char *from, const char *open, const char *close, char *out,
                           size_t room)
{
    const char *start = from ? strstr(from, open) : NULL, *end;

    out[0] = '\0';
    if (!start)
        return NULL;
    start += strlen(open);
    end = strstr(start, close);
    if (!end || (size_t)(end - start) >= room)
        return NULL;
    memcpy(out, start, (size_t)(end - start));
    out[end - start] = '\0';
    return end + strlen(close);
}

static int run(kern_return_t mach, kern_return_t kernel)
{
    sent = mach;
    answer = kernel;
    calls = 0;
    return kernelmanagerd_main();
}

int main(void)
{
    char key[64], value[64];
    const char *at;

    /* The kernel takes the check-in. */
    CHECK(run(KERN_SUCCESS, KERN_SUCCESS) == 0);
    CHECK(calls == 1 && seen_host == kHost && seen_flags == 0 && outputs_were_there);
    /* The request is a property list as text, and its size counts the zero at its end: the
       kernel refuses one without it. */
    CHECK(seen_size > 1 && seen_size <= sizeof(seen));
    CHECK(seen[seen_size - 1] == '\0' && strlen(seen) == seen_size - 1);
    /* It says: load the file set, and here are no further personalities. */
    at = between(seen, "<dict><key>", "</key>", key, sizeof(key));
    CHECK(at == seen + strlen("<dict><key>Kext Request Predicate</key>"));
    CHECK(strcmp(key, "Kext Request Predicate") == 0);
    at = between(at, "<string>", "</string>", value, sizeof(value));
    CHECK(strcmp(value, "loadfilesetkc") == 0);
    at = between(at, "<key>", "</key>", key, sizeof(key));
    CHECK(strcmp(key, "Kext Request Arguments") == 0);
    at = between(at, "<dict><key>", "</key>", key, sizeof(key));
    CHECK(strcmp(key, "Codeless Personalities") == 0);
    CHECK(at && strcmp(at, "<array/></dict></dict>") == 0);

    /* The kernel refuses it, as it does for a program without the entitlement. */
    CHECK(run(KERN_SUCCESS, kRefused) == 1);
    CHECK(calls == 1);
    /* The message does not arrive; what would have been the result was never written. */
    CHECK(run(kUnreachable, KERN_SUCCESS) == 1);
    CHECK(calls == 1);
    CHECK(run(kUnreachable, kRefused) == 1);
    /* And after a refusal it is taken again, as after a restart. */
    CHECK(run(KERN_SUCCESS, KERN_SUCCESS) == 0);

    printf("kernelmanagerd: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
