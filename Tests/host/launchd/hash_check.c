/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The hash of names: the test vectors of SipHash-2-4, and that every run of launchd has
 * another key wherever a user chooses the name.
 */

#include "check.h"
#include "endpoint.h"
#include "fake_platform.h"
#include "hash.h"
#include "launchd.h"

#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/*
 * The message is the bytes 0, 1, 2 and so on, as many as the index says, and so is the key.
 * The first 8 are the scope. That of 15 bytes is the example of the paper, appendix A.
 */
static void test_vectors(void)
{
    static const uint64_t key[2] = {0x0706050403020100ull, 0x0f0e0d0c0b0a0908ull};
    /* For 8 to 63 bytes. */
    static const uint64_t want[] = {
        0x93f5f5799a932462ull, 0x9e0082df0ba9e4b0ull, 0x7a5dbbc594ddb9f3ull, 0xf4b32f46226bada7ull,
        0x751e8fbc860ee5fbull, 0x14ea5627c0843d90ull, 0xf723ca908e7af2eeull, 0xa129ca6149be45e5ull,
        0x3f2acc7f57c29bdbull, 0x699ae9f52cbe4794ull, 0x4bc1b3f0968dd39cull, 0xbb6dc91da77961bdull,
        0xbed65cf21aa2ee98ull, 0xd0f2cbb02e3b67c7ull, 0x93536795e3a33e88ull, 0xa80c038ccd5ccec8ull,
        0xb8ad50c6f649af94ull, 0xbce192de8a85b8eaull, 0x17d835b85bbb15f3ull, 0x2f2e6163076bcfadull,
        0xde4daaaca71dc9a5ull, 0xa6a2506687956571ull, 0xad87a3535c49ef28ull, 0x32d892fad841c342ull,
        0x7127512f72f27cceull, 0xa7f32346f95978e3ull, 0x12e0b01abb051238ull, 0x15e034d40fa197aeull,
        0x314dffbe0815a3b4ull, 0x027990f029623981ull, 0xcadcd4e59ef40c4dull, 0x9abfd8766a33735cull,
        0x0e3ea96b5304a7d0ull, 0xad0c42d6fc585992ull, 0x187306c89bc215a9ull, 0xd4a60abcf3792b95ull,
        0xf935451de4f21df2ull, 0xa9538f0419755787ull, 0xdb9acddff56ca510ull, 0xd06c98cd5c0975ebull,
        0xe612a3cb9ecba951ull, 0xc766e62cfcadaf96ull, 0xee64435a9752fe72ull, 0xa192d576b245165aull,
        0x0a8787bf8ecb74b2ull, 0x81b3e73d20b49b6full, 0x7fa8220ba3b2eceaull, 0x245731c13ca42499ull,
        0xb78dbfaf3a8d83bdull, 0xea1ad565322a1a0bull, 0x60e61c23a3795013ull, 0x6606d7e446282b93ull,
        0x6ca4ecb15c5f91e1ull, 0x9f626da15c9625f3ull, 0xe51b38608ef25f57ull, 0x958a324ceb064572ull,
    };
    char string[64];

    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        for (size_t k = 0; k < i; k++) {
            string[k] = (char)(8 + k);
        }
        string[i] = '\0';
        CHECK(hash_with_key(key, key[0], string) == want[i]);
    }
}

static void test_scopes(void)
{
    char high[] = {(char)0xff, (char)0x80, '\0'};

    CHECK(hash_string(1, "a") == hash_string(1, "a"));
    CHECK(hash_string(1, "a") != hash_string(2, "a"));
    CHECK(hash_string(1, "a") != hash_string(1, "b"));
    CHECK(hash_string(0, "") != hash_string(1, ""));
    CHECK(hash_string(0, high) != hash_string(0, "\x7f"));
}

struct keys {
    uint64_t label;
    uint64_t name;
};

/* What a table of labels and one of Mach names have as the key of one name. */
static struct keys keys_of_run(void)
{
    struct keys keys = {0, 0};
    struct fake_platform f;
    struct endpoint_domain *names;
    struct domain domain;
    struct service *service;
    struct alloc mem;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    domain_init_system(&domain);
    service = mem.alloc(mem.ctx, sizeof(*service));
    names = endpoint_domain_create(&f.p);
    if (service != NULL && names != NULL) {
        memset(service, 0, sizeof(*service));
        strcpy(service->def.label, "com.test.a");
        domain_add(&domain, &mem, service);
        keys.label = service->by_label.key;
        if (endpoint_add_service(names, 1, "com.test.a", false, "com.test.a", false, false) == 0) {
            keys.name = endpoint_find(names, "com.test.a")->by_name.key;
        }
    }
    endpoint_domain_destroy(names);
    domain_free(&mem, &domain);
    fake_platform_free(&f);
    return keys;
}

/* The key is made by the first use, so each child is a run of its own. */
static void test_runs(void)
{
    struct keys runs[2] = {{0, 0}, {0, 0}};

    fflush(NULL);
    for (int i = 0; i < 2; i++) {
        int ends[2];
        int status = -1;
        pid_t pid;

        if (pipe(ends) != 0) {
            CHECK(false);
            return;
        }
        pid = fork();
        if (pid == 0) {
            struct keys keys = keys_of_run();

            _exit(write(ends[1], &keys, sizeof(keys)) == (ssize_t)sizeof(keys) ? 0 : 1);
        }
        close(ends[1]);
        CHECK_INT(read(ends[0], &runs[i], sizeof(runs[i])), sizeof(runs[i]));
        close(ends[0]);
        CHECK(waitpid(pid, &status, 0) == pid && status == 0);
    }
    CHECK(runs[0].label != 0 && runs[0].name != 0);
    CHECK(runs[0].label != runs[1].label);
    CHECK(runs[0].name != runs[1].name);
}

/* Before all other tests: nothing may have used the hash yet. */
void run_hash_tests(void)
{
    test_runs();
    test_vectors();
    test_scopes();
}
