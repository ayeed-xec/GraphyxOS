/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Token-level test for the hand-written scanner that replaces lexer.l. Each
 * case below pins one lexer.l rule to the token it must produce, so a change
 * to lexer.c that drifts from the .l fails here by name.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "parser.h"

extern int yylex(void);
extern int yyline;
extern int do_trace;
void config_lexer_init(const char *text, size_t len);

/* The scanner's outputs, normally defined by yacc's parser.c and externs.c. */
YYSTYPE yylval;
int yyline;
int do_trace;

static int failed;

static void expect(const char *text, const int *want, int nwant)
{
    int i;

    config_lexer_init(text, strlen(text));
    for (i = 0; i < nwant; i++) {
        int got = yylex();
        if (got != want[i]) {
            fprintf(stderr, "FAIL %s: token %d is %d, want %d\n", text, i, got, want[i]);
            failed = 1;
            return;
        }
    }
    if (yylex() != 0) {
        fprintf(stderr, "FAIL %s: tokens outlast the input\n", text);
        failed = 1;
    }
}

int main(void)
{
    /* lexer.l: {WORD} — an id, and one holding a dash. */
    {
        const int want[] = {ID, ID, ID};
        expect("foo a-b _x", want, 3);
    }

    /* lexer.l: {WORD1} — a digit inside an id; a leading digit is a number. */
    {
        const int want[] = {ID, NUMBER, ID};
        expect("a1 1a", want, 3);
    }

    /* lexer.l: keywords, including the two spellings of makeoptions. */
    {
        const int want[] = {MACHINE, MAKEOPTIONS, MAKEOPTIONS, OPTIONS};
        expect("machine makeoptions makevariables options", want, 4);
    }

    /* lexer.l: \"[^"]+\" — quoted id, inner text only; an empty quote is
     * not a quoted id and falls through to the single-character rule. */
    {
        const int want[] = {ID, '"', '"'};
        expect("\"a b\" \"\"", want, 3);
    }

    /* lexer.l: 0[0-7]* octal, 0x.. hex, [1-9][0-9]* decimal, "?" -1. */
    {
        const int want[] = {NUMBER, NUMBER, NUMBER, NUMBER};
        expect("017 0x1f 42 ?", want, 4);
    }

    /* The longest match: 0x1f is hex, not 0 then x1f; 08 is octal 0 then
     * decimal 8, because 8 is not an octal digit. */
    {
        const int want[] = {NUMBER, NUMBER, NUMBER};
        expect("0x1f 08", want, 3);
    }

    /* lexer.l: \n/[ \t] — a newline before a blank continues the line and
     * returns nothing; a bare newline is a semicolon. */
    {
        const int want[] = {ID, ID, SEMICOLON};
        expect("a\n b\n", want, 3);
    }

    /* lexer.l: #.* — a comment is dropped, its newline is the semicolon. */
    {
        const int want[] = {ID, SEMICOLON, ID};
        expect("a # note ; ,\nb", want, 3);
    }

    /* lexer.l: ";" "," "=" and the "." fallback. */
    {
        const int want[] = {ID, EQUALS, NUMBER, COMMA, ID, SEMICOLON};
        expect("a = 1 , b ;", want, 6);
    }
    {
        const int want[] = {'@', '(', ')'};
        expect("@()", want, 3);
    }

    if (failed) {
        fprintf(stderr, "scanner tokens: FAILED\n");
        return 1;
    }
    printf("scanner tokens: 9 cases passed\n");
    return 0;
}
