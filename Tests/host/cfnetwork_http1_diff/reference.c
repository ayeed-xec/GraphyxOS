/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Reference HTTP/1.1 message parser. It sees the whole input at once, first splits a head
 * into lines and then looks at each line. It is written to be easy to check, not to be fast.
 */

#include "reference.h"

#include <stdlib.h>
#include <string.h>

#define HEAD_LIMIT 1048576u
#define LINE_LIMIT 65536u
#define FIELD_LIMIT 2000u
#define CHUNK_LINE_LIMIT 4096u
#define MAX_LENGTH 0x7fffffffffffffffull

#define FAULT(name) (1u << (name))

enum block_kind { BLOCK_RESPONSE, BLOCK_REQUEST, BLOCK_TRAILERS };

/* One line of a block: its content, without the line end. */
struct line {
    const uint8_t *data;
    size_t length;
};

/* A head or a trailer block after parsing. */
struct block {
    uint32_t faults;
    bool complete; /* the ending empty line was found */
    size_t size;   /* bytes through the LF of the ending empty line */
    int minor, status;
    struct ref_bytes reason, method, target;
    struct ref_pair *fields;
    size_t field_count;
};

/* ---- small helpers ---- */

static void *must_alloc(void *old, size_t size)
{
    void *memory = realloc(old, size == 0 ? 1 : size);
    if (memory == NULL) {
        abort();
    }
    return memory;
}

static struct ref_bytes copy_bytes(const uint8_t *data, size_t length)
{
    struct ref_bytes copy;
    copy.data = must_alloc(NULL, length + 1);
    if (length > 0) {
        memcpy(copy.data, data, length);
    }
    copy.data[length] = 0;
    copy.length = length;
    return copy;
}

static void append_bytes(struct ref_bytes *to, const uint8_t *data, size_t length)
{
    to->data = must_alloc(to->data, to->length + length + 1);
    if (length > 0) {
        memcpy(to->data + to->length, data, length);
    }
    to->length += length;
    to->data[to->length] = 0;
}

static void free_pairs(struct ref_pair *pairs, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        free(pairs[i].name.data);
        free(pairs[i].value.data);
    }
    free(pairs);
}

static void free_block(struct block *block)
{
    free(block->reason.data);
    free(block->method.data);
    free(block->target.data);
    free_pairs(block->fields, block->field_count);
    memset(block, 0, sizeof(*block));
}

static bool is_digit(uint8_t c)
{
    return c >= '0' && c <= '9';
}

static bool is_blank(uint8_t c)
{
    return c == ' ' || c == '\t';
}

static bool is_token_byte(uint8_t c)
{
    if (is_digit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
        return true;
    }
    return c != 0 && strchr("!#$%&'*+-.^_`|~", c) != NULL;
}

/* Bytes allowed in a field value and in a reason. */
static bool is_text_byte(uint8_t c)
{
    return c == '\t' || c == ' ' || (c >= 0x21 && c <= 0x7e) || c >= 0x80;
}

/* Bytes allowed in a request target. */
static bool is_target_byte(uint8_t c)
{
    return (c >= 0x21 && c <= 0x7e) || c >= 0x80;
}

static uint8_t lower(uint8_t c)
{
    return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c;
}

static bool equals_no_case(const uint8_t *data, size_t length, const char *word)
{
    if (length != strlen(word)) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (lower(data[i]) != lower((uint8_t)word[i])) {
            return false;
        }
    }
    return true;
}

/* Removes leading and trailing SP/HTAB. */
static void trim(const uint8_t **data, size_t *length)
{
    while (*length > 0 && is_blank((*data)[0])) {
        (*data)++;
        (*length)--;
    }
    while (*length > 0 && is_blank((*data)[*length - 1])) {
        (*length)--;
    }
}

/* ---- rules A and B: split a block into lines ---- */

struct line_list {
    struct line *lines;
    size_t count, room;
};

static void add_line(struct line_list *list, const uint8_t *data, size_t length)
{
    if (list->count == list->room) {
        list->room = list->room == 0 ? 64 : list->room * 2;
        list->lines = must_alloc(list->lines, list->room * sizeof(struct line));
    }
    list->lines[list->count].data = data;
    list->lines[list->count].length = length;
    list->count++;
}

/*
 * Collects the non-empty lines of the block. Empty lines before the start line are dropped.
 * A last line without LF is kept too (without a CR that is the very last input byte).
 */
static void split_lines(const uint8_t *input, size_t length, enum block_kind kind,
                        struct line_list *list, struct block *block)
{
    bool started = kind == BLOCK_TRAILERS; /* a trailer block has no start line */
    size_t pos = 0;
    while (pos < length) {
        const uint8_t *lf = memchr(input + pos, '\n', length - pos);
        if (lf == NULL) {
            size_t rest = length - pos;
            if (input[length - 1] == '\r') {
                rest--;
            }
            if (rest > 0) {
                add_line(list, input + pos, rest);
            }
            return;
        }
        size_t content = (size_t)(lf - (input + pos));
        if (content > 0 && lf[-1] == '\r') {
            content--;
        }
        size_t next = (size_t)(lf - input) + 1;
        if (content > 0) {
            add_line(list, input + pos, content);
            started = true;
        }
        else if (started) {
            block->complete = true;
            block->size = next;
            return;
        }
        pos = next;
    }
}

/* ---- rule D ---- */

static bool parse_status_line(const struct line *line, struct block *block)
{
    const uint8_t *p = line->data;
    size_t n = line->length;
    if (n < 8 || memcmp(p, "HTTP/1.", 7) != 0 || !is_digit(p[7])) {
        return false;
    }
    int minor = p[7] == '0' ? 0 : 1;
    size_t i = 8;
    if (i == n || p[i] != ' ') {
        return false;
    }
    while (i < n && p[i] == ' ') {
        i++;
    }
    if (n - i < 3 || !is_digit(p[i]) || !is_digit(p[i + 1]) || !is_digit(p[i + 2])) {
        return false;
    }
    int status = (p[i] - '0') * 100 + (p[i + 1] - '0') * 10 + (p[i + 2] - '0');
    if (status < 100) {
        return false;
    }
    i += 3;
    if (i < n) {
        if (p[i] != ' ') {
            return false;
        }
        while (i < n && p[i] == ' ') {
            i++;
        }
    }
    const uint8_t *reason = p + i;
    size_t reason_length = n - i;
    while (reason_length > 0 && is_blank(reason[reason_length - 1])) {
        reason_length--;
    }
    for (size_t k = i; k < n; k++) {
        if (!is_text_byte(p[k])) {
            return false;
        }
    }
    block->minor = minor;
    block->status = status;
    block->reason = copy_bytes(reason, reason_length);
    return true;
}

/* ---- rule E ---- */

static bool parse_request_line(const struct line *line, struct block *block)
{
    const uint8_t *p = line->data;
    size_t n = line->length;
    size_t method_length = 0;
    while (method_length < n && is_token_byte(p[method_length])) {
        method_length++;
    }
    if (method_length == 0 || method_length == n || p[method_length] != ' ') {
        return false;
    }
    size_t target_start = method_length + 1;
    size_t target_end = target_start;
    while (target_end < n && is_target_byte(p[target_end])) {
        target_end++;
    }
    if (target_end == target_start || target_end == n || p[target_end] != ' ') {
        return false;
    }
    const uint8_t *version = p + target_end + 1;
    if (n - (target_end + 1) != 8 || memcmp(version, "HTTP/1.", 7) != 0 || !is_digit(version[7])) {
        return false;
    }
    block->minor = version[7] == '0' ? 0 : 1;
    block->method = copy_bytes(p, method_length);
    block->target = copy_bytes(p + target_start, target_end - target_start);
    return true;
}

/* ---- rule F ---- */

static bool text_only(const uint8_t *data, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        if (!is_text_byte(data[i])) {
            return false;
        }
    }
    return true;
}

/* Parses the field and continuation lines lines[first..count). */
static void parse_field_lines(const struct line *lines, size_t first, size_t count,
                              struct block *block)
{
    bool have_previous = false;    /* some field line came before, good or bad */
    struct ref_bytes *open = NULL; /* value of the previous field line when it was good */
    for (size_t i = first; i < count; i++) {
        const uint8_t *p = lines[i].data;
        size_t n = lines[i].length;
        if (is_blank(p[0])) {
            /* continuation line */
            if (!have_previous) {
                block->faults |= FAULT(REF_FIELD_LINE);
            }
            trim(&p, &n);
            if (!text_only(p, n)) {
                block->faults |= FAULT(REF_FIELD_BYTE);
            }
            if (open != NULL && n > 0) {
                if (open->length > 0) {
                    append_bytes(open, (const uint8_t *)" ", 1);
                }
                append_bytes(open, p, n);
            }
            continue;
        }
        have_previous = true;
        open = NULL;
        const uint8_t *colon = memchr(p, ':', n);
        if (colon == NULL) {
            block->faults |= FAULT(REF_FIELD_LINE);
            continue;
        }
        size_t name_length = (size_t)(colon - p);
        bool name_ok = name_length > 0;
        for (size_t k = 0; k < name_length; k++) {
            if (!is_token_byte(p[k])) {
                name_ok = false;
            }
        }
        const uint8_t *value = colon + 1;
        size_t value_length = n - name_length - 1;
        trim(&value, &value_length);
        if (!text_only(value, value_length)) {
            block->faults |= FAULT(REF_FIELD_BYTE);
        }
        if (!name_ok) {
            block->faults |= FAULT(REF_FIELD_LINE);
            continue;
        }
        block->fields =
            must_alloc(block->fields, (block->field_count + 1) * sizeof(struct ref_pair));
        block->fields[block->field_count].name = copy_bytes(p, name_length);
        block->fields[block->field_count].value = copy_bytes(value, value_length);
        open = &block->fields[block->field_count].value;
        block->field_count++;
    }
}

/* ---- rules A-H for one block ---- */

static void parse_block(const uint8_t *input, size_t length, enum block_kind kind,
                        struct block *block)
{
    struct line_list list = {NULL, 0, 0};
    memset(block, 0, sizeof(*block));
    split_lines(input, length, kind, &list, block);

    /* Rule C: limits. They apply to complete and to incomplete blocks. */
    if (block->complete ? block->size > HEAD_LIMIT : length >= HEAD_LIMIT) {
        block->faults |= FAULT(REF_HEAD_SIZE);
    }
    size_t first_field = kind == BLOCK_TRAILERS ? 0 : 1;
    size_t field_lines = 0;
    for (size_t i = 0; i < list.count; i++) {
        if (list.lines[i].length > LINE_LIMIT) {
            block->faults |= FAULT(REF_LINE_SIZE);
        }
        /* Rule A: a CR inside the content is not part of a line end. */
        if (memchr(list.lines[i].data, '\r', list.lines[i].length) != NULL) {
            block->faults |= FAULT(REF_BARE_CR);
        }
        if (i >= first_field && !is_blank(list.lines[i].data[0])) {
            field_lines++;
        }
    }
    if (field_lines > FIELD_LIMIT) {
        block->faults |= FAULT(REF_FIELD_COUNT);
    }

    if (!block->complete) {
        /* Rule G: only the early check of a response start line is added. */
        if (kind == BLOCK_RESPONSE && list.count > 0) {
            size_t present = list.lines[0].length < 7 ? list.lines[0].length : 7;
            if (memcmp(list.lines[0].data, "HTTP/1.", present) != 0) {
                block->faults |= FAULT(REF_START_LINE);
            }
        }
        free(list.lines);
        return;
    }

    /* Rule H: every fault of the complete block. */
    if (kind == BLOCK_RESPONSE && !parse_status_line(&list.lines[0], block)) {
        block->faults |= FAULT(REF_START_LINE);
    }
    if (kind == BLOCK_REQUEST && !parse_request_line(&list.lines[0], block)) {
        block->faults |= FAULT(REF_START_LINE);
    }
    parse_field_lines(list.lines, first_field, list.count, block);
    free(list.lines);
}

/* ---- rule I: framing ---- */

static bool field_is(const struct ref_pair *field, const char *name)
{
    return equals_no_case(field->name.data, field->name.length, name);
}

static size_t count_fields(const struct ref_message *m, const char *name)
{
    size_t count = 0;
    for (size_t i = 0; i < m->field_count; i++) {
        if (field_is(&m->fields[i], name)) {
            count++;
        }
    }
    return count;
}

/* Is the token in the comma-separated list? */
static bool list_has(const struct ref_bytes *list, const char *token)
{
    size_t start = 0;
    for (size_t i = 0; i <= list->length; i++) {
        if (i == list->length || list->data[i] == ',') {
            const uint8_t *item = list->data + start;
            size_t item_length = i - start;
            trim(&item, &item_length);
            if (equals_no_case(item, item_length, token)) {
                return true;
            }
            start = i + 1;
        }
    }
    return false;
}

static bool connection_has(const struct ref_message *m, const char *token)
{
    for (size_t i = 0; i < m->field_count; i++) {
        if (field_is(&m->fields[i], "connection") && list_has(&m->fields[i].value, token)) {
            return true;
        }
    }
    return false;
}

/* One Content-Length list element: 1 or more digits, value <= MAX_LENGTH. */
static bool parse_length(const uint8_t *data, size_t length, uint64_t *value)
{
    uint64_t total = 0;
    if (length == 0) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (!is_digit(data[i])) {
            return false;
        }
        uint64_t digit = (uint64_t)(data[i] - '0');
        if (total > (MAX_LENGTH - digit) / 10) {
            return false;
        }
        total = total * 10 + digit;
    }
    *value = total;
    return true;
}

/* Step 3: all Content-Length fields. */
static void read_content_length(struct ref_message *m)
{
    bool bad = false, differ = false, have = false;
    uint64_t first = 0;
    for (size_t f = 0; f < m->field_count; f++) {
        const struct ref_bytes *list = &m->fields[f].value;
        if (!field_is(&m->fields[f], "content-length")) {
            continue;
        }
        size_t start = 0;
        for (size_t i = 0; i <= list->length; i++) {
            if (i < list->length && list->data[i] != ',') {
                continue;
            }
            const uint8_t *item = list->data + start;
            size_t item_length = i - start;
            uint64_t value = 0;
            trim(&item, &item_length);
            if (!parse_length(item, item_length, &value)) {
                bad = true;
            }
            else if (!have) {
                first = value;
                have = true;
            }
            else if (value != first) {
                differ = true;
            }
            start = i + 1;
        }
    }
    if (bad) {
        m->faults |= FAULT(REF_LENGTH);
    }
    else if (differ) {
        m->faults |= FAULT(REF_LENGTHS_DIFFER);
    }
    else {
        m->body_kind = REF_BODY_LENGTH;
        m->length = first;
    }
}

static void frame_message(struct ref_message *m, bool response, enum ref_asked asked)
{
    bool decided = false;
    m->body_kind = REF_BODY_NONE;
    if (response) {
        /* Step 1: the status or the request decides; length fields are not looked at. */
        if (m->status == 101) {
            m->switching = true;
            decided = true;
        }
        else if (m->status <= 199) {
            m->interim = true;
            decided = true;
        }
        else if (asked == REF_ASKED_CONNECT && m->status >= 200 && m->status <= 299) {
            /* Any 2xx, a 204 too, opens the tunnel: RFC 9110 9.3.6. */
            m->switching = true;
            decided = true;
        }
        else if (m->status == 204 || m->status == 304 || asked == REF_ASKED_HEAD) {
            decided = true;
        }
    }
    size_t codings = count_fields(m, "transfer-encoding");
    size_t lengths = count_fields(m, "content-length");
    if (decided) {
        /* nothing more */
    }
    else if (codings > 0) {
        /* Step 2. */
        bool chunked = false;
        for (size_t i = 0; i < m->field_count; i++) {
            const struct ref_pair *field = &m->fields[i];
            if (field_is(field, "transfer-encoding")) {
                chunked = equals_no_case(field->value.data, field->value.length, "chunked");
            }
        }
        if (codings != 1 || !chunked || m->minor == 0) {
            m->faults |= FAULT(REF_CODING);
        }
        if (lengths > 0) {
            m->faults |= FAULT(REF_LENGTH_AND_CHUNKED);
        }
        if (m->faults == 0) {
            m->body_kind = REF_BODY_CHUNKED;
        }
    }
    else if (lengths > 0) {
        read_content_length(m);
    }
    else if (response) {
        m->body_kind = REF_BODY_CLOSE;
    }
    if (m->faults != 0) {
        return;
    }

    if (m->body_kind == REF_BODY_CLOSE || m->switching) {
        m->keep_alive = false;
    }
    else if (m->minor == 1) {
        m->keep_alive = !connection_has(m, "close");
    }
    else {
        m->keep_alive = connection_has(m, "keep-alive") && !connection_has(m, "close");
    }
}

/* ---- rule J: bodies ---- */

static int hex_value(uint8_t c)
{
    if (is_digit(c)) {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/*
 * Reads one chunk line at *pos. Returns true and the size when the line is complete and
 * good; *pos is then behind its CR LF. Otherwise sets a fault or cut and returns false.
 */
static bool read_chunk_line(const uint8_t *in, size_t length, size_t *pos, uint64_t *size,
                            struct ref_message *m)
{
    size_t start = *pos, p = *pos;
    size_t digits = 0;
    uint64_t value = 0;
    while (p < length && hex_value(in[p]) >= 0) {
        digits++;
        if (digits > 16) {
            m->faults |= FAULT(REF_CHUNK_SIZE);
            return false;
        }
        value = (value << 4) | (uint64_t)hex_value(in[p]);
        p++;
    }
    if (value > MAX_LENGTH) {
        m->faults |= FAULT(REF_CHUNK_SIZE);
        return false;
    }
    if (p == length) {
        m->cut = true;
        return false;
    }
    if (digits == 0) {
        m->faults |= FAULT(REF_CHUNK_SIZE);
        return false;
    }
    if (in[p] == '\n') {
        m->faults |= FAULT(REF_CHUNK_LINE);
        return false;
    }
    if (is_blank(in[p]) || in[p] == ';') {
        /* extension: blanks, ';', then anything but CR and LF */
        while (p < length && is_blank(in[p])) {
            p++;
            if (p - start > CHUNK_LINE_LIMIT) {
                m->faults |= FAULT(REF_CHUNK_LINE);
                return false;
            }
        }
        if (p == length) {
            m->cut = true;
            return false;
        }
        if (in[p] != ';') {
            m->faults |= FAULT(REF_CHUNK_LINE);
            return false;
        }
        while (p < length && in[p] != '\r' && in[p] != '\n') {
            p++;
            if (p - start > CHUNK_LINE_LIMIT) {
                m->faults |= FAULT(REF_CHUNK_LINE);
                return false;
            }
        }
        if (p == length) {
            m->cut = true;
            return false;
        }
        if (in[p] == '\n') {
            m->faults |= FAULT(REF_CHUNK_LINE);
            return false;
        }
    }
    else if (in[p] != '\r') {
        m->faults |= FAULT(REF_CHUNK_SIZE);
        return false;
    }
    /* in[p] is CR; LF must follow */
    p++;
    if (p == length) {
        m->cut = true;
        return false;
    }
    if (in[p] != '\n') {
        m->faults |= FAULT(REF_CHUNK_LINE);
        return false;
    }
    *pos = p + 1;
    *size = value;
    return true;
}

static void read_chunked(const uint8_t *in, size_t length, size_t pos, struct ref_message *m)
{
    struct ref_bytes body = copy_bytes(NULL, 0);
    for (;;) {
        uint64_t size = 0;
        if (!read_chunk_line(in, length, &pos, &size, m)) {
            break;
        }
        if (size == 0) {
            struct block trailers;
            parse_block(in + pos, length - pos, BLOCK_TRAILERS, &trailers);
            m->faults |= trailers.faults;
            if (trailers.faults != 0) {
                free_block(&trailers);
                break;
            }
            if (!trailers.complete) {
                free_block(&trailers);
                m->cut = true;
                break;
            }
            m->trailers = trailers.fields;
            m->trailer_count = trailers.field_count;
            m->body = body;
            m->proof = REF_PROOF_LAST_CHUNK;
            m->consumed = pos + trailers.size;
            return;
        }
        if (size > (uint64_t)(length - pos)) {
            m->cut = true;
            break;
        }
        append_bytes(&body, in + pos, (size_t)size);
        pos += (size_t)size;
        /* CR LF must follow the data */
        if (pos == length) {
            m->cut = true;
            break;
        }
        if (in[pos] != '\r') {
            m->faults |= FAULT(REF_CHUNK_END);
            break;
        }
        if (pos + 1 == length) {
            m->cut = true;
            break;
        }
        if (in[pos + 1] != '\n') {
            m->faults |= FAULT(REF_CHUNK_END);
            break;
        }
        pos += 2;
    }
    free(body.data);
}

/* ---- whole message ---- */

static void parse_message(const uint8_t *input, size_t length, bool response, enum ref_asked asked,
                          struct ref_message *out)
{
    struct block head;
    memset(out, 0, sizeof(*out));
    parse_block(input, length, response ? BLOCK_RESPONSE : BLOCK_REQUEST, &head);
    if (head.faults != 0 || !head.complete) {
        out->faults = head.faults;
        out->cut = head.faults == 0;
        free_block(&head);
        return;
    }
    out->head_ok = true;
    out->minor = head.minor;
    out->status = head.status;
    out->reason = head.reason;
    out->method = head.method;
    out->target = head.target;
    out->fields = head.fields;
    out->field_count = head.field_count;

    frame_message(out, response, asked);
    if (out->faults != 0) {
        return;
    }

    size_t rest = length - head.size;
    switch (out->body_kind) {
    case REF_BODY_NONE:
        out->proof = REF_PROOF_NO_BODY;
        out->consumed = head.size;
        break;
    case REF_BODY_LENGTH:
        if (out->length > (uint64_t)rest) {
            out->cut = true;
            break;
        }
        out->body = copy_bytes(input + head.size, (size_t)out->length);
        out->proof = REF_PROOF_LENGTH;
        out->consumed = head.size + (size_t)out->length;
        break;
    case REF_BODY_CLOSE:
        out->body = copy_bytes(input + head.size, rest);
        out->proof = REF_PROOF_CONNECTION;
        out->consumed = length;
        break;
    case REF_BODY_CHUNKED:
        read_chunked(input, length, head.size, out);
        break;
    }
}

void ref_parse_response(const uint8_t *input, size_t length, enum ref_asked asked,
                        struct ref_message *out)
{
    parse_message(input, length, true, asked, out);
}

void ref_parse_request(const uint8_t *input, size_t length, struct ref_message *out)
{
    parse_message(input, length, false, REF_ASKED_OTHER, out);
}

void ref_free(struct ref_message *message)
{
    free(message->reason.data);
    free(message->method.data);
    free(message->target.data);
    free(message->body.data);
    free_pairs(message->fields, message->field_count);
    free_pairs(message->trailers, message->trailer_count);
    memset(message, 0, sizeof(*message));
}
