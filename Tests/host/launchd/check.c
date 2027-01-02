/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for Services/launchd: property-list parser and writer,
 * definition validation, the service state table, the runtime, domains,
 * spawn requests, logging, allocation-failure sweeps and a mutating fuzzer,
 * built with AddressSanitizer and UndefinedBehaviorSanitizer by run.sh.
 */

#include "check.h"
#include "fake_platform.h"
#include "launchd.h"
#include "platform.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int checks;
int failures;

static const char seed_xml[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                               "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                               "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                               "<plist version=\"1.0\">\n"
                               "<dict>\n"
                               "  <key>Label</key><string>com.example.seed</string>\n"
                               "  <key>ProgramArguments</key><array><string>/bin/echo</string>"
                               "<string>hi &amp; bye</string></array>\n"
                               "  <key>Count</key><integer>-42</integer>\n"
                               "  <key>Real</key><real>3.5</real>\n"
                               "  <key>On</key><true/>\n"
                               "  <key>Off</key><false/>\n"
                               "  <key>Blob</key><data>aGVsbG8=</data>\n"
                               "  <key>When</key><date>2020-01-02T03:04:05Z</date>\n"
                               "</dict>\n"
                               "</plist>\n";

static const unsigned char seed_bplist[] = {
    0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd5, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
    0x07, 0x0a, 0x0b, 0x0c, 0x55, 0x4c, 0x61, 0x62, 0x65, 0x6c, 0x5f, 0x10, 0x10, 0x50, 0x72,
    0x6f, 0x67, 0x72, 0x61, 0x6d, 0x41, 0x72, 0x67, 0x75, 0x6d, 0x65, 0x6e, 0x74, 0x73, 0x5b,
    0x52, 0x65, 0x73, 0x75, 0x6c, 0x74, 0x4c, 0x69, 0x6d, 0x69, 0x74, 0x59, 0x52, 0x75, 0x6e,
    0x41, 0x74, 0x4c, 0x6f, 0x61, 0x64, 0x55, 0x55, 0x6d, 0x61, 0x73, 0x6b, 0x5f, 0x10, 0x0f,
    0x63, 0x6f, 0x6d, 0x2e, 0x65, 0x78, 0x61, 0x6d, 0x70, 0x6c, 0x65, 0x2e, 0x62, 0x69, 0x6e,
    0xa2, 0x08, 0x09, 0x59, 0x2f, 0x62, 0x69, 0x6e, 0x2f, 0x65, 0x63, 0x68, 0x6f, 0x52, 0x68,
    0x69, 0x65, 0x00, 0x68, 0x00, 0xe9, 0x00, 0x6c, 0x00, 0x6c, 0x00, 0x6f, 0x09, 0x10, 0x12,
    0x08, 0x13, 0x19, 0x2c, 0x38, 0x42, 0x48, 0x5a, 0x5d, 0x67, 0x6a, 0x75, 0x76, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0d, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x78,
};

static struct plist *parse_text(const struct alloc *mem, const char *text, const char **why)
{
    return plist_parse(mem, (const unsigned char *)text, strlen(text), why);
}

static bool rejected(const struct alloc *mem, const char *text)
{
    const char *why = NULL;
    struct plist *p = parse_text(mem, text, &why);

    if (p != NULL) {
        plist_free(mem, p);
        return false;
    }
    return why != NULL && *why != '\0';
}

static bool rejected_bytes(const struct alloc *mem, const unsigned char *bytes, size_t len)
{
    struct plist *p = plist_parse(mem, bytes, len, NULL);

    if (p != NULL) {
        plist_free(mem, p);
        return false;
    }
    return true;
}

static void oom_sweep_xml(const char *text)
{
    struct fake_platform f;
    struct alloc mem;
    long fail;
    bool finished = false;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    for (fail = 1; fail < 4000 && !finished; fail++) {
        const char *why = NULL;
        struct plist *p;

        f.fail_at = fail;
        f.alloc_calls = 0;
        f.failed_allocs = 0;
        p = parse_text(&mem, text, &why);
        if (p != NULL) {
            plist_free(&mem, p);
        }
        CHECK_INT(f.live, 0);
        if (f.failed_allocs == 0) {
            finished = true;
        }
    }
    CHECK(finished);
    fake_platform_free(&f);
}

static void oom_sweep_binary(const unsigned char *bytes, size_t len)
{
    struct fake_platform f;
    struct alloc mem;
    long fail;
    bool finished = false;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    for (fail = 1; fail < 4000 && !finished; fail++) {
        struct plist *p;

        f.fail_at = fail;
        f.alloc_calls = 0;
        f.failed_allocs = 0;
        p = plist_parse(&mem, bytes, len, NULL);
        if (p != NULL) {
            plist_free(&mem, p);
        }
        CHECK_INT(f.live, 0);
        if (f.failed_allocs == 0) {
            finished = true;
        }
    }
    CHECK(finished);
    fake_platform_free(&f);
}

static uint64_t rng_state = 0x123456789abcdefull;

static uint32_t rng_next(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (uint32_t)rng_state;
}

static void fuzz_seed(const unsigned char *seed, size_t seed_len, bool binary)
{
    struct fake_platform f;
    struct alloc mem;
    unsigned char buf[8192];
    const char *seconds_env = getenv("LAUNCHD_PLIST_FUZZ_SECONDS");
    long seconds = seconds_env != NULL ? atol(seconds_env) : 0;
    struct timespec start, now;
    int iter;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (iter = 0;; iter++) {
        size_t len = seed_len;
        int mutations = 1 + (int)(rng_next() % 8);
        int m;
        struct plist *p;

        if (seconds > 0) {
            if ((iter & 63) == 0) {
                clock_gettime(CLOCK_MONOTONIC, &now);
                if (now.tv_sec - start.tv_sec >= seconds) {
                    break;
                }
            }
        }
        else if (iter >= 2000) {
            break;
        }
        if (seed_len > sizeof(buf)) {
            break;
        }
        memcpy(buf, seed, seed_len);
        for (m = 0; m < mutations; m++) {
            uint32_t r = rng_next();
            size_t at = r % len;

            buf[at] = (unsigned char)(r >> 16);
        }
        if (rng_next() % 4 == 0) {
            len = rng_next() % (len + 1);
        }
        p = plist_parse(&mem, buf, len, NULL);
        if (p != NULL) {
            plist_free(&mem, p);
        }
    }
    (void)binary;
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_xml_basic(void)
{
    struct fake_platform f;
    struct alloc mem;
    struct plist *p;
    const struct plist *v;
    size_t out_len = 0;
    char *xml;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    p = parse_text(&mem, seed_xml, NULL);
    CHECK(p != NULL);
    if (p == NULL) {
        fake_platform_free(&f);
        return;
    }
    v = plist_dict_get(p, "Label");
    CHECK(v != NULL && v->type == PLIST_STRING);
    CHECK(v != NULL && strcmp(v->u.string.bytes, "com.example.seed") == 0);
    v = plist_dict_get(p, "ProgramArguments");
    CHECK(v != NULL && v->type == PLIST_ARRAY);
    CHECK(v != NULL && v->u.array.count == 2);
    CHECK(v != NULL && strcmp(v->u.array.items[1]->u.string.bytes, "hi & bye") == 0);
    v = plist_dict_get(p, "Count");
    CHECK(v != NULL && v->type == PLIST_INTEGER && v->u.integer == -42);
    v = plist_dict_get(p, "Real");
    CHECK(v != NULL && v->type == PLIST_REAL && v->u.real == 3.5);
    v = plist_dict_get(p, "On");
    CHECK(v != NULL && v->type == PLIST_BOOL && v->u.boolean);
    v = plist_dict_get(p, "Off");
    CHECK(v != NULL && v->type == PLIST_BOOL && !v->u.boolean);
    v = plist_dict_get(p, "Blob");
    CHECK(v != NULL && v->type == PLIST_DATA && v->u.data.len == 5);
    CHECK(v != NULL && memcmp(v->u.data.bytes, "hello", 5) == 0);
    v = plist_dict_get(p, "When");
    CHECK(v != NULL && v->type == PLIST_DATE);
    CHECK(plist_dict_get(p, "Missing") == NULL);

    xml = plist_write_xml(&mem, p, &out_len);
    CHECK(xml != NULL && out_len > 0);
    if (xml != NULL) {
        const char *why = NULL;
        struct plist *q = plist_parse(&mem, (const unsigned char *)xml, out_len, &why);

        CHECK(q != NULL);
        if (q != NULL) {
            const struct plist *q1 = plist_dict_get(q, "Label");
            const struct plist *q2 = plist_dict_get(q, "Count");
            const struct plist *q3 = plist_dict_get(q, "Blob");

            CHECK(q1 != NULL && strcmp(q1->u.string.bytes, "com.example.seed") == 0);
            CHECK(q2 != NULL && q2->u.integer == -42);
            CHECK(q3 != NULL && q3->u.data.len == 5);
            plist_free(&mem, q);
        }
        mem.free(mem.ctx, xml);
    }
    plist_free(&mem, p);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

/* An exponent costs nothing: 8000 of these took launchd seconds. */
static void test_exponents(const struct alloc *mem)
{
    static const struct {
        const char *text;
        double value;
    } cases[] = {
        {"1e-99999", 0.0}, {"0e99999", 0.0},   {"-0e-99999", 0.0},
        {"1e-400", 0.0},   {"125e-2", 1.25},   {"1.25e2", 125.0},
        {"1e300", 1e300},  {"0.00001e5", 1.0}, {"100000e-5", 1.0},
    };
    static char text[8000 * 27 + 64];
    size_t length = 0;
    struct plist *p;
    clock_t before;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char one[80];
        double off;

        snprintf(one, sizeof(one), "<plist><real>%s</real></plist>", cases[i].text);
        p = plist_parse(mem, (const unsigned char *)one, strlen(one), NULL);
        CHECK(p != NULL && p->type == PLIST_REAL);
        off = p != NULL ? p->u.real - cases[i].value : 1.0;
        CHECK(off <= cases[i].value * 1e-12 && -off <= cases[i].value * 1e-12);
        plist_free(mem, p);
    }
    CHECK(rejected(mem, "<plist><real>1e99999</real></plist>"));

    length += (size_t)sprintf(text, "<plist><array>");
    for (int i = 0; i < 4000; i++) {
        length += (size_t)sprintf(text + length, "<real>1e-99999</real>");
    }
    length += (size_t)sprintf(text + length, "</array></plist>");
    before = clock();
    p = plist_parse(mem, (const unsigned char *)text, length, NULL);
    /* It is some 30 ms with the sanitizers, and was over 1 s without them. */
    CHECK(clock() - before < CLOCKS_PER_SEC / 2);
    CHECK(p != NULL);
    plist_free(mem, p);
}

static void test_xml_rejections(void)
{
    struct fake_platform f;
    struct alloc mem;
    char big[MAX_STRING + 200];
    char deep[4096];
    size_t i, n = 0;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    CHECK(rejected(&mem, ""));
    CHECK(rejected(&mem, "hello"));
    CHECK(rejected(&mem, "<plist><dict></dict>"));
    CHECK(rejected(&mem, "<plist><string>a</string></plist> trailing"));
    CHECK(rejected(&mem, "<plist><string>a</array></plist>"));
    CHECK(rejected(&mem, "<plist><dict><string>x</string><string>y</string></dict></plist>"));
    CHECK(rejected(&mem, "<plist><dict><key>a</key></dict></plist>"));
    CHECK(rejected(&mem, "<plist><dict><key>a</key><true/><key>a</key><false/></dict></plist>"));
    CHECK(rejected(&mem, "<plist><string>&bogus;</string></plist>"));
    CHECK(rejected(&mem, "<plist><string>&#0;</string></plist>"));
    CHECK(rejected(&mem, "<plist><integer>99999999999999999999</integer></plist>"));
    CHECK(rejected(&mem, "<plist><integer>12x</integer></plist>"));
    CHECK(rejected(&mem, "<plist><real>1e999</real></plist>"));
    test_exponents(&mem);
    CHECK(rejected(&mem, "<plist><real>nan</real></plist>"));
    CHECK(rejected(&mem, "<plist><data>!!!!</data></plist>"));
    CHECK(rejected(&mem, "<plist><date>2020-13-02T03:04:05Z</date></plist>"));
    CHECK(rejected(&mem, "<plist><date>not a date</date></plist>"));
    CHECK(rejected(&mem, "<plist><unknown/></plist>"));
    {
        static const unsigned char nul_xml[] = "<plist><string>a\0b</string></plist>";
        const char *why = NULL;
        struct plist *p = plist_parse(&mem, nul_xml, sizeof(nul_xml) - 1, &why);

        CHECK(p == NULL && why != NULL);
        if (p != NULL)
            plist_free(&mem, p);
    }
    CHECK(rejected(&mem, "<plist></plist>"));
    CHECK(rejected(&mem, "<!-- c -->"));
    CHECK(rejected(&mem, "<plist><true>yes</true></plist>"));
    CHECK(rejected(&mem, "<plist><string>a<!-- unterminated</string></plist>"));
    CHECK(rejected(&mem, "<plist><dict><key>a</key><string>b</string>"));
    CHECK(rejected(&mem, "<other><string>a</string></other>"));

    /* Nesting deeper than MAX_PLIST_DEPTH. */
    n = 0;
    memcpy(deep + n, "<plist>", 7);
    n += 7;
    for (i = 0; i < MAX_PLIST_DEPTH + 2; i++) {
        memcpy(deep + n, "<array>", 7);
        n += 7;
    }
    memcpy(deep + n, "<string>x</string>", 18);
    n += 18;
    for (i = 0; i < MAX_PLIST_DEPTH + 2; i++) {
        memcpy(deep + n, "</array>", 8);
        n += 8;
    }
    memcpy(deep + n, "</plist>", 8);
    n += 8;
    deep[n] = '\0';
    CHECK(rejected(&mem, deep));

    /* A string longer than MAX_STRING. */
    memcpy(big, "<plist><string>", 16);
    memset(big + 16, 'a', sizeof(big) - 16);
    memcpy(big + 16 + MAX_STRING + 20, "</string></plist>", 18);
    CHECK(rejected(&mem, big));

    /* Valid boundaries. */
    {
        const char *ok_min = "<plist><integer>-9223372036854775808</integer></plist>";
        struct plist *p = parse_text(&mem, ok_min, NULL);

        CHECK(p != NULL && p->type == PLIST_INTEGER && p->u.integer == INT64_MIN);
        if (p != NULL)
            plist_free(&mem, p);
    }
    {
        const char *ok_ent = "<plist><string>a&amp;&lt;&gt;&quot;&apos;&#65;&#x42;\xc3\xa9"
                             "</string></plist>";
        struct plist *p = parse_text(&mem, ok_ent, NULL);

        CHECK(p != NULL && strcmp(p->u.string.bytes, "a&<>\"'AB\xc3\xa9") == 0);
        if (p != NULL)
            plist_free(&mem, p);
    }
    {
        struct plist *p = parse_text(&mem, "<plist><dict/></plist>", NULL);

        CHECK(p != NULL && p->type == PLIST_DICT && p->u.dict.count == 0);
        if (p != NULL)
            plist_free(&mem, p);
    }
    {
        struct plist *p = parse_text(&mem, "<plist><array/></plist>", NULL);

        CHECK(p != NULL && p->type == PLIST_ARRAY && p->u.array.count == 0);
        if (p != NULL)
            plist_free(&mem, p);
    }
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_binary(void)
{
    struct fake_platform f;
    struct alloc mem;
    struct plist *p;
    size_t cut;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    p = plist_parse(&mem, seed_bplist, sizeof(seed_bplist), NULL);
    CHECK(p != NULL);
    if (p != NULL) {
        const struct plist *v = plist_dict_get(p, "Label");
        const struct plist *a = plist_dict_get(p, "ProgramArguments");
        const struct plist *r = plist_dict_get(p, "ResultLimit");

        CHECK(v != NULL && strcmp(v->u.string.bytes, "com.example.bin") == 0);
        CHECK(a != NULL && a->type == PLIST_ARRAY && a->u.array.count == 2);
        CHECK(a != NULL && strcmp(a->u.array.items[1]->u.string.bytes, "hi") == 0);
        CHECK(r != NULL && strcmp(r->u.string.bytes, "h\xc3\xa9llo") == 0);
        v = plist_dict_get(p, "RunAtLoad");
        CHECK(v != NULL && v->type == PLIST_BOOL && v->u.boolean);
        v = plist_dict_get(p, "Umask");
        CHECK(v != NULL && v->type == PLIST_INTEGER && v->u.integer == 18);
        plist_free(&mem, p);
    }
    for (cut = 0; cut < sizeof(seed_bplist); cut++) {
        CHECK(rejected_bytes(&mem, seed_bplist, cut));
    }
    {
        unsigned char copy[sizeof(seed_bplist)];

        memcpy(copy, seed_bplist, sizeof(copy));
        copy[sizeof(copy) - 32 + 6] = 3; /* bad offset width */
        CHECK(rejected_bytes(&mem, copy, sizeof(copy)));
        memcpy(copy, seed_bplist, sizeof(copy));
        copy[sizeof(copy) - 32 + 7] = 3; /* bad ref width */
        CHECK(rejected_bytes(&mem, copy, sizeof(copy)));
        memcpy(copy, seed_bplist, sizeof(copy));
        copy[sizeof(copy) - 32 + 16] = 0xff; /* top object out of range */
        CHECK(rejected_bytes(&mem, copy, sizeof(copy)));
        memcpy(copy, seed_bplist, sizeof(copy));
        copy[8] = 0xdf; /* dict refs run past the object */
        CHECK(rejected_bytes(&mem, copy, sizeof(copy)));
    }
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

/* A binary list can hold any double as a date. */
static void test_date_writing(void)
{
    static const struct {
        double date;
        const char *text;
    } cases[] = {
        {0.0, "<date>2001-01-01T00:00:00Z</date>"},
        {-0.5, "<date>2000-12-31T23:59:59Z</date>"},
        {-978307200.0, "<date>1970-01-01T00:00:00Z</date>"},
        {252423993599.0, "<date>9999-12-31T23:59:59Z</date>"},
        {-978307201.0, NULL},
        {252423993600.0, NULL},
        {1e300, NULL},
        {-1e300, NULL},
        {(double)NAN, NULL},
        {(double)INFINITY, NULL},
    };
    struct fake_platform f;
    struct alloc mem;
    size_t i;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct plist p;
        size_t length = 0;
        char *xml;

        memset(&p, 0, sizeof(p));
        p.type = PLIST_DATE;
        p.u.date = cases[i].date;
        xml = plist_write_xml(&mem, &p, &length);
        if (cases[i].text == NULL) {
            CHECK(xml == NULL);
        }
        else {
            CHECK(xml != NULL && strstr(xml, cases[i].text) != NULL);
        }
        if (xml != NULL) {
            mem.free(mem.ctx, xml);
        }
    }
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_oom_and_fuzz(void)
{
    oom_sweep_xml(seed_xml);
    oom_sweep_binary(seed_bplist, sizeof(seed_bplist));
    fuzz_seed((const unsigned char *)seed_xml, strlen(seed_xml), false);
    fuzz_seed(seed_bplist, sizeof(seed_bplist), true);
}

void run_plist_tests(void)
{
    test_xml_basic();
    test_xml_rejections();
    test_binary();
    test_date_writing();
    test_oom_and_fuzz();
}

int main(void)
{
    run_hash_tests();
    run_log_tests();
    run_console_tests();
    run_map_tests();
    run_plist_tests();
    run_definition_tests();
    run_state_tests();
    run_runtime_tests();
    run_jobwire_tests();
    run_endpoint_tests();
    run_process_tests();
    run_manage_tests();
    run_model_tests();
    run_whole_tests();
    run_activity_tests();
    run_control_plain_tests();
    run_events_tests();
    printf("launchd: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
