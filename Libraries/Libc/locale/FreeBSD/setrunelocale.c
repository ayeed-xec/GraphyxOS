/*-
 * Copyright (c) 1993
 *	The Regents of the University of California.  All rights reserved.
 *
 * This code is derived from software contributed to Berkeley by
 * Paul Borman at Krystal Technologies.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 4. Neither the name of the University nor the names of its contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE REGENTS AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#include <sys/cdefs.h>
__FBSDID("$FreeBSD: src/lib/libc/locale/setrunelocale.c,v 1.51 2008/01/23 03:05:35 ache Exp $");

#include "xlocale_private.h"

#include "ldpart.h"
#include "mblocal.h"
#include "setlocale.h"
#include <errno.h>
#include <limits.h>
#include <runetype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>

extern struct xlocale_ctype *_Read_RuneMagi(FILE *);

/*
 * C.UTF-8: UTF-8 conversions (_UTF8_init) over the C locale's ASCII ctype
 * tables, with no locale file to install. Console line editing (libedit) turns
 * on wide characters when nl_langinfo(CODESET) is "UTF-8", which it is for any
 * LC_CTYPE whose name carries ".UTF-8".
 */
static void _builtin_destruct_ctype(void *v)
{
    struct xlocale_ctype *data = v;

    if (&_DefaultRuneLocale != data->_CurrentRuneLocale)
        free(data->_CurrentRuneLocale);
    free(data);
}

static struct xlocale_ctype *_builtin_utf8_rune_locale(const char *encoding)
{
    struct xlocale_ctype *xrl;
    _RuneLocale *rl;

    xrl = malloc(sizeof(*xrl));
    if (xrl == NULL)
        return (NULL);
    rl = malloc(sizeof(*rl));
    if (rl == NULL) {
        free(xrl);
        return (NULL);
    }
    *xrl = _DefaultRuneXLocale;
    *rl = _DefaultRuneLocale;
    (void)strlcpy(rl->__encoding, "UTF-8", sizeof(rl->__encoding));
    xrl->_CurrentRuneLocale = rl;
    xrl->header.header.retain_count = 1;
    xrl->header.header.destructor = _builtin_destruct_ctype;
    (void)strlcpy(xrl->header.locale, encoding, sizeof(xrl->header.locale));
    if (_UTF8_init(xrl) != 0) {
        free(rl);
        free(xrl);
        return (NULL);
    }
    return (xrl);
}

#ifdef UNIFDEF_LEGACY_RUNE_APIS
/* depreciated interfaces */
rune_t sgetrune(const char *, size_t, char const **);
int sputrune(rune_t, char *, size_t, char **);
#endif /* UNIFDEF_LEGACY_RUNE_APIS */

__private_extern__ int __setrunelocale(const char *encoding, locale_t loc)
{
    FILE *fp;
    char name[PATH_MAX];
    struct xlocale_ctype *xrl;
    _RuneLocale *rl;
    int saverr, ret;
    static struct xlocale_ctype *CachedRuneLocale;
    extern int __mb_cur_max;
    extern int __mb_sb_limit;
    static os_unfair_lock cache_lock = OS_UNFAIR_LOCK_INIT;

    /*
     * The "C" and "POSIX" locale are always here.
     */
    if (strcmp(encoding, "C") == 0 || strcmp(encoding, "POSIX") == 0) {
        xlocale_release(loc->components[XLC_CTYPE]);
        loc->components[XLC_CTYPE] = (void *)&_DefaultRuneXLocale;
        /* no need to retain _DefaultRuneXLocale */
        if (loc == &__global_locale) {
            _CurrentRuneLocale = XLOCALE_CTYPE(loc)->_CurrentRuneLocale;
            __mb_cur_max = XLOCALE_CTYPE(loc)->__mb_cur_max;
            __mb_sb_limit = XLOCALE_CTYPE(loc)->__mb_sb_limit;
        }
        return (0);
    }

    /*
     * The built-in UTF-8 locales need no file under _PATH_LOCALE.
     */
    if (strcmp(encoding, "C.UTF-8") == 0 || strcmp(encoding, "UTF-8") == 0 ||
        strcmp(encoding, "en_US.UTF-8") == 0) {
        if ((xrl = _builtin_utf8_rune_locale(encoding)) == NULL)
            return (ENOMEM);
        xlocale_release(loc->components[XLC_CTYPE]);
        loc->components[XLC_CTYPE] = (void *)xrl;
        if (loc == &__global_locale) {
            _CurrentRuneLocale = XLOCALE_CTYPE(loc)->_CurrentRuneLocale;
            __mb_cur_max = XLOCALE_CTYPE(loc)->__mb_cur_max;
            __mb_sb_limit = XLOCALE_CTYPE(loc)->__mb_sb_limit;
        }
        return (0);
    }

    /*
     * If the locale name is the same as our cache, use the cache.
     */
    os_unfair_lock_lock(&cache_lock);
    if (CachedRuneLocale != NULL && strcmp(encoding, CachedRuneLocale->header.locale) == 0) {
        xlocale_release(loc->components[XLC_CTYPE]);
        loc->components[XLC_CTYPE] = (void *)CachedRuneLocale;
        xlocale_retain(CachedRuneLocale);
        if (loc == &__global_locale) {
            _CurrentRuneLocale = XLOCALE_CTYPE(loc)->_CurrentRuneLocale;
            __mb_cur_max = XLOCALE_CTYPE(loc)->__mb_cur_max;
            __mb_sb_limit = XLOCALE_CTYPE(loc)->__mb_sb_limit;
        }
        os_unfair_lock_unlock(&cache_lock);
        return (0);
    }
    os_unfair_lock_unlock(&cache_lock);

    /*
     * Slurp the locale file into the cache.
     */

    /* Range checking not needed, encoding length already checked before */
    (void)strcpy(name, encoding);
    (void)strcat(name, "/LC_CTYPE");

    if ((fp = fdopen(__open_path_locale(name), "r")) == NULL)
        return (errno == 0 ? ENOENT : errno);

    if ((xrl = _Read_RuneMagi(fp)) == NULL) {
        saverr = (errno == 0 ? EFTYPE : errno);
        (void)fclose(fp);
        return (saverr);
    }
    (void)fclose(fp);

    xrl->__mbrtowc = NULL;
    xrl->__mbsinit = NULL;
    xrl->__mbsnrtowcs = __mbsnrtowcs_std;
    xrl->__wcrtomb = NULL;
    xrl->__wcsnrtombs = __wcsnrtombs_std;

    rl = xrl->_CurrentRuneLocale;

#ifdef UNIFDEF_LEGACY_RUNE_APIS
    /* provide backwards compatibility (depreciated interface) */
    rl->__sputrune = sputrune;
    rl->__sgetrune = sgetrune;
#else  /* UNIFDEF_LEGACY_RUNE_APIS */
    rl->__sputrune = NULL;
    rl->__sgetrune = NULL;
#endif /* UNIFDEF_LEGACY_RUNE_APIS */

    /*
     * NONE:US-ASCII is localedef(1)'s way, ASCII is legacy.  We previously
     * had just EUC, but with newer localedata we'll more specifically have
     * eucJP, eucKR, eucCN, or possibly eucTW.
     */
    if (strcmp(rl->__encoding, "NONE:US-ASCII") == 0 || strcmp(rl->__encoding, "ASCII") == 0)
        ret = _ascii_init(xrl);
    else if (strncmp(rl->__encoding, "NONE", 4) == 0)
        ret = _none_init(xrl);
    else if (strcmp(rl->__encoding, "UTF-8") == 0)
        ret = _UTF8_init(xrl);
    else if (strcmp(rl->__encoding, "EUC-CN") == 0)
        ret = _EUC_CN_init(xrl);
    else if (strcmp(rl->__encoding, "EUC-JP") == 0)
        ret = _EUC_JP_init(xrl);
    else if (strcmp(rl->__encoding, "EUC-KR") == 0)
        ret = _EUC_KR_init(xrl);
    else if (strcmp(rl->__encoding, "EUC-TW") == 0)
        ret = _EUC_TW_init(xrl);
    else if (strcmp(rl->__encoding, "EUC") == 0)
        ret = _EUC_init(xrl);
    else if (strcmp(rl->__encoding, "GB18030") == 0)
        ret = _GB18030_init(xrl);
    else if (strcmp(rl->__encoding, "GB2312") == 0)
        ret = _GB2312_init(xrl);
    else if (strcmp(rl->__encoding, "GBK") == 0)
        ret = _GBK_init(xrl);
    else if (strcmp(rl->__encoding, "BIG5") == 0)
        ret = _BIG5_init(xrl);
    else if (strcmp(rl->__encoding, "MSKanji") == 0)
        ret = _MSKanji_init(xrl);
    else if (strcmp(rl->__encoding, "UTF2") == 0)
        ret = _UTF2_init(xrl);
    else
        ret = EFTYPE;

    if (ret == 0) {
        (void)strcpy(xrl->header.locale, encoding);
        xlocale_release(loc->components[XLC_CTYPE]);
        loc->components[XLC_CTYPE] = (void *)xrl;
        if (loc == &__global_locale) {
            _CurrentRuneLocale = XLOCALE_CTYPE(loc)->_CurrentRuneLocale;
            __mb_cur_max = XLOCALE_CTYPE(loc)->__mb_cur_max;
            __mb_sb_limit = XLOCALE_CTYPE(loc)->__mb_sb_limit;
        }
        os_unfair_lock_lock(&cache_lock);
        xlocale_release(CachedRuneLocale);
        CachedRuneLocale = xrl;
        xlocale_retain(CachedRuneLocale);
        os_unfair_lock_unlock(&cache_lock);
    }
    else
        xlocale_release(xrl);

    return (ret);
}

#ifdef UNIFDEF_LEGACY_RUNE_APIS
int setrunelocale(const char *encoding)
{
    int ret;

    XL_LOCK(&__global_locale);
    ret = __setrunelocale(encoding, &__global_locale);
    XL_UNLOCK(&__global_locale);
    return ret;
}
#endif /* UNIFDEF_LEGACY_RUNE_APIS */

__private_extern__ int __wrap_setrunelocale(const char *locale, locale_t loc)
{
    int ret = __setrunelocale(locale, loc);

    if (ret != 0) {
        errno = ret;
        return (_LDP_ERROR);
    }
    return (_LDP_LOADED);
}
