/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* bootstrap, bootout, load and unload with property lists in a directory of the run's own. */

#include "check.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *base;

/* A path below the run's directory, in one of a few buffers. */
static const char *at(const char *name)
{
    static char paths[8][2048];
    static unsigned next;
    char *path = paths[next++ % 8];

    snprintf(path, sizeof(paths[0]), "%s/%s", base, name);
    return path;
}

static void make_directory(const char *name)
{
    char path[2048];

    snprintf(path, sizeof(path), "%s", at(name));
    for (char *p = path + strlen(base) + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(path, 0755);
            *p = '/';
        }
    }
    (void)mkdir(path, 0755);
}

static void make_file(const char *name, const char *text)
{
    int fd = open(at(name), O_WRONLY | O_CREAT | O_EXCL, 0644);

    CHECK(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text));
    close(fd);
}

static void test_refusal(void)
{
    struct stat st = {.st_uid = 501, .st_mode = S_IFREG | 0644};

    CHECK(file_refusal(&st, 501) == NULL);
    CHECK(file_refusal(&st, 0) != NULL && file_refusal(&st, 502) != NULL);
    st.st_uid = 0;
    CHECK(file_refusal(&st, 501) == NULL && file_refusal(&st, 0) == NULL);
    st.st_mode = S_IFREG | 0664;
    CHECK(file_refusal(&st, 0) != NULL && file_refusal(&st, 501) != NULL);
    st.st_mode = S_IFREG | 0646;
    CHECK(file_refusal(&st, 0) != NULL && file_refusal(&st, 501) != NULL);
}

static void test_reading(void)
{
    char *large = malloc(PLIST_FILE_MAX + 2);
    /* Only root reads as the user; a user reads as who they are, and enters nobody. */
    const char *as = fake.euid == 0 ? "enter 501;leave;" : "";
    char want[512];

    make_directory("d");
    make_file("d/b.plist", "Label b");
    make_file("d/a.plist", "Label a");
    make_file("d/.hidden.plist", "Label hidden");
    make_file("d/readme", "Label readme");
    make_file("d/c.plist.old", "Label old");
    fake.answer = answer_ok;
    /*
     * Sorted, and nothing but property lists. Root loads them for the user, so the directory
     * and each file are opened with the user's rights.
     */
    CHECK(run("bootout", "gui/501", at("d"), NULL) == 0);
    snprintf(want, sizeof(want), "%s%sop=bootout target=gui/501/a;%sop=bootout target=gui/501/b;",
             as, as, as);
    CHECK(asked(want));
    CHECK(run("bootstrap", "gui/501", at("d"), at("d/a.plist"), NULL) == 0);
    snprintf(want, sizeof(want),
             "%s%sop=bootstrap target=gui/501 plist;%sop=bootstrap target=gui/501 plist;"
             "%sop=bootstrap target=gui/501 plist;",
             as, as, as, as);
    CHECK(asked(want));
    CHECK(strcmp(fake.plist, "Label a") == 0);

    /* One bad file is told of, and does not stop the others. */
    CHECK(run("bootout", "gui/501", at("absent.plist"), at("d/a.plist"), NULL) == 1);
    snprintf(want, sizeof(want), "%s%sop=bootout target=gui/501/a;", as, as);
    CHECK(said("absent.plist: No such file") && asked(want));

    make_file("nolabel.plist", "nothing");
    CHECK(run("unload", at("nolabel.plist"), NULL) == 1 && said("valid Label") &&
          fake.requests == 0);
    make_file("slash.plist", "Label a/b");
    CHECK(run("unload", at("slash.plist"), NULL) == 1 && fake.requests == 0);

    make_directory("empty");
    CHECK(run("load", at("empty"), NULL) == 1 && said("found no property list"));
    make_directory("service.xpc");
    CHECK(run("load", at("service.xpc"), NULL) == 1 && said("not supported"));

    /* A FIFO without a writer would block an open for ever. */
    CHECK(mkfifo(at("fifo.plist"), 0644) == 0);
    CHECK(run("load", at("fifo.plist"), NULL) == 1 && said("neither a file nor a directory"));

    make_file("open.plist", "Label open");
    CHECK(chmod(at("open.plist"), 0666) == 0);
    CHECK(run("load", at("open.plist"), NULL) == 1 && said("written by its group or by others") &&
          fake.requests == 0);

    memset(large, 'x', PLIST_FILE_MAX + 1);
    large[PLIST_FILE_MAX + 1] = '\0';
    make_file("toolarge.plist", large);
    CHECK(run("load", at("toolarge.plist"), NULL) == 1 && said("larger than 1 MB") &&
          fake.requests == 0);
    large[PLIST_FILE_MAX] = '\0';
    make_file("large.plist", large);
    CHECK(run("load", at("large.plist"), NULL) == 0 && fake.requests == 1);
    free(large);

    make_file("d/\x1b[31m.plist", "Label red");
    CHECK(chmod(at("d/\x1b[31m.plist"), 0666) == 0);
    CHECK(run("load", at("d"), NULL) == 1 && said("\\x1b[31m.plist") && !said("\x1b"));
    CHECK(fake.requests == 2);
}

static void test_links(void)
{
    uid_t euid = fake.euid;

    make_file("target.plist", "Label target");
    CHECK(symlink("target.plist", at("link.plist")) == 0);
    if (geteuid() == 0) {
        CHECK(chown(at("target.plist"), 501, 20) == 0);
        fake.euid = 501;
    }
    /* A user follows links; the file at the end of it counts. */
    CHECK(run("load", at("link.plist"), NULL) == 0 && fake.requests == 1);
    fake.euid = 0;
    CHECK(run("load", at("link.plist"), NULL) == 1 && said("symbolic link") && fake.requests == 0);
    CHECK(run("load", at("target.plist"), NULL) == 1 && said("not owned by root") &&
          fake.requests == 0);
    /* Nor does root read a directory that others may write. */
    make_directory("shared");
    make_file("shared/a.plist", "Label a");
    CHECK(chmod(at("shared"), 0777) == 0);
    CHECK(run("load", at("shared"), NULL) == 1 && said("shared: ") && fake.requests == 0);
    fake.euid = euid;
}

static int64_t error_number;

/* The second request fails. */
static struct value *answer_second(int nth, const struct value *request)
{
    (void)request;
    return reply_error(nth == 1 ? error_number : 0);
}

static struct value *answer_first(int nth, const struct value *request)
{
    (void)request;
    return reply_error(nth == 0 ? error_number : 0);
}

static struct value *answer_disabled(int nth, const struct value *request)
{
    struct value *reply = answer_ok(nth, request);

    value_add_bool(reply, "disabled", true);
    return reply;
}

static void test_load(void)
{
    const char *own = fake.euid == 0 ? " target=system" : "";
    char overrides[64];
    char want[256];
    unsigned uid = (unsigned)fake.euid;

    snprintf(overrides, sizeof(overrides), "user/%u", uid);
    if (uid == 0) {
        snprintf(overrides, sizeof(overrides), "system");
    }
    make_directory("l");
    make_file("l/a.plist", "Label a");
    make_file("l/b.plist", "Label b");

    fake.answer = answer_ok;
    CHECK(run("load", at("l/a.plist"), NULL) == 0);
    snprintf(want, sizeof(want), "op=bootstrap%s plist;", own);
    CHECK(asked(want));
    CHECK(run("load", "-wF", at("l/a.plist"), NULL) == 0);
    snprintf(want, sizeof(want), "op=enable target=%s/a;op=bootstrap%s force=true plist;",
             overrides, own);
    CHECK(asked(want));
    CHECK(run("unload", "-w", at("l/a.plist"), NULL) == 0);
    snprintf(want, sizeof(want), "op=disable target=%s/a;op=remove%s label=a;", overrides, own);
    CHECK(asked(want));
    CHECK(run("load", "-S", "Aqua", at("l/a.plist"), NULL) == 0);
    snprintf(want, sizeof(want), "op=bootstrap target=gui/%u plist;", uid);
    CHECK(asked(want));
    CHECK(run("unload", "-SBackground", at("l/a.plist"), NULL) == 0);
    snprintf(want, sizeof(want), "op=bootout target=user/%u/a;", uid);
    CHECK(asked(want));

    /* What launchd says goes to the user. */
    fake.answer = answer_disabled;
    CHECK(run("load", at("l/a.plist"), NULL) == 119 && said("will not start"));
    CHECK(run("bootstrap", "system", at("l/a.plist"), NULL) == 119 && said("will not start"));
    CHECK(run("load", "-F", at("l"), NULL) == 119 && said("did not force it"));
    CHECK(run("load", at("l"), NULL) == 0 && said("a.plist: loaded, but disabled"));
    fake.answer = answer_unsaved;
    CHECK(run("load", "-w", at("l/a.plist"), NULL) == 1 && said("not saved") && fake.requests == 2);
    CHECK(run("unload", "-w", at("l/a.plist"), NULL) == 1 && said("not saved") &&
          fake.requests == 2);
    fake.answer = answer_first;
    error_number = EPERM;
    CHECK(run("load", "-w", at("l/a.plist"), NULL) == EPERM && fake.requests == 1);
    fake.answer = answer_second;
    error_number = 134;
    CHECK(run("load", at("l"), NULL) == 0 && said("b.plist") && said("(134)"));
    CHECK(run("load", at("l/a.plist"), at("l/b.plist"), NULL) == 134);
    error_number = 37;
    CHECK(run("load", at("l"), NULL) == 37 && said("(37)"));
    CHECK(run("load", at("l/a.plist"), at("l/b.plist"), at("l/a.plist"), NULL) == 37 &&
          fake.requests == 3);
}

/* What belongs to root there needs root to make. */
static void test_standard_directories(void)
{
    static const char home_list[] = "root/Users/a/Library/LaunchAgents/u.plist";
    uid_t euid = fake.euid;

    if (geteuid() != 0) {
        printf("launchctl: PARTIAL SKIP root: files of root and of others need root\n");
        return;
    }
    snprintf(fake.root, sizeof(fake.root), "%s", at("root"));
    snprintf(fake.home, sizeof(fake.home), "/Users/a");
    make_directory("root/System/Library/LaunchAgents");
    make_directory("root/System/Library/LaunchDaemons");
    make_directory("root/Library/LaunchDaemons");
    make_directory("root/Library/LaunchAgents");
    make_directory("root/Users/a/Library/LaunchAgents");
    make_file("root/System/Library/LaunchAgents/s2.plist", "Label s2");
    make_file("root/System/Library/LaunchAgents/s1.plist", "Label s1");
    make_file("root/System/Library/LaunchDaemons/sd.plist", "Label sd");
    make_file("root/Library/LaunchDaemons/ld.plist", "Label ld");
    make_file(home_list, "Label u");
    fake.answer = answer_ok;

    CHECK(run("unload", "-D", "system", NULL) == 0 && asked("op=remove target=system label=sd;"));
    CHECK(run("unload", "-D", "all", NULL) == 0 && fake.requests == 2);
    CHECK(run("unload", "-S", "Background", "-D", "all", NULL) == 0 &&
          asked("op=bootout target=user/0/s1;op=bootout target=user/0/s2;"
                "op=bootout target=user/0/u;"));
    /* The system domain gets no agents. */
    CHECK(run("unload", "-S", "System", "-D", "all", NULL) == 0 &&
          asked("op=bootout target=system/sd;op=bootout target=system/ld;"));
    CHECK(run("load", "-D", "network", NULL) == 1 && said("found no property list"));

    /* The domain first, then its agents; those at home are read as the user, sent as root. */
    CHECK(chown(at(home_list), 501, 20) == 0);
    CHECK(run("bootstrap", "gui/501", NULL) == 0 && fake.err[0] == '\0');
    CHECK(asked("op=bootstrap target=gui/501;op=bootstrap target=gui/501 plist;"
                "op=bootstrap target=gui/501 plist;"
                "enter 501;leave;enter 501;leave;op=bootstrap target=gui/501 plist;"));
    CHECK(strcmp(fake.plist, "Label u") == 0);
    /* A domain that is there already is not loaded again. */
    fake.answer = answer_first;
    error_number = 37;
    CHECK(run("bootstrap", "gui/501", NULL) == 37 && said("(37)") && fake.requests == 1);
    /* An agent for other sessions is normal; any other refusal is told, and the rest loads. */
    fake.answer = answer_second;
    error_number = 134;
    CHECK(run("bootstrap", "gui/501", NULL) == 0 && fake.err[0] == '\0' && fake.requests == 4);
    error_number = 22;
    CHECK(run("bootstrap", "gui/501", NULL) == 22 && said("s1.plist") && fake.requests == 4);

    fake.answer = answer_ok;
    fake.enter_error = EPERM;
    CHECK(run("bootstrap", "gui/501", NULL) == 1 && said("cannot read files as user 501"));
    CHECK(fake.requests == 3);
    fake.enter_error = 0;
    CHECK(chown(at(home_list), 502, 20) == 0);
    CHECK(run("bootstrap", "gui/501", NULL) == 1 && said("not owned") && fake.requests == 3);
    CHECK(chown(at(home_list), 501, 20) == 0);

    /* Named by its path, too: for the user's domain, and for no other. */
    CHECK(run("bootstrap", "gui/501", at(home_list), NULL) == 0 &&
          asked("enter 501;leave;op=bootstrap target=gui/501 plist;"));
    /* Not with root's rights: when root cannot read as the user, nothing is opened or sent. */
    fake.enter_error = EPERM;
    CHECK(run("bootstrap", "gui/501", at(home_list), NULL) == 1 &&
          said("cannot read files as user 501") && fake.requests == 0);
    fake.enter_error = 0;
    CHECK(run("bootstrap", "user/501", at(home_list), NULL) == 0 && fake.requests == 1);
    CHECK(run("bootout", "gui/501", at(home_list), NULL) == 0 && fake.requests == 1);
    CHECK(run("bootstrap", "gui/502", at(home_list), NULL) == 1 && said("not owned") &&
          fake.requests == 0);
    CHECK(run("bootstrap", "system", at(home_list), NULL) == 1 && said("not owned by root") &&
          fake.requests == 0);

    /* The user's own list is good at home, and in no directory of the system. */
    CHECK(chown(at("root/System/Library/LaunchAgents/s1.plist"), 501, 20) == 0);
    fake.euid = 501;
    CHECK(run("bootstrap", "user/501", NULL) == 1 && said("s1.plist: is not owned") &&
          fake.requests == 3 && strstr(fake.log, "enter") == NULL);

    fake.home[0] = '\0';
    CHECK(run("bootstrap", "gui/501", NULL) == 1 && said("home directory of user 501"));
    fake.euid = euid;
}

static void test_allocations(void)
{
    int whole;

    fake.answer = answer_ok;
    CHECK(run("load", "-w", at("l"), NULL) == 0);
    whole = fake.requests;
    for (long n = 1;; n++) {
        int status;

        allocation_failed = false;
        fail_at = n;
        status = run("load", "-w", at("l"), NULL);
        fail_at = 0;
        if (!allocation_failed) {
            CHECK(status == 0 && n > 10);
            break;
        }
        CHECK(status == 1 && fake.requests < whole);
    }
}

void run_files_tests(const char *directory)
{
    base = directory;
    umask(022);
    fake.euid = geteuid();
    test_refusal();
    test_reading();
    test_links();
    test_load();
    test_allocations();
    test_standard_directories();
}
