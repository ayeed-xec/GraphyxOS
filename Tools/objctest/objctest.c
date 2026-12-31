/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * objctest: compiles Apple's own tests of the Objective-C runtime for GRAPHYX (ADR-271).
 *
 *   objctest --arch x86_64|arm64 --tests <Libraries/objc4/test> --sdk <SDK> --known <file>
 *            --include <directory> --out <new directory> [--jobs <n>] [test...]
 *
 * A test is a source file whose comments say how to build it and what it has to write: TEST_CONFIG,
 * TEST_BUILD, TEST_RUN_OUTPUT and so on. Apple's driver is test.pl, which needs Xcode and Perl.
 * This program is its building half, by the same rules, with the compiler of our build and the SDK
 * that `forge sdk` makes. <out>/root is what goes on the volume. There Tests/images/objc-suite runs
 * the tests and judges them. It reads:
 *
 *   /objc4/list
 *       A line for each test and configuration, with tabs between the fields:
 *         run <test> <configuration> <environment>
 *         built <test> <configuration>, for a test that ends with its building
 *         fail <test> <configuration> <reason>
 *         skip <test> <configuration> <reason>
 *   /objc4/known
 *       The tests that cannot pass yet, or would run for too long: <test> <fails or not-run>
 *       <reason>.
 *   /objc4/<configuration>/<test>.build/
 *       <test>.exe with the libraries it brings, and what is expected when the test says so:
 *       expected-output and output-filter for its own words, expected-build and
 *       build-output for the compiler's.
 */

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

/* Where the tests are on the volume. */
#define BASE "/objc4"

static const struct language {
    const char *name;
    const char *directory;
    const char *compiler;
} languages[] = {
    {"c", "c", "COMPILE_C"},
    {"objective-c", "objc", "COMPILE_M"},
    {"c++", "c++", "COMPILE_CXX"},
    {"objective-c++", "objc++", "COMPILE_MM"},
};

struct configuration {
    const char *memory; /* mrc or arc */
    const struct language *language;
    char name[16];
};

struct test {
    char *name;
    const char *extension; /* in name, after its end */
    char *text;
};

static const char *arch, *known_list;
static char *tests_directory, *include, *out;
static const char *sdk;

/* --- strings ---------------------------------------------------------------------------------- */

static void die(const char *format, ...) __attribute__((noreturn, format(printf, 1, 2)));

static void die(const char *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    fputs("objctest: error: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(2);
}

static char *print(const char *format, ...) __attribute__((format(printf, 1, 2)));

static char *print(const char *format, ...)
{
    va_list arguments;
    char *text;

    va_start(arguments, format);
    if (vasprintf(&text, format, arguments) < 0)
        die("out of memory");
    va_end(arguments);
    return text;
}

static char *copy(const char *from, size_t length)
{
    char *text = strndup(from, length);

    if (!text)
        die("out of memory");
    return text;
}

struct buffer {
    char *text;
    size_t length;
    FILE *file;
};

static void open_buffer(struct buffer *b)
{
    b->file = open_memstream(&b->text, &b->length);
    if (!b->file)
        die("out of memory");
}

static char *close_buffer(struct buffer *b)
{
    if (fclose(b->file) != 0)
        die("out of memory");
    return b->text;
}

/* text with each `from` replaced by `to` */
static char *replace(const char *text, const char *from, const char *to)
{
    struct buffer b;

    open_buffer(&b);
    for (const char *at; (at = strstr(text, from)) != NULL; text = at + strlen(from)) {
        fwrite(text, 1, (size_t)(at - text), b.file);
        fputs(to, b.file);
    }
    fputs(text, b.file);
    return close_buffer(&b);
}

/* --- files ------------------------------------------------------------------------------------ */

static char *read_file(const char *path)
{
    struct buffer b;
    char part[4096];
    size_t count;
    FILE *file = fopen(path, "r");

    if (!file)
        die("%s: %s", path, strerror(errno));
    open_buffer(&b);
    while ((count = fread(part, 1, sizeof(part), file)) > 0)
        fwrite(part, 1, count, b.file);
    if (ferror(file))
        die("%s: %s", path, strerror(errno));
    fclose(file);
    return close_buffer(&b);
}

static void write_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wx");

    if (!file || fputs(text, file) < 0 || fclose(file) != 0)
        die("%s: %s", path, strerror(errno));
}

static void make_directories(const char *path)
{
    char *part = copy(path, strlen(path));

    for (char *at = part + 1;; at++) {
        char end = *at;

        if (end != '/' && end != '\0')
            continue;
        *at = '\0';
        if (mkdir(part, 0755) != 0 && errno != EEXIST)
            die("%s: %s", part, strerror(errno));
        if (end == '\0')
            break;
        *at = end;
    }
    free(part);
}

/* --- what a test says about itself ------------------------------------------------------------ */

static bool in_word(char c)
{
    return isalnum((unsigned char)c) || c == '_';
}

/* What follows the first whole word `flag` on its line, or NULL. */
static char *line_after(const char *text, const char *flag)
{
    size_t length = strlen(flag);

    for (const char *at = text; (at = strstr(at, flag)) != NULL; at += length) {
        if ((at == text || !in_word(at[-1])) && !in_word(at[length]))
            return copy(at + length, strcspn(at + length, "\n"));
    }
    return NULL;
}

/* The lines between `flag` and one that begins with END, or NULL. */
static char *block(const struct test *test, const char *flag)
{
    char *line = print("%s\n", flag);
    const char *start = strstr(test->text, line);

    if (start) {
        start += strlen(line);
        for (const char *at = start; (at = strstr(at, "\nEND")) != NULL; at++) {
            if (at[4 + strspn(at + 4, " */")] == '\n') {
                free(line);
                return copy(start, (size_t)(at + 1 - start));
            }
        }
        die("%s has %s without END", test->name, flag);
    }
    free(line);
    return NULL;
}

/* Expected output as one pattern. A line that says OR is between two alternatives. */
static char *alternatives(const struct test *test, const char *flag)
{
    char *text = block(test, flag), *joined, *pattern;

    if (!text)
        return NULL;
    joined = replace(text, "\nOR\n", "\n|");
    pattern = print("^(%s)$", joined);
    free(text);
    free(joined);
    return pattern;
}

/* A file that is part of another test has no line that begins with TEST_. */
static bool is_test(const char *text)
{
    for (const char *at = text; (at = strstr(at, "TEST_")) != NULL; at++) {
        const char *before = at;

        while (before > text && strchr("/* \t", before[-1]))
            before--;
        if (before == text || before[-1] == '\n')
            return true;
    }
    return false;
}

static const char *language_of(const char *extension)
{
    static const char *const known[][2] = {
        {"c", "c"},     {"m", "objective-c"}, {"mm", "objective-c++"},
        {"cc", "c++"},  {"cp", "c++"},        {"cpp", "c++"},
        {"cxx", "c++"}, {"c++", "c++"},       {"swift", "swift"},
    };

    for (size_t i = 0; i < COUNT(known); i++) {
        if (strcmp(known[i][0], extension) == 0)
            return known[i][1];
    }
    return NULL;
}

/* One value of a condition against the value of the configuration. */
static bool same_value(const char *key, const char *value, const char *have)
{
    if (strcmp(value, "objc") == 0)
        value = "objective-c";
    else if (strcmp(value, "objc++") == 0)
        value = "objective-c++";
    if (key[0] == 'C') /* CC=clang allows /usr/bin/clang */
        return strstr(have, value) != NULL;
    return strcmp(value, have) == 0;
}

/* The reason why the configuration does not have the test when `key` is one of `values`. */
static char *refused(const char *key, const char *values, const struct configuration *c)
{
    const struct {
        const char *key, *value;
    } all[] = {
        {"ARCH", arch},   {"MEM", c->memory}, {"LANGUAGE", c->language->name},
        {"OS", "macosx"}, {"CC", "clang"},    {"CXX", "clang++"},
    };
    const char *have = NULL;
    char *words, *rest, *value;
    bool any = false, wanted = false, unwanted = false;

    for (size_t i = 0; i < COUNT(all); i++) {
        if (strcmp(all[i].key, key) == 0)
            have = all[i].value;
    }
    if (!have)
        return NULL;
    words = rest = copy(values, strlen(values));
    while ((value = strsep(&rest, ",")) != NULL) {
        if (value[0] == '!') {
            unwanted |= same_value(key, value + 1, have);
        }
        else if (value[0] != '\0') {
            any = true;
            wanted |= same_value(key, value, have);
        }
    }
    free(words);
    if (!unwanted && (wanted || !any))
        return NULL;
    return print("%s is %s, the test is for %s", key, have, values);
}

/* Why the configuration does not have the test, or NULL. *run is false when building it is all. */
static char *skipped(const struct test *test, const struct configuration *c, bool *run)
{
    char *why = NULL, *line, *rest, *word;
    bool memory = false, language = false;

    *run = true;
    if ((line = line_after(test->text, "TEST_DISABLED")) != NULL) {
        why = print("disabled by Apple:%s", line);
        free(line);
        return why;
    }
    line = rest = line_after(test->text, "TEST_CONFIG");
    while (!why && rest && (word = strsep(&rest, " \t\r")) != NULL) {
        char *values = strchr(word, '=');

        if (!values)
            continue;
        *values++ = '\0';
        memory |= strcmp(word, "MEM") == 0;
        language |= strcmp(word, "LANGUAGE") == 0;
        if (strcmp(word, "RUN") == 0)
            *run = strcmp(values, "0") != 0;
        else
            why = refused(word, values, c);
    }
    free(line);
    if (!why && !memory)
        why = refused("MEM", "arc", c);
    if (!why && !language)
        why = refused("LANGUAGE", language_of(test->extension), c);
    return why;
}

/* --- building --------------------------------------------------------------------------------- */

struct variable {
    const char *name;
    char *value;
};

/* Takes out the words that begin with `option`, or with it after a quote. */
static char *without(const char *command, const char *option)
{
    struct buffer b;
    size_t length = strlen(option);

    open_buffer(&b);
    while (*command) {
        const char *word = command + 1 + (command[0] == ' ' && command[1] == '\'');

        if (command[0] == ' ' && strncmp(word, option, length) == 0)
            command = word + strcspn(word, " ");
        else
            fputc(*command++, b.file);
    }
    return close_buffer(&b);
}

/*
 * The names that a TEST_BUILD block uses. The flags are those of test.pl, less debug information,
 * which it leaves out as well when the tests are to run on another machine.
 */
static size_t set_variables(struct variable *v, const struct configuration *c, char *device,
                            char *objects)
{
    size_t n = 0, compile = 0;
    char *no_memory;
    /*
     * LLVM 20 and later has four warnings that Apple's compiler does not give for these sources:
     * for a messenger cast to the type of a method, which is how one calls it, for the enumerations
     * of <objc/runtime.h> in C++, for plain pointers in the inline functions of its headers, and
     * for an object that is only set, without ARC.
     */
    char *flags = print(
        "-I%s -W -Wall -Wno-deprecated-volatile -Wno-undef-prefix -Wno-unknown-warning-option "
        "-Wno-objc-load-method -Wno-objc-weak-compat -Wno-arc-bridge-casts-disallowed-in-nonarc "
        "-Wno-missing-field-initializers -Wshorten-64-to-32 -Qunused-arguments "
        "-Wno-cast-function-type-mismatch -Wno-elaborated-enum-base "
        "-Wno-unsafe-buffer-usage -Wno-unused-but-set-variable "
        "-fno-caret-diagnostics -nostdlib -lSystem -Wl,-no_adhoc_codesign -Os "
        "--target=%s-graphyx-macosx "
        "-mmacosx-version-min=26.5 -fuse-ld=lld -isysroot %s -isystem %s",
        tests_directory, arch, sdk, include);
    /*
     * The compiler would take its own libc++ before that of the SDK, and takes C++20 to have
     * modules, where Apple's asks for -fmodules.
     */
    char *cxx = print(
        "%s -Xclang -fno-cxx-modules -nostdinc++ -isystem %s/usr/include/c++/v1 -lc++", flags, sdk);
    const char *objc = strcmp(c->memory, "arc") == 0 ? "-lobjc.A -fobjc-arc" : "-lobjc.A";

    v[n++] = (struct variable){"C{COMPILE_C}", print("clang %s -x c -std=gnu17", flags)};
    v[n++] = (struct variable){"C{COMPILE_M}",
                               print("clang %s %s -x objective-c -std=gnu17", flags, objc)};
    v[n++] = (struct variable){"C{COMPILE_CXX}", print("clang++ %s -x c++ -std=gnu++20", cxx)};
    v[n++] = (struct variable){"C{COMPILE_MM}",
                               print("clang++ %s %s -x objective-c++ -std=gnu++20", cxx, objc)};
    while (strncmp(v[compile].name + 2, c->language->compiler, strlen(c->language->compiler)) !=
               0 ||
           v[compile].name[2 + strlen(c->language->compiler)] != '}')
        compile++;
    v[n++] = (struct variable){"C{COMPILE}", v[compile].value};
    no_memory = without(v[compile].value, "-fobjc-arc");
    v[n++] = (struct variable){"C{COMPILE_NOMEM}", no_memory};
    v[n++] =
        (struct variable){"C{COMPILE_NOLINK}", without(without(v[compile].value, "-Wl,"), "-l")};
    v[n++] =
        (struct variable){"C{COMPILE_NOLINK_NOMEM}", without(without(no_memory, "-Wl,"), "-l")};
    v[n++] = (struct variable){"C{XCRUN}", print("env LANG=C")};
    v[n++] = (struct variable){"C{ARCH}", print("%s", arch)};
    v[n++] = (struct variable){"C{SDK_PATH}", print("%s", sdk)};
    v[n++] = (struct variable){"C{TESTLIB}", print("%s/usr/lib/libobjc.A.dylib", sdk)};
    v[n++] = (struct variable){"C{TESTINCLUDEDIR}", print("%s/usr/include", sdk)};
    v[n++] = (struct variable){"C{TESTLOCALINCLUDEDIR}", print("%s/usr/local/include", sdk)};
    /* This library is for programs that run on systems older than arm64 Macs. */
    v[n++] = (struct variable){"C{FORCE_LOAD_ARCLITE}", print("%s", "")};
    v[n++] = (struct variable){"T{DYLIBDIR}", device};
    v[n++] = (struct variable){"T{OBJDIR}", objects};
    v[n++] = (struct variable){"DIR", tests_directory};
    v[n++] = (struct variable){"VERBOSE", print("0")};
    return n;
}

/* test.pl reads a TEST_BUILD block as a string in double quotes: variables, and \x for x. */
static char *expand(const char *text, const struct variable *variables, size_t count)
{
    struct buffer b;

    open_buffer(&b);
    while (*text) {
        size_t i, length = 0;

        if (*text == '\\' && text[1]) {
            fputc(text[1], b.file);
            text += 2;
            continue;
        }
        if (*text != '$') {
            fputc(*text++, b.file);
            continue;
        }
        for (i = 0; i < count; i++) {
            length = strlen(variables[i].name);
            if (strncmp(text + 1, variables[i].name, length) == 0 &&
                (variables[i].name[length - 1] == '}' || !in_word(text[1 + length])))
                break;
        }
        if (i == count)
            die("unknown variable: %.40s", text);
        fputs(variables[i].value, b.file);
        text += 1 + length;
    }
    return close_buffer(&b);
}

/* What ld64.lld says of a program for an older system, and Apple's linker does not. */
static bool is_linker_noise(const char *line)
{
    return strncmp(line, "ld64.lld: warning: ", 19) == 0 &&
           strstr(line, "which is newer than target minimum of");
}

/* Runs the lines in turn until one fails. `words` gets what they wrote, `log` the lines as well. */
static bool run_commands(char *commands, const char *directory, FILE *words, FILE *log)
{
    char *line, *said = NULL;
    size_t room = 0;

    if (chdir(directory) != 0)
        die("%s: %s", directory, strerror(errno));
    while ((line = strsep(&commands, "\n")) != NULL) {
        FILE *pipe;
        char *command;

        if (line[strspn(line, " \t")] == '\0')
            continue;
        fprintf(log, "$ %s\n", line);
        command = print("%s 2>&1", line);
        pipe = popen(command, "r");
        if (!pipe)
            die("sh: %s", strerror(errno));
        while (getline(&said, &room, pipe) > 0) {
            fputs(said, log);
            if (!is_linker_noise(said))
                fputs(said, words);
        }
        free(command);
        if (pclose(pipe) != 0)
            return false;
    }
    return true;
}

/* Goes into a test that is meant to crash. write() is where it takes hold: libobjc puts its own
 * handlers in place while it starts, so ours are set again at the first word of the test. */
static const char crash_catcher[] =
    "#include <signal.h>\n"
    "#include <string.h>\n"
    "#include <unistd.h>\n"
    "static void caught(int number)\n"
    "{\n"
    "    const char *text = number == SIGILL    ? \"CRASHED: SIGILL\\n\"\n"
    "                       : number == SIGBUS  ? \"CRASHED: SIGBUS\\n\"\n"
    "                       : number == SIGSYS  ? \"CRASHED: SIGSYS\\n\"\n"
    "                       : number == SIGSEGV ? \"CRASHED: SIGSEGV\\n\"\n"
    "                       : number == SIGTRAP ? \"CRASHED: SIGTRAP\\n\"\n"
    "                                           : \"CRASHED: SIGABRT\\n\";\n"
    "    write(STDERR_FILENO, text, strlen(text));\n"
    "    _exit(1);\n"
    "}\n"
    "__attribute__((constructor)) static void catch_signals(void)\n"
    "{\n"
    "    static const int numbers[] = {SIGILL, SIGBUS, SIGSYS, SIGSEGV, SIGTRAP, SIGABRT};\n"
    "    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++)\n"
    "        signal(numbers[i], caught);\n"
    "}\n"
    "static ssize_t write_and_catch(int file, const void *bytes, size_t count)\n"
    "{\n"
    "    static int done;\n"
    "    if (!done)\n"
    "        catch_signals();\n"
    "    done = 1;\n"
    "    return write(file, bytes, count);\n"
    "}\n"
    "__attribute__((used, section(\"__DATA,__interpose\"))) static struct {\n"
    "    const void *replacement, *original;\n"
    "} interpose = {(const void *)write_and_catch, (const void *)write};\n";

/* The first line that names an error, for the report. The log has them all. */
static char *first_error(const char *words)
{
    const char *at = strstr(words, "error");

    if (!at)
        at = words;
    while (at > words && at[-1] != '\n')
        at--;
    return copy(at, strcspn(at, "\n"));
}

/* Builds one test in one configuration; returns its line for the list. */
static char *build(const struct test *test, const struct configuration *c)
{
    struct variable variables[24];
    struct buffer source, words, log, environment;
    bool run, well, crashes;
    size_t count;
    char *expected, *commands, *own, *flags, *said, *line, *pattern;
    char *device = print(BASE "/%s/%s.build", c->name, test->name);
    char *directory = print("%s/root%s", out, device);
    char *objects = print("%s/obj%s", out, device);
    char *why = skipped(test, c, &run);

    if (why)
        return print("skip\t%s\t%s\t%s\n", test->name, c->name, why);
    make_directories(directory);
    count = set_variables(variables, c, device, objects);

    crashes = line_after(test->text, "TEST_CRASHES") != NULL;
    open_buffer(&source);
    if (crashes)
        fprintf(source.file, "$C{COMPILE_C} -dynamiclib -o libcrashcatch.dylib %s/crashcatch.c\n",
                out);
    if ((own = block(test, "TEST_BUILD")) != NULL) {
        /* The scripts of the tests say /bin/sh, which is bash on macOS. */
        char *rest = own;

        while ((line = strsep(&rest, "\n")) != NULL)
            fprintf(source.file, "%s%s\n", strncmp(line, "$DIR/", 5) == 0 ? "bash " : "", line);
    }
    else {
        flags = line_after(test->text, "TEST_CFLAGS");
        fprintf(source.file, "$C{COMPILE} %s $DIR/%s.%s -o %s.exe\n", flags ? flags : "",
                test->name, test->extension, test->name);
    }
    commands = expand(close_buffer(&source), variables, count);

    open_buffer(&words);
    open_buffer(&log);
    well = run_commands(commands, directory, words.file, log.file);
    said = close_buffer(&words);
    write_file(print("%s/log/%s/%s.txt", out, c->name, test->name), close_buffer(&log));

    if ((expected = alternatives(test, "TEST_BUILD_OUTPUT")) != NULL) {
        write_file(print("%s/build-output", directory), said);
        write_file(print("%s/expected-build", directory), expected);
    }
    else if (!well || said[0] != '\0') {
        return print("fail\t%s\t%s\t%s: %s\n", test->name, c->name,
                     well ? "the compiler says" : "it does not build", first_error(said));
    }
    if (!run)
        return print("built\t%s\t%s\n", test->name, c->name);
    if ((pattern = alternatives(test, "TEST_RUN_OUTPUT")) != NULL)
        write_file(print("%s/expected-output", directory), pattern);
    if ((pattern = line_after(test->text, "TEST_RUN_OUTPUT_FILTER")) != NULL)
        write_file(print("%s/output-filter", directory), pattern + strspn(pattern, " \t"));

    open_buffer(&environment);
    line = line_after(test->text, "TEST_ENV");
    fprintf(environment.file, "LANG=C %s", line ? line : "");
    if (crashes)
        fprintf(environment.file,
                " OBJC_DEBUG_DONT_CRASH=YES DYLD_INSERT_LIBRARIES=%s/libcrashcatch.dylib", device);
    if (!line_after(test->text, "TEST_NO_MALLOC_SCRIBBLE"))
        fputs(" MallocScribble=1", environment.file);
    fprintf(environment.file, " DYLD_LIBRARY_PATH=%s LIBOBJC=/usr/lib/libobjc.A.dylib", device);
    return print("run\t%s\t%s\t%s\n", test->name, c->name, close_buffer(&environment));
}

/* --- the whole suite -------------------------------------------------------------------------- */

static int compare_tests(const void *a, const void *b)
{
    return strcmp(((const struct test *)a)->name, ((const struct test *)b)->name);
}

static size_t read_tests(struct test **all, char *const *wanted, int count)
{
    DIR *directory = opendir(tests_directory);
    struct dirent *entry;
    struct test *tests = NULL;
    size_t n = 0;

    if (!directory)
        die("%s: %s", tests_directory, strerror(errno));
    while ((entry = readdir(directory)) != NULL) {
        struct test test = {.name = copy(entry->d_name, strlen(entry->d_name))};
        char *dot = strchr(test.name, '.');
        bool take = count == 0;

        if (!dot || !language_of(dot + 1))
            continue;
        *dot = '\0';
        test.extension = dot + 1;
        for (int i = 0; i < count; i++)
            take |= strcmp(wanted[i], test.name) == 0;
        if (!take)
            continue;
        test.text = read_file(print("%s/%s", tests_directory, entry->d_name));
        if (!is_test(test.text))
            continue;
        tests = realloc(tests, (n + 1) * sizeof(*tests));
        if (!tests)
            die("out of memory");
        tests[n++] = test;
    }
    closedir(directory);
    qsort(tests, n, sizeof(*tests), compare_tests);
    for (size_t i = 1; i < n; i++) {
        if (strcmp(tests[i].name, tests[i - 1].name) == 0)
            die("two tests are named %s", tests[i].name);
    }
    if (n == 0)
        die("no test in %s", tests_directory);
    *all = tests;
    return n;
}

static bool is_one_of(const char *name, char *const *names, int count)
{
    for (int i = 0; i < count; i++) {
        if (strcmp(names[i], name) == 0)
            return true;
    }
    return false;
}

/*
 * The lines of the list of tests that cannot pass or that a run leaves out:
 * <test> <architecture or all> <fails or not-run> <reason>. When tests are asked for by name, only
 * the lines for these.
 */
static char *read_known(char *const *wanted, int count)
{
    struct buffer b;
    char *text = read_file(known_list), *line;

    open_buffer(&b);
    while ((line = strsep(&text, "\n")) != NULL) {
        char *name, *on, *kind;

        line += strspn(line, " \t");
        if (line[0] == '\0' || line[0] == '#')
            continue;
        name = strsep(&line, " \t");
        line = line ? line + strspn(line, " \t") : NULL;
        on = strsep(&line, " \t");
        line = line ? line + strspn(line, " \t") : NULL;
        kind = strsep(&line, " \t");
        line = line ? line + strspn(line, " \t") : NULL;
        if (!on || !kind || !line || line[0] == '\0' ||
            (strcmp(on, "all") != 0 && strcmp(on, "x86_64") != 0 && strcmp(on, "arm64") != 0) ||
            (strcmp(kind, "fails") != 0 && strcmp(kind, "not-run") != 0))
            die("%s: %s: not '<test> <all, x86_64 or arm64> <fails or not-run> <reason>'",
                known_list, name);
        if (count > 0 && !is_one_of(name, wanted, count))
            continue;
        if (strcmp(on, "all") == 0 || strcmp(on, arch) == 0)
            fprintf(b.file, "%s\t%s\t%s\n", name, kind, line);
    }
    return close_buffer(&b);
}

static size_t make_configurations(struct configuration *all)
{
    size_t n = 0;

    for (int memory = 0; memory < 2; memory++) {
        for (size_t i = 0; i < COUNT(languages); i++, n++) {
            all[n].memory = memory ? "arc" : "mrc";
            all[n].language = &languages[i];
            snprintf(all[n].name, sizeof(all[n].name), "%s-%s", all[n].memory,
                     languages[i].directory);
        }
    }
    return n;
}

static char *full_path(const char *path)
{
    char *full = realpath(path, NULL);

    if (!full)
        die("%s: %s", path, strerror(errno));
    if (full[strcspn(full, " \t\"'\\$")] != '\0')
        die("%s: a command line cannot name this path", full);
    return full;
}

int main(int argc, char **argv)
{
    static const char *const names[] = {"--arch",    "--tests", "--sdk", "--known",
                                        "--include", "--out",   "--jobs"};
    const char *values[COUNT(names)] = {[6] = "1"};
    struct configuration configurations[2 * COUNT(languages)];
    struct test *tests;
    size_t count, n = make_configurations(configurations), counts[4] = {0};
    long jobs;
    int first = 1, status, bad = 0;
    char *tools;
    FILE *list;

    while (first < argc && argv[first][0] == '-') {
        size_t i = 0;

        while (i < COUNT(names) && strcmp(names[i], argv[first]) != 0)
            i++;
        if (i == COUNT(names) || first + 1 == argc)
            die("%s: not an option, or without a value", argv[first]);
        values[i] = argv[first + 1];
        first += 2;
    }
    for (size_t i = 0; i < COUNT(names); i++) {
        if (!values[i])
            die("%s is missing", names[i]);
    }
    arch = values[0];
    if (strcmp(arch, "x86_64") != 0 && strcmp(arch, "arm64") != 0)
        die("%s is not x86_64 or arm64", arch);
    tests_directory = full_path(values[1]);
    /* A test looks for "objc" in the compiler's words, so the path has to stay as it was given. */
    sdk = values[2];
    if (sdk[0] != '/')
        die("%s: --sdk needs a full path", sdk);
    known_list = full_path(values[3]);
    include = full_path(values[4]);
    make_directories(values[5]);
    out = full_path(values[5]);
    jobs = strtol(values[6], NULL, 10);
    if (jobs < 1 || jobs > 256)
        die("--jobs %s", values[6]);

    count = read_tests(&tests, argv + first, argc - first);
    write_file(print("%s/crashcatch.c", out), crash_catcher);
    make_directories(print("%s/root" BASE, out));
    make_directories(print("%s/lines", out));
    for (size_t i = 0; i < n; i++)
        make_directories(print("%s/log/%s", out, configurations[i].name));
    /* One test looks at the library with nm. */
    tools = print("%s/tools", out);
    make_directories(tools);
    write_file(print("%s/nm", tools), "#!/bin/sh\nexec llvm-nm \"$@\"\n");
    if (chmod(print("%s/nm", tools), 0755) != 0 ||
        setenv("PATH", print("%s:%s", tools, getenv("PATH")), 1) != 0)
        die("%s: %s", tools, strerror(errno));

    /* Each process takes every jobs-th build and leaves the lines in files of their own. */
    fflush(NULL);
    for (long job = 0; job < jobs; job++) {
        pid_t child = fork();

        if (child < 0)
            die("fork: %s", strerror(errno));
        if (child > 0)
            continue;
        for (size_t i = (size_t)job; i < count * n; i += (size_t)jobs)
            write_file(print("%s/lines/%zu", out, i), build(&tests[i / n], &configurations[i % n]));
        exit(0);
    }
    while (wait(&status) > 0)
        bad |= status;
    if (bad)
        die("a build process ended early");

    list = fopen(print("%s/root" BASE "/list", out), "wx");
    if (!list)
        die("%s: %s", out, strerror(errno));
    for (size_t i = 0; i < count * n; i++) {
        char *line = read_file(print("%s/lines/%zu", out, i));

        counts[line[0] == 'r' ? 0 : line[0] == 'b' ? 1 : line[0] == 'f' ? 2 : 3]++;
        fputs(line, list);
        free(line);
    }
    if (fclose(list) != 0)
        die("%s: %s", out, strerror(errno));
    write_file(print("%s/root" BASE "/known", out), read_known(argv + first, argc - first));
    printf("objctest: %s: %zu tests; %zu programs to run, %zu only to build, %zu do not build\n",
           arch, count, counts[0], counts[1], counts[2]);
    return 0;
}
