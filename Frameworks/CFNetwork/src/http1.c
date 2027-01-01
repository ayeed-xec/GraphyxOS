/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HTTP/1.1 messages as bytes. See http1.h for the contract and ADR-532 for
 * the choices. This file includes no system header and calls no library, so
 * that it builds the same way for the system, for a host test and for a
 * fuzzer.
 */

#include "http1.h"

#define CR '\r'
#define LF '\n'
#define SP ' '
#define HT '\t'

/* Classes of bytes: RFC 9110 5.6.2 (token), 5.5 (field value), RFC 9112 3.2. */
static bool is_digit(uint8_t c)
{
    return c >= '0' && c <= '9';
}

/* One bit for each ASCII byte: letters, digits and !#$%&'*+-.^_`|~ */
static const uint64_t token_bytes[2] = {0x03ff6cfa00000000, 0x57ffffffc7fffffe};

static bool is_token_byte(uint8_t c)
{
    return c < 0x80 && (token_bytes[c >> 6] >> (c & 63) & 1) != 0;
}

/* A byte that shows: VCHAR or obs-text. */
static bool is_visible(uint8_t c)
{
    return (c >= 0x21 && c <= 0x7e) || c >= 0x80;
}

static bool is_blank(uint8_t c)
{
    return c == SP || c == HT;
}

static bool is_value_byte(uint8_t c)
{
    return is_visible(c) || is_blank(c);
}

/*
 * True when one of eight bytes is a control byte (below 0x20, or 0x7f). Most
 * of a head is long stretches without one, and a line end is one, so the
 * scans below pass over eight bytes at a time. (Going straight to the place
 * that the test found was measured and is slower.)
 */
static bool has_control(const uint8_t *bytes)
{
    const uint64_t ones = 0x0101010101010101, tops = 0x8080808080808080;
    uint64_t w, del;

    __builtin_memcpy(&w, bytes, sizeof w);
    del = w ^ (ones * 0x7f);
    return ((((w - ones * 0x20) & ~w) | ((del - ones) & ~del)) & tops) != 0;
}

/* True when bytes[from, to) may all stand in a field value. */
static bool all_value_bytes(const uint8_t *bytes, size_t from, size_t to)
{
    while (from < to) {
        if (to - from >= 8 && !has_control(bytes + from)) {
            from += 8;
            continue;
        }
        if (!is_value_byte(bytes[from]))
            return false;
        from++;
    }
    return true;
}

static uint8_t lower(uint8_t c)
{
    return (c >= 'A' && c <= 'Z') ? (uint8_t)(c + ('a' - 'A')) : c;
}

static int hex_value(uint8_t c)
{
    if (is_digit(c))
        return c - '0';
    c = lower(c);
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

int h1_url_error(enum h1_result result)
{
    switch (result) {
    case H1_OK:
    case H1_MORE:
        return 0;
    case H1_E_START_LINE:
    case H1_E_BARE_CR:
    case H1_E_FIELD_LINE:
    case H1_E_FIELD_BYTE:
    case H1_E_LENGTH:
    case H1_E_LENGTHS_DIFFER:
    case H1_E_CODING:
    case H1_E_CHUNK_SIZE:
    case H1_E_CHUNK_LINE:
    case H1_E_CHUNK_END:
        return -1017; /* NSURLErrorCannotParseResponse */
    case H1_E_HEAD_SIZE:
    case H1_E_LINE_SIZE:
    case H1_E_FIELD_COUNT:
        return -1103; /* NSURLErrorDataLengthExceedsMaximum */
    case H1_E_LENGTH_AND_CHUNKED:
    case H1_E_CUT:
        return -1005; /* NSURLErrorNetworkConnectionLost */
    case H1_E_REQUEST:
        return -1000; /* NSURLErrorBadURL */
    }
    return -1017;
}

/* The first bytes of every status line that is accepted (row D2). */
static const uint8_t version_prefix[7] = {'H', 'T', 'T', 'P', '/', '1', '.'};

enum h1_result h1_head_find(struct h1_head_state *state, enum h1_head_kind kind,
                            const uint8_t *buffer, size_t length, size_t *head_length)
{
    size_t i = state->position;
    size_t line_start = state->line_start;

    for (; i < length; i++) {
        uint8_t c = buffer[i];
        bool after_cr = i > line_start && buffer[i - 1] == CR;

        if (i >= H1_MAX_HEAD)
            return H1_E_HEAD_SIZE;
        if (after_cr && c != LF)
            return H1_E_BARE_CR;
        if (c == LF) {
            bool empty = i - line_start == (after_cr ? 1u : 0u);

            line_start = i + 1;
            if (!empty) {
                /* Whatever the start line was, the parser judges the rest of it. */
                if (state->started)
                    state->checked = sizeof version_prefix;
                continue;
            }
            if (kind != H1_HEAD_TRAILERS && !state->started)
                continue; /* an empty line before the start line */
            state->position = i + 1;
            state->line_start = line_start;
            *head_length = i + 1;
            return H1_OK;
        }
        if (c == CR)
            continue; /* a line end or row D4; the next byte says which */
        if (i == line_start) {
            if (kind != H1_HEAD_TRAILERS && !state->started) {
                state->started = 1;
            }
            else if (!is_blank(c)) {
                if (state->lines == H1_MAX_FIELDS)
                    return H1_E_FIELD_COUNT;
                state->lines++;
            }
        }
        if (kind == H1_HEAD_RESPONSE && state->checked < sizeof version_prefix) {
            if (c != version_prefix[state->checked])
                return H1_E_START_LINE;
            state->checked++;
        }
        if (i - line_start >= H1_MAX_LINE)
            return H1_E_LINE_SIZE;

        /* This byte was an ordinary one; pass over the ordinary ones after it. */
        if (kind != H1_HEAD_RESPONSE || state->checked == sizeof version_prefix) {
            size_t end = length < H1_MAX_HEAD ? length : H1_MAX_HEAD;

            if (end > line_start + H1_MAX_LINE)
                end = line_start + H1_MAX_LINE;
            while (end - i > 8 && !has_control(buffer + i + 1))
                i += 8;
        }
    }
    state->position = i;
    state->line_start = line_start;
    /* A head that has not ended within the limit cannot end within it. */
    return i >= H1_MAX_HEAD ? H1_E_HEAD_SIZE : H1_MORE;
}

/*
 * One line of a complete head: content is buffer[*start, *end), and *next is
 * where the following line begins.
 */
static enum h1_result take_line(const uint8_t *buffer, size_t length, size_t from, size_t *start,
                                size_t *end, size_t *next)
{
    size_t i = from;

    while (i < length && buffer[i] != LF) {
        if (length - i >= 8 && !has_control(buffer + i)) {
            i += 8;
            continue;
        }
        if (buffer[i] == CR && (i + 1 >= length || buffer[i + 1] != LF))
            return i + 1 >= length ? H1_MORE : H1_E_BARE_CR;
        i++;
    }
    if (i >= length)
        return H1_MORE;
    *start = from;
    *end = (i > from && buffer[i - 1] == CR) ? i - 1 : i;
    *next = i + 1;
    if (*end - *start > H1_MAX_LINE)
        return H1_E_LINE_SIZE;
    return H1_OK;
}

static struct h1_span span(size_t start, size_t end)
{
    struct h1_span s = {(uint32_t)start, (uint32_t)(end - start)};

    return s;
}

static void trim(const uint8_t *buffer, size_t *start, size_t *end)
{
    while (*start < *end && is_blank(buffer[*start]))
        (*start)++;
    while (*end > *start && is_blank(buffer[*end - 1]))
        (*end)--;
}

/* "HTTP/1." and one digit at buffer[at]. Sets *minor. */
static bool take_version(const uint8_t *buffer, size_t at, size_t end, uint8_t *minor)
{
    if (end - at < sizeof version_prefix + 1)
        return false;
    for (size_t i = 0; i < sizeof version_prefix; i++) {
        if (buffer[at + i] != version_prefix[i])
            return false;
    }
    if (!is_digit(buffer[at + sizeof version_prefix]))
        return false;
    /* A later minor version is read as 1.1 (RFC 9110 2.5). */
    *minor = buffer[at + sizeof version_prefix] == '0' ? 0 : 1;
    return true;
}

/* The field lines of a head, from `from` to the empty line. */
static enum h1_result take_fields(uint8_t *buffer, size_t length, size_t from,
                                  struct h1_field *fields, size_t capacity, size_t *field_count)
{
    size_t count = 0;

    for (;;) {
        size_t start, end, next;
        enum h1_result result = take_line(buffer, length, from, &start, &end, &next);

        if (result != H1_OK)
            return result;
        from = next;
        if (start == end)
            break;

        if (is_blank(buffer[start])) {
            /* RFC 9112 5.2: a folded line goes on with the value before it. */
            struct h1_field *last;
            size_t to;

            if (count == 0)
                return H1_E_FIELD_LINE;
            last = &fields[count - 1];
            trim(buffer, &start, &end);
            if (!all_value_bytes(buffer, start, end))
                return H1_E_FIELD_BYTE;
            if (start == end)
                continue;
            if (last->value.length == 0) {
                last->value = span(start, end);
                continue;
            }
            /* One space, then the piece, moved down over the line end. */
            to = (size_t)last->value.offset + last->value.length;
            buffer[to++] = SP;
            for (size_t i = start; i < end; i++)
                buffer[to++] = buffer[i];
            last->value.length = (uint32_t)(to - last->value.offset);
            continue;
        }

        size_t colon = start;

        while (colon < end && is_token_byte(buffer[colon]))
            colon++;
        if (colon == start || colon == end || buffer[colon] != ':')
            return H1_E_FIELD_LINE; /* row D13 */
        if (count == capacity || count == H1_MAX_FIELDS)
            return H1_E_FIELD_COUNT;

        size_t value = colon + 1;

        trim(buffer, &value, &end);
        if (!all_value_bytes(buffer, value, end))
            return H1_E_FIELD_BYTE; /* row D13 */
        fields[count].name = span(start, colon);
        fields[count].value = span(value, end);
        count++;
    }
    *field_count = count;
    return H1_OK;
}

/* The start line of a head: the first line that is not empty. */
static enum h1_result take_start_line(const uint8_t *buffer, size_t length, size_t *start,
                                      size_t *end, size_t *next)
{
    size_t from = 0;

    for (;;) {
        enum h1_result result = take_line(buffer, length, from, start, end, next);

        if (result != H1_OK)
            return result;
        if (*start != *end)
            return H1_OK;
        from = *next;
    }
}

enum h1_result h1_response_parse(uint8_t *buffer, size_t length, struct h1_response *response,
                                 struct h1_field *fields, size_t capacity)
{
    size_t start, end, next, at;
    unsigned status = 0;
    enum h1_result result;

    if (length > H1_MAX_HEAD)
        return H1_E_HEAD_SIZE;
    result = take_start_line(buffer, length, &start, &end, &next);
    if (result != H1_OK)
        return result;

    /* status-line = HTTP-version SP status-code SP [ reason-phrase ], RFC 9112 4. */
    if (!take_version(buffer, start, end, &response->minor))
        return H1_E_START_LINE;
    at = start + sizeof version_prefix + 1;
    if (at == end || buffer[at] != SP)
        return H1_E_START_LINE;
    while (at < end && buffer[at] == SP)
        at++;
    if (end - at < 3)
        return H1_E_START_LINE;
    for (int i = 0; i < 3; i++) {
        if (!is_digit(buffer[at + (size_t)i]))
            return H1_E_START_LINE;
        status = status * 10 + (unsigned)(buffer[at + (size_t)i] - '0');
    }
    at += 3;
    if (status < 100)
        return H1_E_START_LINE;
    if (at < end) {
        if (buffer[at] != SP)
            return H1_E_START_LINE;
        while (at < end && buffer[at] == SP)
            at++;
    }
    while (end > at && is_blank(buffer[end - 1]))
        end--;
    if (!all_value_bytes(buffer, at, end))
        return H1_E_START_LINE;
    response->status = (uint16_t)status;
    response->reason = span(at, end);
    return take_fields(buffer, length, next, fields, capacity, &response->field_count);
}

enum h1_result h1_request_parse(uint8_t *buffer, size_t length, struct h1_request *request,
                                struct h1_field *fields, size_t capacity)
{
    size_t start, end, next, at, mark;
    enum h1_result result;

    if (length > H1_MAX_HEAD)
        return H1_E_HEAD_SIZE;
    result = take_start_line(buffer, length, &start, &end, &next);
    if (result != H1_OK)
        return result;

    /* request-line = method SP request-target SP HTTP-version, RFC 9112 3. */
    at = start;
    while (at < end && is_token_byte(buffer[at]))
        at++;
    if (at == start || at == end || buffer[at] != SP)
        return H1_E_START_LINE;
    request->method = span(start, at);
    mark = ++at;
    while (at < end && is_visible(buffer[at]))
        at++;
    if (at == mark || at == end || buffer[at] != SP)
        return H1_E_START_LINE;
    request->target = span(mark, at);
    at++;
    if (end - at != sizeof version_prefix + 1 || !take_version(buffer, at, end, &request->minor))
        return H1_E_START_LINE;
    return take_fields(buffer, length, next, fields, capacity, &request->field_count);
}

enum h1_result h1_trailers_parse(uint8_t *buffer, size_t length, struct h1_field *fields,
                                 size_t capacity, size_t *field_count)
{
    if (length > H1_MAX_HEAD)
        return H1_E_HEAD_SIZE;
    return take_fields(buffer, length, 0, fields, capacity, field_count);
}

/* buffer[start, start + length) is `word`, which is in lower case, without regard to case. */
static bool same_word(const uint8_t *buffer, size_t start, size_t length, const char *word)
{
    size_t i = 0;

    for (; i < length; i++) {
        if (word[i] == '\0' || lower(buffer[start + i]) != (uint8_t)word[i])
            return false;
    }
    return word[i] == '\0';
}

bool h1_field_is(const uint8_t *buffer, const struct h1_field *field, const char *name)
{
    return same_word(buffer, field->name.offset, field->name.length, name);
}

/*
 * The next element of a comma list in buffer[*at, end), without the blanks
 * around it. False when the list is used up.
 */
static bool take_element(const uint8_t *buffer, size_t *at, size_t end, size_t *start, size_t *stop,
                         bool *last)
{
    size_t i = *at;

    if (i > end)
        return false;
    *start = i;
    while (i < end && buffer[i] != ',')
        i++;
    *stop = i;
    *last = i == end;
    *at = i + 1;
    trim(buffer, start, stop);
    return true;
}

/* True when a Connection field names `word`. */
static bool connection_has(const uint8_t *buffer, const struct h1_field *fields, size_t count,
                           const char *word)
{
    for (size_t f = 0; f < count; f++) {
        size_t at, end, start, stop;
        bool last;

        if (!h1_field_is(buffer, &fields[f], "connection"))
            continue;
        at = fields[f].value.offset;
        end = at + fields[f].value.length;
        while (take_element(buffer, &at, end, &start, &stop, &last)) {
            if (same_word(buffer, start, stop - start, word))
                return true;
            if (last)
                break;
        }
    }
    return false;
}

/*
 * Transfer-Encoding and Content-Length, RFC 9112 6.1 to 6.3. Leaves
 * H1_BODY_NONE when neither field is there.
 */
static enum h1_result body_fields(const uint8_t *buffer, const struct h1_field *fields,
                                  size_t count, uint8_t minor, struct h1_framing *framing)
{
    size_t codings = 0, lengths = 0;
    bool chunked = false, have_length = false, differ = false;
    uint64_t length = 0;

    for (size_t f = 0; f < count; f++) {
        if (h1_field_is(buffer, &fields[f], "transfer-encoding")) {
            codings++;
            chunked = same_word(buffer, fields[f].value.offset, fields[f].value.length, "chunked");
        }
        else if (h1_field_is(buffer, &fields[f], "content-length")) {
            lengths++;
        }
    }

    framing->kind = H1_BODY_NONE;
    framing->length = 0;
    if (codings > 0) {
        /* Row D15: one coding, and it is chunked; never on HTTP/1.0. */
        if (codings != 1 || !chunked || minor == 0)
            return H1_E_CODING;
        if (lengths > 0)
            return H1_E_LENGTH_AND_CHUNKED;
        framing->kind = H1_BODY_CHUNKED;
        return H1_OK;
    }
    if (lengths == 0)
        return H1_OK;

    for (size_t f = 0; f < count; f++) {
        size_t at, end, start, stop;
        bool last;

        if (!h1_field_is(buffer, &fields[f], "content-length"))
            continue;
        at = fields[f].value.offset;
        end = at + fields[f].value.length;
        while (take_element(buffer, &at, end, &start, &stop, &last)) {
            uint64_t value = 0;

            if (start == stop)
                return H1_E_LENGTH; /* row D5 */
            for (size_t i = start; i < stop; i++) {
                uint64_t digit;

                if (!is_digit(buffer[i]))
                    return H1_E_LENGTH;
                digit = (uint64_t)(buffer[i] - '0');
                if (value > ((uint64_t)H1_MAX_LENGTH - digit) / 10)
                    return H1_E_LENGTH;
                value = value * 10 + digit;
            }
            if (have_length && value != length)
                differ = true; /* but a later one that is no number counts for more */
            have_length = true;
            length = value;
            if (last)
                break;
        }
    }
    if (differ)
        return H1_E_LENGTHS_DIFFER;
    framing->kind = H1_BODY_LENGTH;
    framing->length = length;
    return H1_OK;
}

static bool keeps_alive(const uint8_t *buffer, const struct h1_field *fields, size_t count,
                        uint8_t minor)
{
    if (connection_has(buffer, fields, count, "close"))
        return false;
    return minor != 0 || connection_has(buffer, fields, count, "keep-alive");
}

enum h1_result h1_response_framing(const uint8_t *buffer, const struct h1_response *response,
                                   const struct h1_field *fields, enum h1_asked asked,
                                   struct h1_framing *framing)
{
    unsigned status = response->status;
    enum h1_result result;

    framing->kind = H1_BODY_NONE;
    framing->length = 0;
    framing->interim = false;
    framing->switching = false;
    framing->keep_alive = false;

    /* RFC 9112 6.3 rules 1 and 2: these never have a body, whatever the fields say. */
    if (status == 101 || (asked == H1_ASKED_CONNECT && status >= 200 && status <= 299)) {
        framing->switching = true;
        return H1_OK;
    }
    if (status < 200) {
        framing->interim = true;
    }
    else if (status != 204 && status != 304 && asked != H1_ASKED_HEAD) {
        result = body_fields(buffer, fields, response->field_count, response->minor, framing);
        if (result != H1_OK)
            return result;
        if (framing->kind == H1_BODY_NONE) {
            /* Rule 8: the body ends with the connection. */
            framing->kind = H1_BODY_CLOSE;
            return H1_OK;
        }
    }
    framing->keep_alive = keeps_alive(buffer, fields, response->field_count, response->minor);
    return H1_OK;
}

enum h1_result h1_request_framing(const uint8_t *buffer, const struct h1_request *request,
                                  const struct h1_field *fields, struct h1_framing *framing)
{
    enum h1_result result;

    framing->interim = false;
    framing->switching = false;
    framing->keep_alive = false;
    result = body_fields(buffer, fields, request->field_count, request->minor, framing);
    if (result != H1_OK)
        return result;
    framing->keep_alive = keeps_alive(buffer, fields, request->field_count, request->minor);
    return H1_OK;
}

/* States of a body. */
enum {
    BODY_DATA,       /* bytes of the length, of a chunk, or until the connection ends */
    BODY_SIZE,       /* hex digits of a chunk size */
    BODY_SIZE_BLANK, /* blanks after the size; an extension must follow */
    BODY_EXTENSION,  /* skipped, row D16 */
    BODY_LINE_LF,    /* CR of a chunk line read */
    BODY_DATA_CR,    /* chunk data read; CR must follow */
    BODY_DATA_LF,
    BODY_TRAILERS, /* the caller reads the trailer block */
    BODY_DONE,
    BODY_FAILED
};

void h1_body_start(struct h1_body *body, const struct h1_framing *framing)
{
    body->remaining = 0;
    body->line = 0;
    body->digits = 0;
    body->result = H1_OK;
    body->kind = (uint8_t)framing->kind;
    switch (framing->kind) {
    case H1_BODY_NONE:
        body->state = BODY_DONE;
        break;
    case H1_BODY_LENGTH:
        body->remaining = framing->length;
        body->state = framing->length == 0 ? BODY_DONE : BODY_DATA;
        break;
    case H1_BODY_CHUNKED:
        body->state = BODY_SIZE;
        break;
    case H1_BODY_CLOSE:
        body->state = BODY_DATA;
        break;
    }
}

static enum h1_body_event body_fail(struct h1_body *body, enum h1_result result, size_t at,
                                    size_t *used)
{
    body->state = BODY_FAILED;
    body->result = (uint8_t)result;
    *used = at;
    return H1_BODY_ERROR;
}

enum h1_body_event h1_body_feed(struct h1_body *body, const uint8_t *input, size_t length,
                                size_t *used, size_t *offset, size_t *count)
{
    size_t i = 0;

    *used = 0;
    *offset = 0;
    *count = 0;
    for (;;) {
        uint8_t c;

        switch (body->state) {
        case BODY_DONE:
            *used = i;
            return H1_BODY_END;
        case BODY_FAILED:
            *used = i;
            return H1_BODY_ERROR;
        case BODY_TRAILERS:
            *used = i;
            return H1_BODY_TRAILERS;
        case BODY_DATA: {
            size_t n = length - i;

            if (n == 0) {
                *used = i;
                return H1_BODY_MORE;
            }
            if (body->kind != H1_BODY_CLOSE) {
                if ((uint64_t)n > body->remaining)
                    n = (size_t)body->remaining;
                body->remaining -= n;
                if (body->remaining == 0)
                    body->state = body->kind == H1_BODY_CHUNKED ? BODY_DATA_CR : BODY_DONE;
            }
            *offset = i;
            *count = n;
            *used = i + n;
            return H1_BODY_DATA;
        }
        default:
            break;
        }

        /* The states below read the lines around chunks, one byte at a time. */
        if (i == length) {
            *used = i;
            return H1_BODY_MORE;
        }
        c = input[i];
        switch (body->state) {
        case BODY_SIZE: {
            int value = hex_value(c);

            if (value >= 0) {
                /* Sixteen digits hold every length; a seventeenth is refused unread. */
                if (body->digits == 16)
                    return body_fail(body, H1_E_CHUNK_SIZE, i, used);
                body->remaining = body->remaining << 4 | (uint64_t)value;
                body->digits++;
                if (body->remaining > (uint64_t)H1_MAX_LENGTH)
                    return body_fail(body, H1_E_CHUNK_SIZE, i, used);
                break;
            }
            if (body->digits == 0)
                return body_fail(body, H1_E_CHUNK_SIZE, i, used);
            if (c == CR)
                body->state = BODY_LINE_LF;
            else if (c == ';')
                body->state = BODY_EXTENSION;
            else if (is_blank(c))
                body->state = BODY_SIZE_BLANK;
            else if (c == LF)
                return body_fail(body, H1_E_CHUNK_LINE, i, used);
            else
                return body_fail(body, H1_E_CHUNK_SIZE, i, used);
            break;
        }
        case BODY_SIZE_BLANK:
            if (c == ';')
                body->state = BODY_EXTENSION;
            else if (!is_blank(c))
                return body_fail(body, H1_E_CHUNK_LINE, i, used);
            break;
        case BODY_EXTENSION:
            if (c == CR)
                body->state = BODY_LINE_LF;
            else if (c == LF)
                return body_fail(body, H1_E_CHUNK_LINE, i, used);
            break;
        case BODY_LINE_LF:
            if (c != LF)
                return body_fail(body, H1_E_CHUNK_LINE, i, used);
            i++;
            if (body->remaining == 0) {
                body->state = BODY_TRAILERS;
                *used = i;
                return H1_BODY_TRAILERS;
            }
            body->state = BODY_DATA;
            continue;
        case BODY_DATA_CR:
            if (c != CR)
                return body_fail(body, H1_E_CHUNK_END, i, used);
            body->state = BODY_DATA_LF;
            break;
        case BODY_DATA_LF:
            if (c != LF)
                return body_fail(body, H1_E_CHUNK_END, i, used);
            body->state = BODY_SIZE;
            body->digits = 0;
            body->line = 0;
            body->remaining = 0;
            i++;
            continue;
        default:
            break;
        }
        if (body->state == BODY_SIZE || body->state == BODY_SIZE_BLANK ||
            body->state == BODY_EXTENSION) {
            if (body->line == H1_MAX_CHUNK_LINE)
                return body_fail(body, H1_E_CHUNK_LINE, i, used);
            body->line++;
        }
        i++;
    }
}

void h1_body_trailers_read(struct h1_body *body)
{
    if (body->state == BODY_TRAILERS)
        body->state = BODY_DONE;
}

enum h1_result h1_body_result(const struct h1_body *body)
{
    return body->state == BODY_FAILED ? (enum h1_result)body->result : H1_OK;
}

enum h1_proof h1_body_proof(const struct h1_body *body)
{
    if (body->state != BODY_DONE)
        return H1_PROOF_NONE;
    switch (body->kind) {
    case H1_BODY_LENGTH:
        return H1_PROOF_LENGTH;
    case H1_BODY_CHUNKED:
        return H1_PROOF_LAST_CHUNK;
    default:
        return H1_PROOF_NO_BODY;
    }
}

enum h1_result h1_body_end_of_input(const struct h1_body *body, enum h1_proof *proof)
{
    *proof = H1_PROOF_NONE;
    if (body->state == BODY_FAILED)
        return (enum h1_result)body->result;
    if (body->state == BODY_DONE) {
        *proof = h1_body_proof(body);
        return H1_OK;
    }
    if (body->kind == H1_BODY_CLOSE) {
        *proof = H1_PROOF_CONNECTION;
        return H1_OK;
    }
    return H1_E_CUT; /* row D3 and rule e */
}

bool h1_token_valid(const uint8_t *bytes, size_t length)
{
    if (length == 0)
        return false;
    for (size_t i = 0; i < length; i++) {
        if (!is_token_byte(bytes[i]))
            return false;
    }
    return true;
}

bool h1_target_valid(const uint8_t *bytes, size_t length)
{
    if (length == 0)
        return false;
    for (size_t i = 0; i < length; i++) {
        if (!is_visible(bytes[i]))
            return false;
    }
    return true;
}

bool h1_value_valid(const uint8_t *bytes, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        if (bytes[i] == CR || bytes[i] == LF || bytes[i] == 0)
            return false;
    }
    return true;
}

void h1_writer_start(struct h1_writer *writer, uint8_t *buffer, size_t capacity)
{
    writer->buffer = buffer;
    writer->capacity = capacity < H1_MAX_HEAD ? capacity : H1_MAX_HEAD;
    writer->length = 0;
    writer->result = H1_OK;
}

static void put(struct h1_writer *writer, const uint8_t *bytes, size_t length)
{
    if (writer->result != H1_OK)
        return;
    if (length > writer->capacity - writer->length) {
        writer->result = H1_E_HEAD_SIZE;
        return;
    }
    for (size_t i = 0; i < length; i++)
        writer->buffer[writer->length + i] = bytes[i];
    writer->length += length;
}

static void put_text(struct h1_writer *writer, const char *text)
{
    size_t length = 0;

    while (text[length] != '\0')
        length++;
    put(writer, (const uint8_t *)text, length);
}

static void refuse(struct h1_writer *writer)
{
    if (writer->result == H1_OK)
        writer->result = H1_E_REQUEST;
}

void h1_write_request_line(struct h1_writer *writer, const uint8_t *method, size_t method_length,
                           const uint8_t *target, size_t target_length)
{
    if (!h1_token_valid(method, method_length) || !h1_target_valid(target, target_length)) {
        refuse(writer);
        return;
    }
    put(writer, method, method_length);
    put_text(writer, " ");
    put(writer, target, target_length);
    put_text(writer, " HTTP/1.1\r\n");
}

void h1_write_status_line(struct h1_writer *writer, unsigned status, const uint8_t *reason,
                          size_t reason_length)
{
    uint8_t digits[3];

    if (status < 100 || status > 999) {
        refuse(writer);
        return;
    }
    for (size_t i = 0; i < reason_length; i++) {
        if (!is_value_byte(reason[i])) {
            refuse(writer);
            return;
        }
    }
    digits[0] = (uint8_t)('0' + status / 100);
    digits[1] = (uint8_t)('0' + status / 10 % 10);
    digits[2] = (uint8_t)('0' + status % 10);
    put_text(writer, "HTTP/1.1 ");
    put(writer, digits, sizeof digits);
    put_text(writer, " ");
    put(writer, reason, reason_length);
    put_text(writer, "\r\n");
}

void h1_write_field(struct h1_writer *writer, const uint8_t *name, size_t name_length,
                    const uint8_t *value, size_t value_length)
{
    if (!h1_token_valid(name, name_length) || !h1_value_valid(value, value_length)) {
        refuse(writer);
        return;
    }
    put(writer, name, name_length);
    put_text(writer, ": ");
    put(writer, value, value_length);
    put_text(writer, "\r\n");
}

enum h1_result h1_write_end(struct h1_writer *writer)
{
    put_text(writer, "\r\n");
    return writer->result;
}

size_t h1_chunk_line(uint8_t line[18], uint64_t size)
{
    static const char digits[] = "0123456789abcdef";
    size_t length = 0;
    int shift = 60;

    while (shift > 0 && (size >> shift) == 0)
        shift -= 4;
    for (; shift >= 0; shift -= 4)
        line[length++] = (uint8_t)digits[(size >> shift) & 0xf];
    line[length++] = CR;
    line[length++] = LF;
    return length;
}
