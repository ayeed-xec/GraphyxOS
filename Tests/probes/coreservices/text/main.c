// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The Text Encoding Converter and its sniffers on inputs of our own, and UCKeyTranslate with a
// small keyboard table that this file builds.

#include "../coreservices.h"

#define ENCODINGS_MAX 512

static void encodings(void)
{
    static TextEncoding list[ENCODINGS_MAX];
    ItemCount count = 0;
    ItemCount got = 0;

    OSStatus status = TECCountAvailableTextEncodings(&count);
    probe_note("encoding-count", "status=%d count=%lu", (int)status, (unsigned long)count);
    status = TECGetAvailableTextEncodings(list, ENCODINGS_MAX, &got);
    probe_note("encoding-list", "status=%d count=%lu", (int)status, (unsigned long)got);
    for (ItemCount i = 0; i < got && i < ENCODINGS_MAX; i++)
        probe_note("encoding", "n=%lu value=%#x", (unsigned long)i, (unsigned)list[i]);
    got = 0;
    status = TECGetAvailableTextEncodings(list, 1, &got);
    probe_note("encoding-list", "case=room-for-one status=%d count=%lu", (int)status,
               (unsigned long)got);
}

static void convert(const char *check, TextEncoding from, TextEncoding to, const void *input,
                    size_t length, size_t room)
{
    unsigned char output[256];
    char hex[TEXT_SIZE];
    TECObjectRef converter = NULL;
    ByteCount used = 0;
    ByteCount made = 0;

    memset(output, 0, sizeof(output));
    OSStatus status = TECCreateConverter(&converter, from, to);
    if (status != noErr) {
        probe_note("convert", "case=%s create=%d", check, (int)status);
        return;
    }
    status = TECConvertText(converter, input, length, &used, output, room, &made);
    probe_note("convert", "case=%s status=%d used=%lu made=%lu output=%s", check, (int)status,
               (unsigned long)used, (unsigned long)made,
               hex_of(output, made <= sizeof(output) ? made : 0, hex));
    memset(output, 0, sizeof(output));
    made = 0;
    status = TECFlushText(converter, output, sizeof(output), &made);
    probe_note("convert-flush", "case=%s status=%d made=%lu output=%s", check, (int)status,
               (unsigned long)made, hex_of(output, made <= sizeof(output) ? made : 0, hex));
    status = TECDisposeConverter(converter);
    if (status != noErr)
        probe_note("convert-dispose", "case=%s status=%d", check, (int)status);
}

static void conversions(void)
{
    const TextEncoding utf8 = kCFStringEncodingUTF8;
    const TextEncoding utf16 = kCFStringEncodingUTF16;
    const TextEncoding utf16be = kCFStringEncodingUTF16BE;
    const TextEncoding roman = kCFStringEncodingMacRoman;
    const TextEncoding latin1 = kCFStringEncodingISOLatin1;
    const TextEncoding ascii = kCFStringEncodingASCII;
    const TextEncoding shift_jis = 0x0a01;

    convert("utf8-utf16", utf8, utf16, "a\xc3\xa9\xf0\x9f\x98\x80", 7, 256);
    convert("utf8-utf16be", utf8, utf16be, "a\xc3\xa9", 3, 256);
    convert("utf8-bad-byte", utf8, utf16be,
            "a\xff"
            "b",
            3, 256);
    convert("utf8-cut", utf8, utf16be, "a\xc3", 2, 256);
    convert("utf8-overlong", utf8, utf16be, "a\xc0\x80z", 4, 256);
    convert("utf8-surrogate", utf8, utf16be, "a\xed\xa0\x80z", 5, 256);
    convert("empty", utf8, utf16be, "", 0, 256);
    convert("room-5", utf8, utf16be, "abcdef", 6, 5);
    convert("room-0", utf8, utf16be, "abcdef", 6, 0);
    convert("roman-utf8", roman, utf8, "\x8e\xdb\xf0", 3, 256);
    convert("utf8-roman", utf8, roman, "\xc3\xa9", 2, 256);
    convert("utf8-roman-not-there", utf8, roman,
            "a\xe6\x97\xa5"
            "b",
            5, 256);
    convert("utf8-latin1-not-there", utf8, latin1,
            "a\xe2\x82\xac"
            "b",
            5, 256);
    convert("utf8-ascii-not-there", utf8, ascii,
            "a\xc3\xa9"
            "b",
            4, 256);
    convert("sjis-utf8", shift_jis, utf8, "\x93\xfa\x96\x7b", 4, 256);
    convert("sjis-utf8-cut", shift_jis, utf8, "\x93", 1, 256);
    convert("same", utf8, utf8, "a\xc3\xa9", 3, 256);
    convert("unknown-from", 0x7ffffff0, utf8, "a", 1, 256);
    convert("unknown-to", utf8, 0x7ffffff0, "a", 1, 256);
}

static void sniff(const char *check, const void *input, size_t length)
{
    enum { COUNT = 8 };
    TextEncoding list[COUNT] = {kCFStringEncodingASCII,
                                kCFStringEncodingUTF8,
                                kCFStringEncodingUTF16,
                                kCFStringEncodingISOLatin1,
                                kCFStringEncodingMacRoman,
                                0x0a01,  // Shift JIS
                                0x0920,  // EUC-JP
                                0x0820}; // ISO-2022-JP
    ItemCount errors[COUNT] = {0};
    ItemCount features[COUNT] = {0};
    TECSnifferObjectRef sniffer = NULL;

    OSStatus status = TECCreateSniffer(&sniffer, list, COUNT);
    if (status != noErr) {
        probe_note("sniff", "case=%s create=%d", check, (int)status);
        return;
    }
    for (int round = 0; round < 2; round++) {
        status =
            TECSniffTextEncoding(sniffer, input, length, list, COUNT, errors, 100, features, 100);
        probe_note("sniff", "case=%s round=%d status=%d", check, round, (int)status);
        for (int i = 0; i < COUNT; i++)
            probe_note("sniff-rank",
                       "case=%s round=%d place=%d encoding=%#x errors=%lu features=%lu", check,
                       round, i, (unsigned)list[i], (unsigned long)errors[i],
                       (unsigned long)features[i]);
        status = TECClearSnifferContextInfo(sniffer);
        if (status != noErr)
            probe_note("sniff-clear", "case=%s status=%d", check, (int)status);
    }
    TECDisposeSniffer(sniffer);
}

// A table of the documented 'uchr' form, in the order its parts are written.
static unsigned char table[1024];
static size_t table_end;

static size_t put16(unsigned value)
{
    const size_t at = table_end;
    const uint16_t word = (uint16_t)value;
    must(table_end + sizeof(word) <= sizeof(table), "table");
    memcpy(table + table_end, &word, sizeof(word));
    table_end += sizeof(word);
    return at;
}

static size_t put32(size_t value)
{
    const size_t at = table_end;
    const uint32_t word = (uint32_t)value;
    must(table_end + sizeof(word) <= sizeof(table), "table");
    memcpy(table + table_end, &word, sizeof(word));
    table_end += sizeof(word);
    return at;
}

static void set32(size_t at, size_t value)
{
    const uint32_t word = (uint32_t)value;
    memcpy(table + at, &word, sizeof(word));
}

static size_t aligned(void)
{
    table_end = (table_end + 3) & ~(size_t)3;
    return table_end;
}

// Keys: 0 is a, 1 is e, 2 is a dead acute accent, 3 is a sequence of three characters, 4 gives
// nothing, 5 is a space. With shift: A, E and the same others.
static void build_table(void)
{
    static const uint16_t keys[2][6] = {{'a', 0x4001, 0x4000, 0x8000, 0xffff, ' '},
                                        {'A', 'E', 0x4000, 0x8000, 0xffff, ' '}};
    memset(table, 0, sizeof(table));
    table_end = 0;
    put16(0x1002); // header format
    put16(0x0100); // version of the data
    put32(0);      // no feature information
    put32(1);      // one range of keyboard types
    put32(0);      // first type
    put32(100);    // last type
    const size_t offsets = table_end;
    for (int i = 0; i < 5; i++)
        put32(0);

    set32(offsets, aligned());
    put16(0x3001); // modifiers to table number
    put16(0);      // table when the combination is not listed
    put32(4);
    put16(0x0000); // none, command: table 0
    put16(0x0101); // shift, shift and command: table 1

    set32(offsets + 4, aligned());
    put16(0x4001); // tables of characters
    put16(6);
    put32(2);
    const size_t tables = table_end;
    put32(0);
    put32(0);
    for (int i = 0; i < 2; i++) {
        set32(tables + 4 * (size_t)i, aligned());
        for (int key = 0; key < 6; key++)
            put16(keys[i][key]);
    }

    set32(offsets + 8, aligned());
    put16(0x5001); // dead key records
    put16(2);
    const size_t records = table_end;
    put32(0);
    put32(0);
    set32(records, aligned());
    put16(0); // key 2: no character, go to state 1
    put16(1);
    put16(0);
    put16(0);
    set32(records + 4, aligned());
    put16('e'); // key 1: e, or e with acute in state 1
    put16(0);
    put16(1);
    put16(1);
    put16(1);
    put16(0x00e9);

    set32(offsets + 12, aligned());
    put16(0x6001); // what state 1 gives when the next key does not fit
    put16(1);
    put16(0x00b4);

    set32(offsets + 16, aligned());
    put16(0x7001); // sequences
    put16(1);
    put16(8);
    put16(14);
    put16('x');
    put16('y');
    put16('z');
    aligned();
}

static void key(const char *check, unsigned code, unsigned action, unsigned modifiers,
                unsigned type, OptionBits options, UInt32 *state, UniCharCount room)
{
    UniChar output[16];
    char text[128] = "";
    UniCharCount length = 99;

    memset(output, 0, sizeof(output));
    const OSStatus status =
        UCKeyTranslate((const UCKeyboardLayout *)(const void *)table, (UInt16)code, (UInt16)action,
                       modifiers, type, options, state, room, &length, output);
    for (UniCharCount i = 0; i < length && i < 16; i++) {
        const size_t used = strlen(text);
        snprintf(text + used, sizeof(text) - used, "%s%04x", i == 0 ? "" : ",", output[i]);
    }
    probe_note("key", "case=%s status=%d length=%lu state=%#x text=%s", check, (int)status,
               (unsigned long)length, (unsigned)*state, text[0] != '\0' ? text : "-");
}

static void keyboard(void)
{
    const OptionBits no_dead = kUCKeyTranslateNoDeadKeysMask;
    UInt32 state = 0;

    build_table();
    key("plain", 0, kUCKeyActionDown, 0, 40, 0, &state, 16);
    key("shift", 0, kUCKeyActionDown, 2, 40, 0, &state, 16);
    key("modifiers-not-listed", 0, kUCKeyActionDown, 0x10, 40, 0, &state, 16);
    key("up", 0, kUCKeyActionUp, 0, 40, 0, &state, 16);
    key("auto", 0, kUCKeyActionAutoKey, 0, 40, 0, &state, 16);
    key("display", 0, kUCKeyActionDisplay, 0, 40, 0, &state, 16);
    key("sequence", 3, kUCKeyActionDown, 0, 40, 0, &state, 16);
    key("sequence-room-2", 3, kUCKeyActionDown, 0, 40, 0, &state, 2);
    key("nothing", 4, kUCKeyActionDown, 0, 40, 0, &state, 16);
    key("code-not-in-table", 6, kUCKeyActionDown, 0, 40, 0, &state, 16);
    key("type-not-in-table", 0, kUCKeyActionDown, 0, 200, 0, &state, 16);

    state = 0;
    key("dead", 2, kUCKeyActionDown, 0, 40, 0, &state, 16);
    key("dead-then-e", 1, kUCKeyActionDown, 0, 40, 0, &state, 16);
    state = 0;
    key("dead-before-a", 2, kUCKeyActionDown, 0, 40, 0, &state, 16);
    key("dead-then-a", 0, kUCKeyActionDown, 0, 40, 0, &state, 16);
    state = 0;
    key("dead-before-space", 2, kUCKeyActionDown, 0, 40, 0, &state, 16);
    key("dead-then-space", 5, kUCKeyActionDown, 0, 40, 0, &state, 16);
    state = 0;
    key("dead-before-dead", 2, kUCKeyActionDown, 0, 40, 0, &state, 16);
    key("dead-then-dead", 2, kUCKeyActionDown, 0, 40, 0, &state, 16);
    state = 0;
    key("dead-before-up", 2, kUCKeyActionDown, 0, 40, 0, &state, 16);
    key("dead-then-up", 1, kUCKeyActionUp, 0, 40, 0, &state, 16);
    state = 0;
    key("dead-display", 2, kUCKeyActionDisplay, 0, 40, 0, &state, 16);
    state = 0;
    key("dead-option-off", 2, kUCKeyActionDown, 0, 40, no_dead, &state, 16);

    state = 0;
    table[0] = 0x77;
    key("header-format-unknown", 0, kUCKeyActionDown, 0, 40, 0, &state, 16);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    encodings();
    conversions();
    sniff("ascii", "plain text", 10);
    sniff("utf8", "caf\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac", 12);
    sniff("latin1", "caf\xe9 na\xefve", 10);
    sniff("sjis", "\x93\xfa\x96\x7b\x8c\xea", 6);
    sniff("euc-jp", "\xc6\xfc\xcb\xdc\xb8\xec", 6);
    sniff("iso-2022-jp", "\x1b$BF|K\\\x1b(B", 10);
    sniff("utf16-mark",
          "\xfe\xff\x00"
          "a\x00"
          "b",
          6);
    sniff("empty", "", 0);
    keyboard();
    return 0;
}
