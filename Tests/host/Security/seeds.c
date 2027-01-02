/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * seeds <folder>: what fuzz.c starts from, a file each. The certificates of the probes
 * that ran on a Mac, and one certificate for each extension and each form of a name that
 * Security reads. No signature in them is a real one.
 *
 * An element is written as its tag and then {elements}, :hex; or 'text'.
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../probes/security/certificates/vectors.h"

static unsigned digit(char c)
{
    return (unsigned)(isdigit((unsigned char)c) ? c - '0' : toupper((unsigned char)c) - 'A' + 10);
}

static size_t elements(const char **at, unsigned char *out);

static size_t element(const char **at, unsigned char *out)
{
    unsigned char content[8192];
    size_t size = 0, head = 2;

    out[0] = (unsigned char)(digit((*at)[0]) << 4 | digit((*at)[1]));
    *at += 2;
    if (**at == '{') {
        (*at)++;
        size = elements(at, content);
        (*at)++;
    }
    else if (**at == '\'') {
        for ((*at)++; **at != '\''; (*at)++) {
            content[size++] = (unsigned char)**at;
        }
        (*at)++;
    }
    else {
        for ((*at)++; **at != ';'; *at += 2) {
            content[size++] = (unsigned char)(digit((*at)[0]) << 4 | digit((*at)[1]));
        }
        (*at)++;
    }
    if (size < 128) {
        out[1] = (unsigned char)size;
    }
    else {
        out[1] = 0x82;
        out[2] = (unsigned char)(size >> 8);
        out[3] = (unsigned char)size;
        head = 4;
    }
    if (size >= 128 && size < 256) {
        out[1] = 0x81;
        out[2] = (unsigned char)size;
        head = 3;
    }
    memcpy(out + head, content, size);
    return head + size;
}

static size_t elements(const char **at, unsigned char *out)
{
    size_t size = 0;

    while (**at != '\0' && **at != '}') {
        size += element(at, out + size);
    }
    return size;
}

static void write_seed(const char *folder, const char *name, const void *bytes, size_t size)
{
    char path[1024];
    FILE *file;

    snprintf(path, sizeof(path), "%s/%s", folder, name);
    file = fopen(path, "wbx");
    if (file == NULL || fwrite(bytes, 1, size, file) != size || fclose(file) != 0) {
        perror(path);
        exit(1);
    }
}

#define NAME "31{30{06:550403;0C'name'}}"
#define SUBJECT                                                                                    \
    "30{31{30{06:550406;13'GB'}}31{30{06:55040A;0C'organisation'}}31{30{06:55040B;0C'unit'}}" NAME \
    "31{30{06:2A864886F70D010901;16'name@example.com'}}}"
#define ALGORITHM "30{06:2A8648CE3D040302;}"
#define KEY "30{30{06:2A8648CE3D0201;06:2A8648CE3D030107;}03:0004010203;}"
#define RSA_KEY "30{30{06:2A864886F70D010101;05:;}03:003009020400C0FFEE020103;}"

static void certificate(const char *folder, const char *name, const char *version,
                        const char *serial, const char *dates, const char *subject, const char *key,
                        const char *extensions)
{
    char text[8192];
    const char *at = text;
    unsigned char bytes[8192];
    size_t size;

    snprintf(text, sizeof(text),
             "30{30{%s02:%s;" ALGORITHM "30{" NAME "}30{%s}%s%s%s}" ALGORITHM
             "03:003006020101020101;}",
             version, serial, dates, subject, key, extensions);
    size = elements(&at, bytes);
    write_seed(folder, name, bytes, size);
}

/* The forms of a GeneralName. */
#define GENERAL_NAMES                                                                              \
    "82'www.example.com'82'*.example.com'81'name@example.com'86'http://example.com/a'"             \
    "87:C0000201;87:20010DB8000000000000000000000001;88:2A0304;"                                   \
    "A4{30{" NAME "}}A0{06:2B060104018237140203;A0{0C'name@REALM'}}A5{A1{0C'party'}}"

static const struct {
    const char *name;
    const char *identifier;
    const char *value;
} extensions[] = {
    {"subject-key", "551D0E", "04:0102030405060708090A0B0C0D0E0F1011121314;"},
    {"key-usage", "551D0F", "03:0106;"},
    {"key-usage-two-bytes", "551D0F", "03:070080;"},
    {"private-key-usage-period", "551D10", "30{80'20200101000000Z'81'20300101000000Z'}"},
    {"subject-alternative-name", "551D11", "30{" GENERAL_NAMES "}"},
    {"issuer-alternative-name", "551D12", "30{" GENERAL_NAMES "}"},
    {"basic-constraints", "551D13", "30{01:FF;02:03;}"},
    {"name-constraints", "551D1E",
     "30{A0{30{82'example.com'}30{87:C0000200FFFFFF00;}30{81'example.com'}30{A4{30{" NAME
     "}}}}A1{30{82'.example.org'80:00;}30{86'.example.net'}}}"},
    {"crl-points", "551D1F",
     "30{30{A0{A0{86'http://example.com/list'}}81:0106;A2{86'http://example.com/issuer'}}"
     "30{A0{A1{30{06:550403;0C'list'}}}}}"},
    {"policies", "551D20",
     "30{30{06:2A0304;30{30{06:2B06010505070201;16'http://example.com/cps'}"
     "30{06:2B06010505070202;30{30{0C'organisation'30{02:01;02:02;}}0C'text'}}}}30{06:551D2000;}}"},
    {"policy-mappings", "551D21", "30{30{06:2A0304;06:2A0305;}30{06:2A0306;06:2A0307;}}"},
    {"authority-key", "551D23", "30{80:01020304;A1{82'example.com'}82:0102;}"},
    {"policy-constraints", "551D24", "30{80:01;81:02;}"},
    {"extended-key-usage", "551D25",
     "30{06:2B06010505070301;06:2B06010505070302;06:2A864886F76364040E;06:551D2500;}"},
    {"inhibit-any-policy", "551D36", "02:02;"},
    {"authority-access", "2B06010505070101",
     "30{30{06:2B06010505073001;86'http://example.com/ocsp'}"
     "30{06:2B06010505073002;86'http://example.com/issuer'}}"},
    {"subject-access", "2B0601050507010B",
     "30{30{06:2B06010505073005;86'http://example.com/all'}}"},
    {"netscape-type", "6086480186F8420101", "03:0006;"},
    {"entrust-version", "2A864886F67D074100", "30{1B'V7.1'03:0780;}"},
    {"escrow-marker", "2A864886F76364051701", "05:;"},
    {"ocsp-no-check", "2B0601050507300105", "05:;"},
    {"qualified-statements", "2B06010505070103",
     "30{30{06:04008E460101;}30{06:04008E460106;30{06:04008E46010601;06:04008E46010602;}}"
     "30{06:04008E460107;30{13'GB'13'DE'}}30{06:04008E460102;30{13'EUR'02:01;02:02;}}"
     "30{06:04008E460105;30{30{16'https://example.com/en'13'en'}}}"
     "30{06:2B06010505070B02;30{06:04008BEC490101;}}}"},
    {"timestamps", "2B06010401D679020402",
     "04:0031002F0001020304050607080910111213141516171819202122232425262728293031"
     "0000018000000000000004030000;"},
    {"component-type", "2A864886F763640B01", "16'component'"},
    {"component-attributes", "2A864886F763640B03",
     "30{A1{01:FF;}A2{05:;}A3{02:0102;}A4{04:010203;}A5{06:2A0304;}A6{03:0001;}A7{0C'text'}"
     "A8{13'text'}A9{17'260101000000Z'}AA{18'20260101000000Z'}AB{0A:01;}}"},
    {"accessory-3", "2A864886F763640624",
     "04:0102030405060708091011121314151617181920212223242526272829303132;"},
    {"accessory-4", "2A864886F76364064701", "04:0102030405060708091011121314;"},
    {"software-1", "2A864886F76364063B01", "04:010203;"},
    {"software-2", "2A864886F76364063B02", "04:010203;"},
    {"developer-date", "2A864886F763640621", "0C'20260101000000Z'"},
    {"marker", "2A864886F7636406010D", "05:;"},
    {"marker-number", "2A864886F7636406010D", "02:03;"},
    {"marker-text", "2A864886F7636406010D", "0C:70726F64;"},
    {"marker-not-utf8", "2A864886F7636406010D", "0C:FFFE;"},
    {"marker-data", "2A864886F7636406010D", "04:010203;"},
    /* A tag of more than one byte, and then no content: it does not decode. */
    {"marker-damaged", "2A864886F7636406010D", "1F:01;"},
    {"unknown", "2A03040506", "30{30{}A0{31{}}1E:004100420043;80:01;}"},
};

int main(int argc, char **argv)
{
    static const char dates[] = "17'260101000000Z'18'20600101000000Z'";
    static const char v3[] = "A0{02:02;}";
    const char *folder = argc == 2 ? argv[1] : NULL;
    char list[8192] = "A3{30{";
    size_t used = strlen(list);

    if (folder == NULL) {
        fprintf(stderr, "usage: seeds <folder>\n");
        return 2;
    }
#define PROBE(name) write_seed(folder, "probe-" #name, name##_der, sizeof(name##_der))
    PROBE(root);
    PROBE(rich);
    PROBE(organisation);
    PROBE(unit);
    PROBE(town);
    PROBE(empty_subject);
    PROBE(email_subject);
    PROBE(unicode);
    PROBE(control);
    PROBE(ec_384);
    PROBE(weak);
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
        char one[2048], alone[2200];

        for (int critical = 0; critical < 2; critical++) {
            char name[128];

            snprintf(one, sizeof(one), "30{06:%s;%s04{%s}}", extensions[i].identifier,
                     critical ? "01:FF;" : "", extensions[i].value);
            snprintf(alone, sizeof(alone), "A3{30{%s}}", one);
            snprintf(name, sizeof(name), "%s%s", extensions[i].name, critical ? "-critical" : "");
            certificate(folder, name, v3, "01", dates, SUBJECT, KEY, alone);
            if (critical == 0) {
                used += (size_t)snprintf(list + used, sizeof(list) - used, "%s", one);
            }
        }
    }
    snprintf(list + used, sizeof(list) - used, "}}");
    certificate(folder, "all-extensions", v3, "01", dates, SUBJECT, KEY, list);
    certificate(folder, "version-1", "", "01", dates, SUBJECT, RSA_KEY, "");
    certificate(folder, "version-2", "A0{02:01;}", "00FF", dates, SUBJECT, RSA_KEY,
                "81:0001;82:0002;");
    certificate(folder, "accessory-2", v3, "0102AA030405AA06AA0708AA090A0B", dates, SUBJECT,
                RSA_KEY, "");
    certificate(folder, "no-subject", v3, "01", dates, "30{}", KEY, "");
    certificate(folder, "other-dates", v3, "01", "17'5001010000Z'17'491231235959+0100'", SUBJECT,
                KEY, "");
    certificate(folder, "other-strings", v3, "01", dates,
                "30{31{30{06:550403;1E:00410042;}30{06:55040A;14'name'}}31{30{06:550403;"
                "1C:0000004100000042;}}31{30{06:550407;16'town'}}31{30{06:550408;1A'state'}}}",
                KEY, "");
    return 0;
}
