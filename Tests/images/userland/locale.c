/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The LC_CTYPE installed at /usr/share/locale/C.UTF-8/LC_CTYPE (ADR-193),
 * loaded by Libc's own rune locale code: wide-character classification,
 * simple case mapping, widths and UTF-8 conversion from the generated
 * Unicode tables. The C locale stays ASCII.
 */

#include <langinfo.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#include "check.h"

int main(void)
{
    wchar_t w[16];
    mbstate_t st;
    size_t n;
    char text[32];

    setvbuf(stdout, NULL, _IOLBF, 0);

    /* The C locale: ASCII only, no non-ASCII characters are printable. */
    setlocale(LC_CTYPE, "C");
    CHECK(iswalpha('A'));
    CHECK(towupper('a') == 'A');
    CHECK(wcwidth('A') == 1);
    CHECK(wcwidth('\t') == -1);
    CHECK(!iswalpha(0x00E9));
    CHECK(wcwidth(0x4E2D) == -1);

    /* C.UTF-8 through the environment and an empty locale name. */
    setenv("LC_CTYPE", "C.UTF-8", 1);
    CHECK(setlocale(LC_CTYPE, "") != NULL);
    CHECK(strcmp(nl_langinfo(CODESET), "UTF-8") == 0);

    /* Latin-1: é and ñ are letters with case and width 1. */
    CHECK(iswalpha(0x00E9));
    CHECK(iswlower(0x00E9));
    CHECK(towupper(0x00E9) == 0x00C9);
    CHECK(towlower(0x00C9) == 0x00E9);
    CHECK(wcwidth(0x00E9) == 1);
    CHECK(iswalpha(0x00F1));
    CHECK(towupper(0x00F1) == 0x00D1);
    CHECK(iswalpha(0x00D1));
    CHECK(towlower(0x00D1) == 0x00F1);
    CHECK(iswpunct(0x00A1));
    CHECK(wcwidth(0x00A0) == 1);

    /* Hindi: Devanagari letters are alpha, width 1, and decode from UTF-8. */
    CHECK(iswalpha(0x0939));
    CHECK(!iswpunct(0x0939));
    CHECK(wcwidth(0x0939) == 1);
    memset(&st, 0, sizeof st);
    n = mbrtowc(&w[0], "\xe0\xa4\xb9", 3, &st);
    CHECK(n == 3);
    CHECK(w[0] == 0x0939);
    n = mbstowcs(w, "\xe0\xa4\xb9\xe0\xa4\xbf\xe0\xa4\xa8\xe0\xa5\x8d\xe0\xa4\xa6\xe0\xa5\x80", 8);
    CHECK(n == 6);
    CHECK(w[0] == 0x0939 && w[1] == 0x093F && w[2] == 0x0928);
    CHECK(w[3] == 0x094D && w[4] == 0x0926 && w[5] == 0x0940);
    CHECK(wcswidth(w, n) == 5);

    /* Chinese: Han ideographs are alpha and width 2. */
    CHECK(iswalpha(0x4E2D));
    CHECK(wcwidth(0x4E2D) == 2);
    CHECK(wcwidth(0x6587) == 2);
    n = mbstowcs(w, "\xe4\xb8\xad\xe6\x96\x87", 4);
    CHECK(n == 2);
    CHECK(w[0] == 0x4E2D && w[1] == 0x6587);
    CHECK(wcswidth(w, n) == 4);
    CHECK(iswspace(0x3000));
    CHECK(wcwidth(0x3000) == 2);

    /* Combining marks: width 0 and still printable. */
    CHECK(wcwidth(0x0301) == 0);
    CHECK(iswprint(0x0301));
    n = mbstowcs(w, "e\xcc\x81", 4);
    CHECK(n == 2);
    CHECK(w[0] == 'e' && w[1] == 0x0301);
    CHECK(wcswidth(w, n) == 1);

    /* Emoji: astral plane, width 2, decoded through UTF-8. */
    memset(&st, 0, sizeof st);
    n = mbrtowc(&w[0], "\xf0\x9f\x9a\x80", 4, &st);
    CHECK(n == 4);
    CHECK(w[0] == 0x1F680);
    CHECK(wcwidth(0x1F680) == 2);
    CHECK(iswprint(0x1F680));
    CHECK(!iswalpha(0x1F680));
    CHECK(iswpunct(0x1F680));
    CHECK(towupper(0x1F680) == 0x1F680);

    /* en_US.UTF-8 maps to the same tables; switching back to C drops them. */
    CHECK(setlocale(LC_CTYPE, "en_US.UTF-8") != NULL);
    CHECK(wcwidth(0x4E2D) == 2);
    CHECK(towupper(0x00E9) == 0x00C9);
    CHECK(setlocale(LC_CTYPE, "C") != NULL);
    CHECK(wcwidth(0x4E2D) == -1);
    CHECK(!iswalpha(0x00E9));

    /* All six categories of en_US.UTF-8 load, or setlocale would refuse it. */
    CHECK(setlocale(LC_ALL, "en_US.UTF-8") != NULL);
    CHECK(strcmp(setlocale(LC_ALL, NULL), "en_US.UTF-8") == 0);
    CHECK(strcmp(nl_langinfo(CODESET), "UTF-8") == 0);
    CHECK(strcmp(nl_langinfo(YESEXPR), "^[yY].*") == 0);
    CHECK(strcmp(nl_langinfo(MON_12), "December") == 0);
    CHECK(strcmp(nl_langinfo(ABDAY_7), "Sat") == 0);
    CHECK(strcmp(nl_langinfo(T_FMT_AMPM), "%I:%M:%S %p") == 0);
    CHECK(strcmp(localeconv()->thousands_sep, ",") == 0);
    CHECK(strcmp(localeconv()->int_curr_symbol, "USD ") == 0);
    CHECK(localeconv()->frac_digits == 2 && localeconv()->int_n_sign_posn == 1);
    snprintf(text, sizeof text, "%'d", 1234567);
    CHECK(strcmp(text, "1,234,567") == 0);
    CHECK(strcoll("a", "b") < 0 && strcoll("Z", "a") < 0 && strcoll("ab", "ab") == 0);
    CHECK(strcoll("z", "\xc3\xa9") < 0 && strcoll("\xc3\xa9", "\xe4\xb8\xad") < 0);
    CHECK(strcoll("\xe4\xb8\xad", "\xf0\x9f\x9a\x80") < 0);
    CHECK(setlocale(LC_ALL, "C") != NULL);

    /* A locale with no file at /usr/share/locale fails to load. */
    CHECK(setlocale(LC_CTYPE, "xx_XX.UTF-8") == NULL);

    return finish("locale");
}
