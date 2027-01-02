/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

// keylayout_gen <_platform.xml> <layout.xml> <symbol> <out.c>
//
// Makes a `struct key_layout` (src/core/keylayout.h, ADR-996) from Unicode CLDR's keyboard
// data in the legacy format of LDML part 7 that release 43 has under keyboards/osx: the
// platform's hardware map (key code to ISO position) and one layout. A host tool, run when
// AppKit is built. It refuses what it does not understand instead of guessing, because a
// guessed key is a wrong character in every program; the output is written only when
// everything was read, and never over a file that exists.

#include "keylayout.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAME_MAX_LENGTH 32u
#define VALUE_MAX 1024u // code points of one attribute; the longest `modifiers` has some 320
#define ATTRIBUTES_MAX 8u
#define DEPTH_MAX 8u
#define LAYERS_MAX 64u
#define RULES_MAX 1024u
#define TRANSFORMS_MAX 4096u
#define TEXT_MAX 65536u
#define FROM_MAX (KEY_LAYOUT_PENDING_MAX + KEY_LAYOUT_OUTPUT_MAX)
#define FILE_MAX ((size_t)16 << 20)

struct attribute {
    char name[NAME_MAX_LENGTH];
    uint32_t value[VALUE_MAX]; // code points, entity references resolved
    size_t length;
};

struct element {
    char name[NAME_MAX_LENGTH];
    struct attribute attributes[ATTRIBUTES_MAX];
    size_t attribute_count;
};

enum xml_event { XML_START, XML_END, XML_EOF };

struct xml {
    const char *path;
    const unsigned char *start, *at, *end;
    char open[DEPTH_MAX][NAME_MAX_LENGTH];
    size_t depth;
    bool root_seen;
    bool empty_element; // the start tag just given ended in "/>", so its end is due
};

struct output {
    uint16_t units[KEY_LAYOUT_OUTPUT_MAX];
    uint8_t length;
    bool set;
    bool no_transform;
    bool dead;
    uint32_t offset;
};

struct layer {
    uint16_t rule_first, rule_count;
    struct output keys[KEY_LAYOUT_KEYS];
};

struct transform {
    uint16_t from[FROM_MAX], to[KEY_LAYOUT_OUTPUT_MAX];
    uint8_t from_length, to_length;
    uint32_t from_offset, to_offset;
};

// Static, not allocated and freed: a refusal leaves from anywhere, and the leak checker
// of the test build would turn its exit status 1 into its own.
static struct generator {
    char iso[KEY_LAYOUT_KEYS][NAME_MAX_LENGTH]; // "" where the platform has no key
    char locale[64];
    struct key_layer_rule rules[RULES_MAX];
    size_t rule_count;
    struct layer layers[LAYERS_MAX];
    size_t layer_count;
    struct transform transforms[TRANSFORMS_MAX];
    size_t transform_count;
    uint16_t text[TEXT_MAX];
    uint32_t text_length;
    struct element element;
    unsigned char *files[2];
} g;

static _Noreturn void refuse(const struct xml *xml, const char *format, ...)
{
    va_list arguments;
    fprintf(stderr, "keylayout_gen: ");
    if (xml != NULL) {
        size_t line = 1;
        for (const unsigned char *p = xml->start; p < xml->at; p++)
            line += *p == '\n';
        fprintf(stderr, "%s:%zu: ", xml->path, line);
    }
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    fprintf(stderr, "\n");
    exit(1);
}

// ---- UTF-8 ----

// Reads one code point of well-formed UTF-8 (Unicode, table 3-7); 0 length when it is not.
static size_t utf8_decode(const unsigned char *at, const unsigned char *end, uint32_t *out)
{
    size_t room = (size_t)(end - at);
    unsigned char lead = at[0];
    size_t length;
    uint32_t point, least;

    if (lead < 0x80) {
        *out = lead;
        return 1;
    }
    if (lead >= 0xC2 && lead <= 0xDF)
        length = 2, point = lead & 0x1Fu, least = 0x80;
    else if (lead >= 0xE0 && lead <= 0xEF)
        length = 3, point = lead & 0x0Fu, least = 0x800;
    else if (lead >= 0xF0 && lead <= 0xF4)
        length = 4, point = lead & 0x07u, least = 0x10000;
    else
        return 0;
    if (room < length)
        return 0;
    for (size_t i = 1; i < length; i++) {
        if ((at[i] & 0xC0) != 0x80)
            return 0;
        point = point << 6 | (at[i] & 0x3Fu);
    }
    if (point < least || point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF))
        return 0;
    *out = point;
    return length;
}

// ---- XML, the subset CLDR's keyboard files use ----

static bool is_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool is_name_start(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == ':';
}

static bool is_name_part(unsigned char c)
{
    return is_name_start(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

static bool at_text(const struct xml *xml, const char *text)
{
    size_t length = strlen(text);
    return (size_t)(xml->end - xml->at) >= length && memcmp(xml->at, text, length) == 0;
}

static void skip_spaces(struct xml *xml)
{
    while (xml->at < xml->end && is_space(*xml->at))
        xml->at++;
}

static void skip_past(struct xml *xml, const char *terminator, const char *what)
{
    size_t length = strlen(terminator);
    for (; (size_t)(xml->end - xml->at) >= length; xml->at++) {
        if (memcmp(xml->at, terminator, length) == 0) {
            xml->at += length;
            return;
        }
    }
    refuse(xml, "%s is not closed", what);
}

static void read_name(struct xml *xml, char *name)
{
    size_t length = 0;
    if (xml->at >= xml->end || !is_name_start(*xml->at))
        refuse(xml, "a name is expected");
    while (xml->at < xml->end && is_name_part(*xml->at)) {
        if (length + 1 >= NAME_MAX_LENGTH)
            refuse(xml, "a name is longer than %u bytes", NAME_MAX_LENGTH - 1);
        name[length++] = (char)*xml->at++;
    }
    name[length] = '\0';
}

// An entity or character reference, `at` on its '&'.
static uint32_t read_reference(struct xml *xml)
{
    static const struct {
        const char *text;
        uint32_t point;
    } named[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};

    for (size_t i = 0; i < sizeof named / sizeof named[0]; i++) {
        if (at_text(xml, named[i].text)) {
            xml->at += strlen(named[i].text);
            return named[i].point;
        }
    }
    if (!at_text(xml, "&#"))
        refuse(xml, "an entity reference that is not one of XML's five");
    xml->at += 2;
    uint32_t base = 10, point = 0;
    size_t digits = 0;
    if (at_text(xml, "x")) {
        base = 16;
        xml->at++;
    }
    for (; xml->at < xml->end && *xml->at != ';'; xml->at++, digits++) {
        unsigned char c = *xml->at;
        uint32_t digit;
        if (c >= '0' && c <= '9')
            digit = (uint32_t)(c - '0');
        else if (base == 16 && c >= 'a' && c <= 'f')
            digit = (uint32_t)(c - 'a') + 10;
        else if (base == 16 && c >= 'A' && c <= 'F')
            digit = (uint32_t)(c - 'A') + 10;
        else
            refuse(xml, "a character reference with something that is not a digit");
        point = point * base + digit;
        if (point > 0x10FFFF)
            refuse(xml, "a character reference beyond U+10FFFF");
    }
    if (xml->at >= xml->end || digits == 0)
        refuse(xml, "a character reference that is not finished");
    xml->at++;
    // XML 1.0's Char: no surrogate, no control character but tab and the line ends.
    if ((point < 0x20 && point != 0x9 && point != 0xA && point != 0xD) ||
        (point >= 0xD800 && point <= 0xDFFF) || point == 0xFFFE || point == 0xFFFF)
        refuse(xml, "a character reference to U+%04X, which XML does not allow", (unsigned)point);
    return point;
}

static void read_attribute(struct xml *xml, struct element *element)
{
    if (element->attribute_count == ATTRIBUTES_MAX)
        refuse(xml, "more than %u attributes", ATTRIBUTES_MAX);
    struct attribute *attribute = &element->attributes[element->attribute_count];
    read_name(xml, attribute->name);
    for (size_t i = 0; i < element->attribute_count; i++) {
        if (strcmp(element->attributes[i].name, attribute->name) == 0)
            refuse(xml, "attribute %s is given twice", attribute->name);
    }
    skip_spaces(xml);
    if (!at_text(xml, "="))
        refuse(xml, "attribute %s has no value", attribute->name);
    xml->at++;
    skip_spaces(xml);
    if (!at_text(xml, "\"") && !at_text(xml, "'"))
        refuse(xml, "the value of %s is not quoted", attribute->name);
    unsigned char quote = *xml->at++;
    attribute->length = 0;
    for (;;) {
        uint32_t point;
        if (xml->at >= xml->end)
            refuse(xml, "the value of %s is not closed", attribute->name);
        if (*xml->at == quote)
            break;
        if (*xml->at == '<')
            refuse(xml, "a '<' in the value of %s", attribute->name);
        if (*xml->at == '&')
            point = read_reference(xml);
        else {
            xml->at += utf8_decode(xml->at, xml->end, &point); // the file was checked whole
            if (point == '\t' || point == '\n' || point == '\r')
                point = ' '; // XML's attribute value normalisation
        }
        if (attribute->length == VALUE_MAX)
            refuse(xml, "the value of %s is longer than %u characters", attribute->name, VALUE_MAX);
        attribute->value[attribute->length++] = point;
    }
    xml->at++;
    element->attribute_count++;
}

static void read_start_tag(struct xml *xml, struct element *element)
{
    xml->at++;
    read_name(xml, element->name);
    element->attribute_count = 0;
    if (xml->depth == 0 && xml->root_seen)
        refuse(xml, "a second root element, %s", element->name);
    if (xml->depth == DEPTH_MAX)
        refuse(xml, "elements nested deeper than %u", DEPTH_MAX);
    for (;;) {
        bool spaced = xml->at < xml->end && is_space(*xml->at);
        skip_spaces(xml);
        if (at_text(xml, "/>")) {
            xml->at += 2;
            xml->empty_element = true;
            break;
        }
        if (at_text(xml, ">")) {
            xml->at++;
            break;
        }
        if (xml->at >= xml->end)
            refuse(xml, "the tag of %s is not closed", element->name);
        if (!spaced)
            refuse(xml, "no space before an attribute of %s", element->name);
        read_attribute(xml, element);
    }
    memcpy(xml->open[xml->depth++], element->name, NAME_MAX_LENGTH);
    xml->root_seen = true;
}

// The next start or end of an element; an empty element gives both. On XML_END only the
// name is set.
static enum xml_event xml_next(struct xml *xml, struct element *element)
{
    if (xml->empty_element) {
        xml->empty_element = false;
        memcpy(element->name, xml->open[--xml->depth], NAME_MAX_LENGTH);
        return XML_END;
    }
    for (;;) {
        skip_spaces(xml);
        if (xml->at >= xml->end) {
            if (xml->depth != 0)
                refuse(xml, "the file ends inside %s", xml->open[xml->depth - 1]);
            if (!xml->root_seen)
                refuse(xml, "no element in the file");
            return XML_EOF;
        }
        if (*xml->at != '<')
            refuse(xml, "text where an element is expected");
        if (at_text(xml, "<!--")) {
            xml->at += 4;
            skip_past(xml, "-->", "a comment");
        }
        else if (at_text(xml, "<?")) {
            // The declaration says UTF-8 or nothing in CLDR; the bytes were checked to be
            // UTF-8, so what it says is not read.
            skip_past(xml, "?>", "a processing instruction");
        }
        else if (at_text(xml, "<!DOCTYPE")) {
            if (xml->root_seen)
                refuse(xml, "a DOCTYPE after the root element");
            const unsigned char *from = xml->at;
            skip_past(xml, ">", "the DOCTYPE");
            // An internal subset could define entities; none is read here.
            if (memchr(from, '[', (size_t)(xml->at - from)) != NULL) {
                xml->at = from;
                refuse(xml, "a DOCTYPE with an internal subset");
            }
        }
        else if (at_text(xml, "<!"))
            refuse(xml, "a declaration or CDATA section, which is not understood");
        else if (at_text(xml, "</")) {
            xml->at += 2;
            read_name(xml, element->name);
            skip_spaces(xml);
            if (!at_text(xml, ">"))
                refuse(xml, "the end tag of %s is not closed", element->name);
            if (xml->depth == 0 || strcmp(xml->open[xml->depth - 1], element->name) != 0)
                refuse(xml, "the end tag of %s closes nothing open", element->name);
            xml->at++;
            xml->depth--;
            return XML_END;
        }
        else {
            read_start_tag(xml, element);
            return XML_START;
        }
    }
}

static void xml_open(struct xml *xml, const char *path, unsigned char **keep)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        refuse(NULL, "%s: cannot be opened", path);
    unsigned char *bytes = malloc(FILE_MAX + 1);
    if (bytes == NULL)
        refuse(NULL, "out of memory");
    *keep = bytes;
    size_t length = fread(bytes, 1, FILE_MAX + 1, file);
    if (ferror(file) || length > FILE_MAX)
        refuse(NULL, "%s: cannot be read, or is larger than %zu bytes", path, FILE_MAX);
    fclose(file);

    memset(xml, 0, sizeof *xml);
    xml->path = path;
    xml->start = bytes;
    xml->end = bytes + length;
    for (xml->at = bytes; xml->at < xml->end;) {
        uint32_t point;
        size_t used = utf8_decode(xml->at, xml->end, &point);
        if (used == 0)
            refuse(xml, "not UTF-8");
        if (point < 0x20 && point != '\t' && point != '\n' && point != '\r')
            refuse(xml, "a control character, U+%04X", (unsigned)point);
        xml->at += used;
    }
    xml->at = bytes;
    if (at_text(xml, "\xEF\xBB\xBF"))
        xml->at += 3;
}

static const struct attribute *find_attribute(const struct element *element, const char *name)
{
    for (size_t i = 0; i < element->attribute_count; i++) {
        if (strcmp(element->attributes[i].name, name) == 0)
            return &element->attributes[i];
    }
    return NULL;
}

static const struct attribute *need_attribute(const struct xml *xml, const struct element *element,
                                              const char *name)
{
    const struct attribute *attribute = find_attribute(element, name);
    if (attribute == NULL)
        refuse(xml, "<%s> has no %s", element->name, name);
    return attribute;
}

// Refuses an attribute that is not in `known`, a space-separated list.
static void only_attributes(const struct xml *xml, const struct element *element, const char *known)
{
    for (size_t i = 0; i < element->attribute_count; i++) {
        const char *name = element->attributes[i].name;
        size_t length = strlen(name);
        bool found = false;
        for (const char *p = known; *p != '\0' && !found;) {
            size_t word = strcspn(p, " ");
            found = word == length && memcmp(p, name, length) == 0;
            p += word + (p[word] == ' ');
        }
        if (!found)
            refuse(xml, "attribute %s of <%s> is not understood", name, element->name);
    }
}

static void ascii_value(const struct xml *xml, const struct attribute *attribute, char *out,
                        size_t room)
{
    if (attribute->length >= room)
        refuse(xml, "the value of %s is longer than %zu characters", attribute->name, room - 1);
    for (size_t i = 0; i < attribute->length; i++) {
        if (attribute->value[i] < 0x20 || attribute->value[i] > 0x7E)
            refuse(xml, "the value of %s has a character that is not printable ASCII",
                   attribute->name);
        out[i] = (char)attribute->value[i];
    }
    out[attribute->length] = '\0';
}

static void skip_element(struct xml *xml, struct element *element)
{
    for (size_t depth = 1; depth != 0;) {
        enum xml_event event = xml_next(xml, element);
        depth += event == XML_START;
        depth -= event == XML_END;
    }
}

static void expect_end(struct xml *xml, struct element *element, const char *of)
{
    if (xml_next(xml, element) != XML_END)
        refuse(xml, "<%s> inside <%s> is not understood", element->name, of);
}

// ---- the platform's hardware map ----

static void read_platform(const char *path)
{
    struct xml xml;
    struct element *element = &g.element;
    bool any = false;

    xml_open(&xml, path, &g.files[0]);
    if (xml_next(&xml, element) != XML_START || strcmp(element->name, "platform") != 0)
        refuse(&xml, "the root element is not <platform>");
    for (;;) {
        enum xml_event event = xml_next(&xml, element);
        if (event == XML_END)
            break;
        if (strcmp(element->name, "hardwareMap") != 0)
            refuse(&xml, "<%s> inside <platform> is not understood", element->name);
        only_attributes(&xml, element, "");
        for (;;) {
            char number[8], iso[NAME_MAX_LENGTH];
            unsigned key_code = 0;

            event = xml_next(&xml, element);
            if (event == XML_END)
                break;
            if (strcmp(element->name, "map") != 0)
                refuse(&xml, "<%s> inside <hardwareMap> is not understood", element->name);
            only_attributes(&xml, element, "keycode iso");
            ascii_value(&xml, need_attribute(&xml, element, "keycode"), number, sizeof number);
            ascii_value(&xml, need_attribute(&xml, element, "iso"), iso, sizeof iso);
            if (number[0] == '\0' || iso[0] == '\0')
                refuse(&xml, "an empty keycode or iso");
            for (const char *p = number; *p != '\0'; p++) {
                if (*p < '0' || *p > '9')
                    refuse(&xml, "keycode \"%s\" is not a decimal number", number);
                key_code = key_code * 10 + (unsigned)(*p - '0');
            }
            if (key_code >= KEY_LAYOUT_KEYS)
                refuse(&xml, "keycode %u is beyond %u", key_code, KEY_LAYOUT_KEYS - 1);
            if (g.iso[key_code][0] != '\0')
                refuse(&xml, "keycode %u is mapped twice", key_code);
            for (size_t k = 0; k < KEY_LAYOUT_KEYS; k++) {
                // Two key codes for one position could be meant, but CLDR's map has
                // none, and a typing mistake looks the same.
                if (strcmp(g.iso[k], iso) == 0)
                    refuse(&xml, "iso %s is mapped twice", iso);
            }
            memcpy(g.iso[key_code], iso, sizeof iso);
            any = true;
            expect_end(&xml, element, "map");
        }
    }
    if (xml_next(&xml, element) != XML_EOF || !any)
        refuse(&xml, "no key in the hardware map");
}

// ---- one layout ----

static void put_utf16(const struct xml *xml, uint32_t point, uint16_t *out, size_t *length,
                      size_t room, const char *what)
{
    size_t units = point >= 0x10000 ? 2 : 1;
    if (point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF))
        refuse(xml, "%s has U+%04X, which is not a character", what, (unsigned)point);
    if (*length + units > room)
        refuse(xml, "%s is longer than %zu UTF-16 units", what, room);
    if (units == 1)
        out[(*length)++] = (uint16_t)point;
    else {
        out[(*length)++] = (uint16_t)(0xD800 + ((point - 0x10000) >> 10));
        out[(*length)++] = (uint16_t)(0xDC00 + ((point - 0x10000) & 0x3FF));
    }
}

// A `to` or `from`: characters and CLDR's \u{XXXX} escapes, whose braces may hold several
// code points with spaces between. Gives the number of UTF-16 units.
static size_t read_string(const struct xml *xml, const struct attribute *attribute, uint16_t *out,
                          size_t room, const char *what)
{
    size_t length = 0;
    const uint32_t *value = attribute->value;

    for (size_t i = 0; i < attribute->length;) {
        if (value[i] != '\\') {
            put_utf16(xml, value[i++], out, &length, room, what);
            continue;
        }
        // CLDR writes the backslash key as to="\": alone at the end it is itself. Before
        // anything but "u{" it could be an escape this tool does not know, and is refused.
        if (i + 1 == attribute->length) {
            put_utf16(xml, value[i++], out, &length, room, what);
            continue;
        }
        if (i + 2 >= attribute->length || value[i + 1] != 'u' || value[i + 2] != '{')
            refuse(xml, "%s has a backslash that does not begin \\u{...}", what);
        i += 3;
        size_t points = 0;
        for (;;) {
            uint32_t point = 0;
            size_t digits = 0;
            while (i < attribute->length && value[i] == ' ')
                i++;
            if (i < attribute->length && value[i] == '}')
                break;
            for (; i < attribute->length; i++, digits++) {
                uint32_t c = value[i], digit;
                if (c >= '0' && c <= '9')
                    digit = c - '0';
                else if (c >= 'a' && c <= 'f')
                    digit = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F')
                    digit = c - 'A' + 10;
                else
                    break;
                if (digits == 6)
                    refuse(xml, "%s has an escape with more than 6 digits", what);
                point = point << 4 | digit;
            }
            if (i >= attribute->length || digits == 0 || (value[i] != ' ' && value[i] != '}'))
                refuse(xml, "%s has a \\u{...} escape that is not hexadecimal or not closed", what);
            put_utf16(xml, point, out, &length, room, what);
            points++;
        }
        if (points == 0)
            refuse(xml, "%s has an empty \\u{} escape", what);
        i++;
    }
    return length;
}

// One key of a `modifiers` alternative, as "ctrlL?". Sets its bit in `required` or
// `optional`.
static void read_modifier(const struct xml *xml, const char *key, size_t length, uint32_t *required,
                          uint32_t *optional)
{
    static const struct {
        const char *name;
        uint32_t bit;
    } known[] = {{"shift", KEY_MOD_SHIFT},
                 {"caps", KEY_MOD_CAPS_LOCK},
                 {"ctrl", KEY_MOD_CONTROL},
                 {"opt", KEY_MOD_OPTION},
                 {"cmd", KEY_MOD_COMMAND}};
    bool is_optional = length != 0 && key[length - 1] == '?';
    size_t name_length = length - is_optional;

    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        size_t plain = strlen(known[i].name);
        // The window server does not tell left from right (keylayout.h).
        bool sided = name_length == plain + 1 && (key[plain] == 'L' || key[plain] == 'R');
        if ((name_length == plain || sided) && memcmp(key, known[i].name, plain) == 0) {
            *(is_optional ? optional : required) |= known[i].bit;
            return;
        }
    }
    refuse(xml, "modifier \"%.*s\" is not understood", (int)length, key);
}

static void add_rule(const struct xml *xml, struct layer *layer, struct key_layer_rule rule)
{
    for (size_t r = 0; r < layer->rule_count; r++) {
        const struct key_layer_rule *other = &g.rules[layer->rule_first + r];
        if (other->required == rule.required && other->optional == rule.optional)
            return; // left and right forms of one alternative become the same rule
    }
    if (g.rule_count == RULES_MAX)
        refuse(xml, "more than %u modifier alternatives", RULES_MAX);
    g.rules[g.rule_count++] = rule;
    layer->rule_count++;
}

// The `modifiers` of a keyMap into rules; no attribute is the base layer.
static void read_modifiers(const struct xml *xml, const struct attribute *attribute,
                           struct layer *layer)
{
    char text[VALUE_MAX + 1];

    layer->rule_first = (uint16_t)g.rule_count;
    layer->rule_count = 0;
    if (attribute == NULL) {
        add_rule(xml, layer, (struct key_layer_rule){0, 0});
        return;
    }
    ascii_value(xml, attribute, text, sizeof text);
    for (const char *p = text; *p != '\0';) {
        struct key_layer_rule rule = {0, 0};
        if (*p == ' ') {
            p++;
            continue;
        }
        for (;;) {
            // An empty key, as in "a++b" or "a+", is refused there as unknown.
            size_t length = strcspn(p, "+ ");
            read_modifier(xml, p, length, &rule.required, &rule.optional);
            p += length;
            if (*p != '+')
                break;
            p++;
        }
        // "shiftL+shiftR?" is Shift held: one side is enough to require it.
        rule.optional &= ~rule.required;
        add_rule(xml, layer, rule);
    }
    if (layer->rule_count == 0)
        refuse(xml, "modifiers=\"\" names no alternative");
}

static void read_key_map(struct xml *xml, struct element *element)
{
    if (g.layer_count == LAYERS_MAX)
        refuse(xml, "more than %u keyMaps", LAYERS_MAX);
    struct layer *layer = &g.layers[g.layer_count];
    only_attributes(xml, element, "modifiers");
    read_modifiers(xml, find_attribute(element, "modifiers"), layer);
    if (g.layer_count == 0) {
        bool base = false;
        for (size_t r = 0; r < layer->rule_count; r++)
            base = base || g.rules[layer->rule_first + r].required == 0;
        if (!base)
            refuse(xml, "the first keyMap is not the one without modifiers");
    }
    g.layer_count++;

    for (;;) {
        char iso[NAME_MAX_LENGTH], yes_no[8];
        const struct attribute *transform;
        struct output output = {.set = true};
        size_t key_code = 0;

        if (xml_next(xml, element) == XML_END)
            break;
        if (strcmp(element->name, "map") != 0)
            refuse(xml, "<%s> inside <keyMap> is not understood", element->name);
        only_attributes(xml, element, "iso to transform");
        ascii_value(xml, need_attribute(xml, element, "iso"), iso, sizeof iso);
        while (key_code < KEY_LAYOUT_KEYS && (iso[0] == '\0' || strcmp(g.iso[key_code], iso) != 0))
            key_code++;
        if (key_code == KEY_LAYOUT_KEYS)
            refuse(xml, "iso \"%s\" is not in the platform's hardware map", iso);
        if (layer->keys[key_code].set)
            refuse(xml, "iso %s is mapped twice in one keyMap", iso);
        output.length = (uint8_t)read_string(xml, need_attribute(xml, element, "to"), output.units,
                                             KEY_LAYOUT_OUTPUT_MAX, "the output of a key");
        transform = find_attribute(element, "transform");
        if (transform != NULL) {
            ascii_value(xml, transform, yes_no, sizeof yes_no);
            if (strcmp(yes_no, "no") == 0)
                output.no_transform = true;
            else if (strcmp(yes_no, "yes") != 0)
                refuse(xml, "transform=\"%s\" is neither yes nor no", yes_no);
        }
        layer->keys[key_code] = output;
        expect_end(xml, element, "map");
    }
}

static void read_transforms(struct xml *xml, struct element *element)
{
    char type[16];

    only_attributes(xml, element, "type");
    ascii_value(xml, need_attribute(xml, element, "type"), type, sizeof type);
    if (strcmp(type, "simple") != 0)
        refuse(xml, "transforms of type \"%s\" are not understood", type);
    for (;;) {
        if (xml_next(xml, element) == XML_END)
            break;
        if (strcmp(element->name, "transform") != 0)
            refuse(xml, "<%s> inside <transforms> is not understood", element->name);
        only_attributes(xml, element, "from to");
        if (g.transform_count == TRANSFORMS_MAX)
            refuse(xml, "more than %u transforms", TRANSFORMS_MAX);
        struct transform *transform = &g.transforms[g.transform_count];
        memset(transform, 0, sizeof *transform);
        transform->from_length =
            (uint8_t)read_string(xml, need_attribute(xml, element, "from"), transform->from,
                                 FROM_MAX, "the from of a transform");
        transform->to_length =
            (uint8_t)read_string(xml, need_attribute(xml, element, "to"), transform->to,
                                 KEY_LAYOUT_OUTPUT_MAX, "the to of a transform");
        if (transform->from_length < 2)
            refuse(xml, "the from of a transform is shorter than 2 UTF-16 units");
        if (transform->to_length < 1)
            refuse(xml, "the to of a transform is empty");
        g.transform_count++;
        expect_end(xml, element, "transform");
    }
}

static void read_layout(const char *path)
{
    struct xml xml;
    struct element *element = &g.element;

    xml_open(&xml, path, &g.files[1]);
    if (xml_next(&xml, element) != XML_START || strcmp(element->name, "keyboard") != 0)
        refuse(&xml, "the root element is not <keyboard>");
    only_attributes(&xml, element, "locale");
    ascii_value(&xml, need_attribute(&xml, element, "locale"), g.locale, sizeof g.locale);
    for (const char *p = g.locale; *p != '\0' || p == g.locale; p++) {
        // It goes into a comment and a string of the output as it is.
        bool plain = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                     (*p >= '0' && *p <= '9') || *p == '-' || *p == '_';
        if (!plain)
            refuse(&xml, "locale \"%s\" is empty or not letters, digits, '-' and '_'", g.locale);
    }
    for (;;) {
        if (xml_next(&xml, element) == XML_END)
            break;
        if (strcmp(element->name, "keyMap") == 0)
            read_key_map(&xml, element);
        else if (strcmp(element->name, "transforms") == 0)
            read_transforms(&xml, element);
        else if (strcmp(element->name, "version") == 0 || strcmp(element->name, "names") == 0)
            skip_element(&xml, element); // they say nothing about what a key gives
        else
            refuse(&xml, "<%s> inside <keyboard> is not understood", element->name);
    }
    if (xml_next(&xml, element) != XML_EOF || g.layer_count == 0)
        refuse(&xml, "no keyMap in the layout");
}

// ---- the table ----

static int compare_units(const uint16_t *a, size_t a_length, const uint16_t *b, size_t b_length)
{
    size_t common = a_length < b_length ? a_length : b_length;
    for (size_t i = 0; i < common; i++) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    }
    return a_length == b_length ? 0 : a_length < b_length ? -1 : 1;
}

static int compare_transforms(const void *a, const void *b)
{
    const struct transform *left = a, *right = b;
    return compare_units(left->from, left->from_length, right->from, right->from_length);
}

// Where these units are in `text`, added when they are not there yet.
static uint32_t intern(const uint16_t *units, size_t length)
{
    for (uint32_t at = 0; at + length <= g.text_length; at++) {
        if (memcmp(g.text + at, units, length * sizeof units[0]) == 0)
            return at;
    }
    if (length > TEXT_MAX - g.text_length)
        refuse(NULL, "more than %u UTF-16 units of text", TEXT_MAX);
    memcpy(g.text + g.text_length, units, length * sizeof units[0]);
    g.text_length += (uint32_t)length;
    return g.text_length - (uint32_t)length;
}

static void build(void)
{
    size_t kept = 0;

    qsort(g.transforms, g.transform_count, sizeof g.transforms[0], compare_transforms);
    for (size_t i = 0; i < g.transform_count; i++) {
        struct transform *transform = &g.transforms[i];
        if (kept != 0 && compare_transforms(&g.transforms[kept - 1], transform) == 0) {
            const struct transform *before = &g.transforms[kept - 1];
            if (compare_units(before->to, before->to_length, transform->to, transform->to_length) !=
                0)
                refuse(NULL,
                       "two transforms have the same from (it begins U+%04X) and not "
                       "the same to",
                       (unsigned)transform->from[0]);
            continue; // said twice, meant once
        }
        transform->from_offset = intern(transform->from, transform->from_length);
        transform->to_offset = intern(transform->to, transform->to_length);
        g.transforms[kept++] = *transform;
    }
    g.transform_count = kept;

    for (size_t l = 0; l < g.layer_count; l++) {
        for (size_t k = 0; k < KEY_LAYOUT_KEYS; k++) {
            struct output *output = &g.layers[l].keys[k];
            if (output->length == 0)
                continue;
            output->offset = intern(output->units, output->length);
            for (size_t t = 0; t < g.transform_count && !output->no_transform; t++) {
                const struct transform *transform = &g.transforms[t];
                output->dead =
                    output->dead || (output->length < transform->from_length &&
                                     memcmp(output->units, transform->from,
                                            output->length * sizeof output->units[0]) == 0);
            }
            if (output->dead && output->length > KEY_LAYOUT_PENDING_MAX)
                refuse(NULL, "key code %zu is a dead key of %u UTF-16 units; at most %u can wait",
                       k, (unsigned)output->length, KEY_LAYOUT_PENDING_MAX);
        }
    }
}

static void write_table(FILE *out, const char *symbol)
{
    fprintf(out, "/* SPDX-License-Identifier: BSD-2-Clause */\n");
    fprintf(out, "/* Copyright (c) 2026 The GRAPHYX Authors */\n\n");
    fprintf(out, "/* Generated by keylayout_gen from Unicode CLDR's keyboard data for the\n");
    fprintf(out, "   locale %s. Not to be edited: change the generator or the data. */\n\n",
            g.locale);
    fprintf(out, "#include \"keylayout.h\"\n\n");
    fprintf(out, "extern const struct key_layout %s;\n\n", symbol);

    // C has no array of no elements; the counts say what is real.
    fprintf(out, "static const uint16_t text[] = {");
    for (uint32_t i = 0; i < g.text_length; i++)
        fprintf(out, "%s0x%04X,", i % 12 == 0 ? "\n    " : " ", (unsigned)g.text[i]);
    fprintf(out, "%s\n};\n\n", g.text_length == 0 ? "\n    0," : "");

    fprintf(out, "static const struct key_layer_rule rules[] = {\n");
    for (size_t i = 0; i < g.rule_count; i++)
        fprintf(out, "    {0x%06X, 0x%06X},\n", (unsigned)g.rules[i].required,
                (unsigned)g.rules[i].optional);
    fprintf(out, "};\n\n");

    fprintf(out, "static const struct key_layer layers[] = {\n");
    for (size_t l = 0; l < g.layer_count; l++) {
        const struct layer *layer = &g.layers[l];
        fprintf(out, "    {%u, %u, {\n", (unsigned)layer->rule_first, (unsigned)layer->rule_count);
        bool any = false;
        for (size_t k = 0; k < KEY_LAYOUT_KEYS; k++) {
            const struct output *output = &layer->keys[k];
            any = any || output->length != 0;
            if (output->length != 0)
                fprintf(out, "        [%zu] = {%u, %u, %s},\n", k, (unsigned)output->offset,
                        (unsigned)output->length, output->dead ? "true" : "false");
        }
        // An initializer list cannot be empty in C11.
        fprintf(out, "%s    }},\n", any ? "" : "        [0] = {0, 0, false},\n");
    }
    fprintf(out, "};\n\n");

    fprintf(out, "static const struct key_transform transforms[] = {\n");
    for (size_t i = 0; i < g.transform_count; i++) {
        const struct transform *transform = &g.transforms[i];
        fprintf(out, "    {%u, %u, %u, %u},\n", (unsigned)transform->from_offset,
                (unsigned)transform->to_offset, (unsigned)transform->from_length,
                (unsigned)transform->to_length);
    }
    fprintf(out, "%s};\n\n", g.transform_count == 0 ? "    {0, 0, 0, 0},\n" : "");

    fprintf(out, "const struct key_layout %s = {\n", symbol);
    fprintf(out, "    .locale = \"%s\",\n", g.locale);
    fprintf(out, "    .rules = rules,\n    .layers = layers,\n    .transforms = transforms,\n");
    fprintf(out, "    .text = text,\n    .text_length = %u,\n", (unsigned)g.text_length);
    fprintf(out, "    .rule_count = %zu,\n    .layer_count = %zu,\n", g.rule_count, g.layer_count);
    fprintf(out, "    .transform_count = %zu,\n};\n", g.transform_count);
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: keylayout_gen <_platform.xml> <layout.xml> <symbol> <out.c>\n");
        return 2;
    }
    const char *symbol = argv[3], *out_path = argv[4];
    for (const char *p = symbol; *p != '\0' || p == symbol; p++) {
        bool digit = *p >= '0' && *p <= '9';
        bool letter = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_';
        if (!letter && !(digit && p != symbol))
            refuse(NULL, "\"%s\" is not a C identifier", symbol);
    }

    read_platform(argv[1]);
    read_layout(argv[2]);
    build();

    // C11's "x": the open fails when the path exists, so nothing is ever overwritten.
    FILE *out = fopen(out_path, "wx");
    if (out == NULL)
        refuse(NULL, "%s: exists already or cannot be made; nothing is overwritten", out_path);
    write_table(out, symbol);
    bool failed = ferror(out) != 0;
    failed = fclose(out) != 0 || failed;
    if (failed) {
        // Half a table must not be taken for a whole one; the file is this run's own.
        remove(out_path);
        refuse(NULL, "%s: cannot be written", out_path);
    }
    free(g.files[0]);
    free(g.files[1]);
    return 0;
}
