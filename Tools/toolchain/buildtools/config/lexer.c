/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Hand-written scanner for XNU's `config`, derived from
 * Kernel/xnu/SETUP/config/lexer.l (168 lines, 13 rules, no start conditions,
 * no REJECT, no yyless, no unput). The derivation is mechanical: every rule
 * below names the lexer.l rule it replaces, in the same order, so the two can
 * be read side by side.
 *
 * Why hand-written: `config` needs a scanner at build time and this tree
 * denies `lex` and `flex` by name (Tools/ci/check-host-tools.sh, S02 "tooling
 * boundary"); the precedent is Manifests/mig/scanner/lexxer.c. flex is GPL, and
 * ADR-21 records that the transcription of a .l takes the source's licence
 * (ADR-39) — hence BSD-2-Clause above, as for the rest of this repository.
 *
 * Two differences from flex, neither observable through the parser:
 *   - The whole input is read once and kept, so a returned pointer stays valid
 *     for the life of the run; flex would overwrite it on the next token.
 *     `config` copies every token with ns() anyway (parser.y Save_id).
 *   - Tokens are copied into fresh memory rather than pointing into a shared
 *     buffer, because flex NUL-terminates yytext and the parser relies on it
 *     (ns() calls strlen).
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "parser.h"

int kw_lookup(char *word);
int octal(char *str);
int hex(char *str);
int yylex(void);

#define tprintf                                                                                    \
    if (do_trace)                                                                                  \
    printf

struct kt {
    const char *kt_name;
    int kt_val;
} key_words[] = {
    {"builddir", BUILDDIR},
    {"init", INIT},
    {"machine", MACHINE},
    {"makeoptions", MAKEOPTIONS},
    {"makevariables", MAKEOPTIONS},
    {"objectdir", OBJECTDIR},
    {"options", OPTIONS},
    {"pseudo-device", PSEUDO_DEVICE},
    {"sourcedir", SOURCEDIR},
    {"trace", TRACE},
    {0, 0},
};

static const char *input;
static size_t input_len;
static size_t pos;

/* Read stdin whole; `config` freopen()s its sysname file onto stdin
 * (main.c:125) and never reads it again after the parse. */
static int slurp_stdin(void)
{
    size_t cap = 1 << 14, len = 0;
    char *buf = malloc(cap);

    if (buf == NULL)
        return -1;
    for (;;) {
        size_t n;
        if (len == cap) {
            char *grown = realloc(buf, cap *= 2);
            if (grown == NULL) {
                free(buf);
                return -1;
            }
            buf = grown;
        }
        n = fread(buf + len, 1, cap - len, stdin);
        len += n;
        if (n == 0)
            break;
    }
    input = buf;
    input_len = len;
    pos = 0;
    return 0;
}

/* For the token test: scan `text` instead of stdin. */
void config_lexer_init(const char *text, size_t len)
{
    input = text;
    input_len = len;
    pos = 0;
}

static int at_eof(void)
{
    return pos >= input_len;
}

static char peek(size_t ahead)
{
    return pos + ahead < input_len ? input[pos + ahead] : '\0';
}

/* A NUL-terminated copy of [start, end), which is what flex's yytext gives
 * the actions and what ns()/strlen expect. */
static char *copy_token(size_t start, size_t end)
{
    size_t n = end - start;
    char *s = malloc(n + 1);

    if (s == NULL) {
        fprintf(stderr, "config: out of memory\n");
        exit(1);
    }
    memcpy(s, input + start, n);
    s[n] = '\0';
    return s;
}

static int is_ident_start(int c)
{
    return isalpha(c) || c == '_';
}

/* lexer.l: WORD | WORD1 — one class here, [A-Za-z_][-A-Za-z_0-9]*. The two
 * rules are written differently upstream, but lex takes the longest match, so
 * their union is exactly this: `a-b` from WORD, `a1` from WORD1, `a1-b2` from
 * WORD1. A digit cannot start one, and `-` cannot. */
static int is_ident_body(int c)
{
    return isalpha(c) || isdigit(c) || c == '_' || c == '-';
}

int yylex(void)
{
    if (input == NULL && slurp_stdin() != 0)
        return 0;

    for (;;) {
        int c;
        size_t start = pos;

        if (at_eof())
            return 0;
        c = input[pos];

        /* lexer.l: {WORD} | {WORD1} */
        if (is_ident_start(c)) {
            char *word;
            int i;

            pos++;
            while (!at_eof() && is_ident_body(input[pos]))
                pos++;
            word = copy_token(start, pos);
            if ((i = kw_lookup(word)) == -1) {
                yylval.str = word;
                tprintf("id(%s) ", word);
                return ID;
            }
            tprintf("(%s) ", word);
            free(word);
            return i;
        }

        /* lexer.l: \"[^"]+\" — a quoted id; `[^"]+` means at least one
         * character and no quote inside, so an unterminated quote falls
         * through to the single-character rule below, as it does in flex. */
        if (c == '"') {
            size_t end = pos + 1;
            while (end < input_len && input[end] != '"')
                end++;
            if (end < input_len && end > pos + 1) {
                yylval.str = copy_token(pos + 1, end);
                tprintf("id(%s) ", yylval.str);
                pos = end + 1;
                return ID;
            }
        }

        /* lexer.l: 0x[0-9a-fA-F]+ — tried before the octal rule because
         * lex takes the longest match: `0x1f` is longer than `0`. */
        if (c == '0' && peek(1) == 'x' && isxdigit((unsigned char)peek(2))) {
            pos += 2;
            while (!at_eof() && isxdigit((unsigned char)input[pos]))
                pos++;
            yylval.val = hex(copy_token(start, pos));
            tprintf("#X:%x ", yylval.val);
            return NUMBER;
        }

        /* lexer.l: 0[0-7]* */
        if (c == '0') {
            pos++;
            while (!at_eof() && input[pos] >= '0' && input[pos] <= '7')
                pos++;
            yylval.val = octal(copy_token(start, pos));
            tprintf("#O:%o ", yylval.val);
            return NUMBER;
        }

        /* lexer.l: [1-9][0-9]* */
        if (c >= '1' && c <= '9') {
            pos++;
            while (!at_eof() && isdigit((unsigned char)input[pos]))
                pos++;
            yylval.val = atoi(copy_token(start, pos));
            tprintf("#D:%d ", yylval.val);
            return NUMBER;
        }

        /* lexer.l: "?" */
        if (c == '?') {
            pos++;
            yylval.val = -1;
            tprintf("? ");
            return NUMBER;
        }

        /* lexer.l: \n/[ \t] — a newline followed by a blank is a
         * continuation: the newline is consumed and nothing returned.
         * The blank is left for the white-space rule, exactly as flex's
         * trailing context leaves it. */
        if (c == '\n' && (peek(1) == ' ' || peek(1) == '\t')) {
            pos++;
            yyline++;
            tprintf("\n... ");
            continue;
        }

        /* lexer.l: \n */
        if (c == '\n') {
            pos++;
            yyline++;
            tprintf("\n");
            return SEMICOLON;
        }

        /* lexer.l: #.* — a comment runs to the newline, which stays. */
        if (c == '#') {
            while (!at_eof() && input[pos] != '\n')
                pos++;
            continue;
        }

        /* lexer.l: [ \t]* */
        if (c == ' ' || c == '\t') {
            while (!at_eof() && (input[pos] == ' ' || input[pos] == '\t'))
                pos++;
            continue;
        }

        /* lexer.l: ";" | "," | "=" */
        pos++;
        switch (c) {
        case ';':
            return SEMICOLON;
        case ',':
            return COMMA;
        case '=':
            return EQUALS;
        default:
            break;
        }

        /* lexer.l: . — any other single character, as itself. */
        return c;
    }
}

/*
 * kw_lookup
 *	Look up a string in the keyword table.  Returns a -1 if the
 *	string is not a keyword otherwise it returns the keyword number
 */

int kw_lookup(char *word)
{
    register struct kt *kp;

    for (kp = key_words; kp->kt_name != 0; kp++)
        if (eq(word, kp->kt_name))
            return kp->kt_val;
    return -1;
}

/*
 * Number conversion routines
 */

int octal(char *str)
{
    int num;

    (void)sscanf(str, "%o", &num);
    return num;
}

int hex(char *str)
{
    int num;

    (void)sscanf(str + 2, "%x", &num);
    return num;
}
