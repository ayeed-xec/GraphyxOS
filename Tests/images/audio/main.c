// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Programs with sound on a running system (Tests/boot/smoke-audio.sh). launchd starts this one as
// root. It starts others, which are programs of their own, and does to the service what may happen
// to it. What was heard, the test's card says on the console, and the script compares.

#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <errno.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <math.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "played.h"
#include "port.h"
#include "system.h"

#define SERVICE_USER 202
#define USER 1001
#define PLACE "/private/var/db/coreaudiod"

static unsigned checks, failures;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(x)) {                                                                                \
            failures++;                                                                            \
            printf("audio: failed: %s, line %d\n", #x, __LINE__);                                  \
        }                                                                                          \
    } while (0)

static double seconds(void)
{
    return (double)system_now() / system_ticks_per_second();
}

// ---- programs with sound

static const AudioObjectPropertyAddress default_output = {kAudioHardwarePropertyDefaultOutputDevice,
                                                          kAudioObjectPropertyScopeGlobal,
                                                          kAudioObjectPropertyElementMain};
static const AudioObjectPropertyAddress volume = {kAudioDevicePropertyVolumeScalar,
                                                  kAudioObjectPropertyScopeOutput,
                                                  kAudioObjectPropertyElementMain};

static AudioObjectID get_default(void)
{
    AudioObjectID device = kAudioObjectUnknown;
    UInt32 size = sizeof device;
    CHECK(AudioObjectGetPropertyData(kAudioObjectSystemObject, &default_output, 0, NULL, &size,
                                     &device) == noErr);
    return device;
}

static struct {
    _Atomic uint32_t program;
    uint64_t frame;
    _Atomic uint32_t calls;
    Float64 last;
    unsigned jumps; // the time for which it is asked did not follow the last one
} player;

static OSStatus play(AudioObjectID device, const AudioTimeStamp *now, const AudioBufferList *input,
                     const AudioTimeStamp *input_time, AudioBufferList *output,
                     const AudioTimeStamp *time, void *data)
{
    (void)device;
    (void)now;
    (void)input;
    (void)input_time;
    (void)data;
    float *to = output->mBuffers[0].mData;
    const uint32_t frames = output->mBuffers[0].mDataByteSize / (2 * sizeof *to);
    const uint32_t calls = atomic_load(&player.calls);
    player.jumps += calls > 0 && time->mSampleTime != player.last + frames;
    player.last = time->mSampleTime;
    for (uint32_t i = 0; i < frames; i++) {
        to[2 * i] = played_left(player.frame);
        to[2 * i + 1] = played_right(player.program);
        player.frame++;
    }
    atomic_store(&player.calls, calls + 1);
    return noErr;
}

static void play_on(AudioObjectID device, uint32_t program, double time)
{
    AudioDeviceIOProcID id = NULL;
    UInt32 frames = 0, size = sizeof frames;
    const AudioObjectPropertyAddress address = {kAudioDevicePropertyBufferFrameSize,
                                                kAudioObjectPropertyScopeGlobal,
                                                kAudioObjectPropertyElementMain};
    CHECK(AudioObjectGetPropertyData(device, &address, 0, NULL, &size, &frames) == noErr &&
          frames > 0);
    player.program = program;
    atomic_store(&player.calls, 0);
    player.jumps = 0;
    CHECK(AudioDeviceCreateIOProcID(device, play, NULL, &id) == noErr);
    const double begin = seconds();
    CHECK(AudioDeviceStart(device, id) == noErr);
    while (seconds() < begin + time) {
        usleep(20000);
    }
    const double took = seconds() - begin;
    CHECK(AudioDeviceStop(device, id) == noErr);
    CHECK(AudioDeviceDestroyIOProcID(device, id) == noErr);
    const double asked = atomic_load(&player.calls) * (double)frames / 48000;
    printf("audio: program %u: asked for %.2f s of sound in %.2f s, %u jumps\n", program, asked,
           took, player.jumps);
    CHECK(asked > took / 2 && asked < took + 0.2);
}

static OSStatus hang(AudioObjectID device, const AudioTimeStamp *now, const AudioBufferList *input,
                     const AudioTimeStamp *input_time, AudioBufferList *output,
                     const AudioTimeStamp *time, void *data)
{
    (void)device;
    (void)now;
    (void)input;
    (void)input_time;
    (void)output;
    (void)time;
    (void)data;
    printf("audio: a program hangs\n");
    for (;;) {
        pause();
    }
}

// The service is killed while this plays. It does nothing about that itself.
static OSStatus hear_restart(AudioObjectID object, UInt32 count,
                             const AudioObjectPropertyAddress *changed, void *data)
{
    (void)object;
    (void)count;
    (void)data;
    CHECK(changed[0].mSelector == kAudioHardwarePropertyServiceRestarted);
    player.program = 11; // from now on, so that the card can tell
    return noErr;
}

static void play_through(void)
{
    const AudioObjectPropertyAddress restarted = {kAudioHardwarePropertyServiceRestarted,
                                                  kAudioObjectPropertyScopeGlobal,
                                                  kAudioObjectPropertyElementMain};
    const AudioObjectID device = get_default();
    CHECK(AudioObjectAddPropertyListener(kAudioObjectSystemObject, &restarted, hear_restart,
                                         NULL) == noErr);
    AudioDeviceIOProcID id = NULL;
    player.program = 10;
    CHECK(AudioDeviceCreateIOProcID(device, play, NULL, &id) == noErr);
    CHECK(AudioDeviceStart(device, id) == noErr);
    while (atomic_load(&player.calls) < 50) {
        usleep(10000);
    }
    const double begin = seconds();
    kill(getppid(), SIGUSR2);
    while (player.program != 11 && seconds() < begin + 60) {
        usleep(10000);
    }
    CHECK(player.program == 11);
    printf("audio: the program goes on %.2f s after the service was killed\n", seconds() - begin);
    sleep(2);
    CHECK(AudioDeviceStop(device, id) == noErr);
    CHECK(AudioDeviceDestroyIOProcID(device, id) == noErr);
    CHECK(get_default() == device);
}

static _Atomic unsigned moved;
static OSStatus hear(AudioObjectID object, UInt32 count, const AudioObjectPropertyAddress *changed,
                     void *data)
{
    (void)object;
    (void)data;
    for (UInt32 i = 0; i < count; i++) {
        moved += changed[i].mSelector == kAudioHardwarePropertyDefaultOutputDevice;
    }
    return noErr;
}

// Plays on the default device, which is pulled out, and then on the next one.
static void play_and_move(void)
{
    const AudioObjectID first = get_default();
    AudioDeviceIOProcID id = NULL;
    player.program = 8;
    CHECK(AudioObjectAddPropertyListener(kAudioObjectSystemObject, &default_output, hear, NULL) ==
          noErr);
    CHECK(AudioDeviceCreateIOProcID(first, play, NULL, &id) == noErr);
    CHECK(AudioDeviceStart(first, id) == noErr);
    while (atomic_load(&player.calls) < 50) {
        usleep(10000);
    }
    kill(getppid(), SIGUSR1); // pull it out
    for (int i = 0; i < 2000 && moved == 0; i++) {
        usleep(10000);
    }
    CHECK(moved > 0);
    const AudioObjectID second = get_default();
    CHECK(second != first && second != kAudioObjectUnknown);
    const AudioObjectPropertyAddress alive = {kAudioDevicePropertyDeviceIsAlive,
                                              kAudioObjectPropertyScopeGlobal,
                                              kAudioObjectPropertyElementMain};
    UInt32 is = 0, size = sizeof is;
    CHECK(AudioObjectGetPropertyData(first, &alive, 0, NULL, &size, &is) != noErr || is == 0);
    AudioDeviceDestroyIOProcID(first, id);
    play_on(second, 9, 2);
}

static void look_around(void)
{
    const AudioObjectPropertyAddress address = {kAudioHardwarePropertyDevices,
                                                kAudioObjectPropertyScopeGlobal,
                                                kAudioObjectPropertyElementMain};
    AudioObjectID devices[8];
    UInt32 size = sizeof devices;
    CHECK(AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, NULL, &size, devices) ==
              noErr &&
          size == 2 * sizeof devices[0]);
    const AudioObjectPropertyAddress name = {
        kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    CFStringRef text = NULL;
    size = sizeof text;
    CHECK(AudioObjectGetPropertyData(get_default(), &name, 0, NULL, &size, &text) == noErr &&
          text != NULL && CFEqual(text, CFSTR("Test card A")));
    if (text != NULL) {
        CFRelease(text);
    }
}

static void set_volume(float to)
{
    CHECK(AudioObjectSetPropertyData(get_default(), &volume, 0, NULL, sizeof to, &to) == noErr);
}

static float get_volume(void)
{
    Float32 is = -1;
    UInt32 size = sizeof is;
    CHECK(AudioObjectGetPropertyData(get_default(), &volume, 0, NULL, &size, &is) == noErr);
    return is;
}

// How late a thread is that wakes for each part of the sound (ADR-1234).
static int compare(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}
static _Atomic bool measured;
static void wake_often(void *nothing)
{
    (void)nothing;
    enum { TIMES = 3000 };
    static double late[TIMES];
    const double per_second = system_ticks_per_second();
    const uint64_t period = (uint64_t)(32.0 / 48000 * per_second);
    system_real_time(period);
    uint64_t next = system_now() + period;
    for (int i = 0; i < TIMES; i++) {
        system_wait_until(next);
        const uint64_t now = system_now();
        late[i] = (double)(now - next) / per_second * 1e6;
        next += period;
        while (next < now) {
            next += period;
        }
    }
    qsort(late, TIMES, sizeof late[0], compare);
    printf("audio: a thread of sound wakes late by %.0f us (half), %.0f us (99 of 100), %.0f us "
           "(all)\n",
           late[TIMES / 2], late[TIMES * 99 / 100], late[TIMES - 1]);
    measured = true;
}

// ---- messages that no program of ours sends

static mach_port_t look_up(void)
{
    mach_port_t port = MACH_PORT_NULL;
    CHECK(bootstrap_look_up(bootstrap_port, AUDIO_PORT_NAME, &port) == KERN_SUCCESS);
    return port;
}

// Sends and waits a little for an answer. Returns the number of the answer, or 0.
static mach_msg_id_t talk(union audio_port_buffer *buffer, mach_msg_bits_t complex, bool wait)
{
    const mach_port_t reply = mig_get_reply_port(); // the kernel takes no other kind for an answer
    buffer->header.msgh_bits =
        MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) | complex;
    buffer->header.msgh_local_port = reply;
    if (mach_msg(&buffer->header, MACH_SEND_MSG, buffer->header.msgh_size, 0, MACH_PORT_NULL, 0,
                 MACH_PORT_NULL) != MACH_MSG_SUCCESS ||
        !wait ||
        mach_msg(&buffer->header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof *buffer, reply, 10000,
                 MACH_PORT_NULL) != MACH_MSG_SUCCESS) {
        return 0;
    }
    return buffer->header.msgh_id;
}

static void be_strange(void)
{
    static union audio_port_buffer buffer;
    const mach_port_t service = look_up();
    mach_port_t notices = MACH_PORT_NULL;
    mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &notices);
    struct audio_port_connect *connect = (struct audio_port_connect *)&buffer;
    struct audio_port_accept *accept = (struct audio_port_accept *)&buffer;
    // First with a port of the kernel for its notices, and then with a good one, twice.
    const mach_port_t tries[] = {mach_host_self(), MACH_PORT_NULL, notices, notices};
    mach_port_t connection = MACH_PORT_NULL;
    for (int i = 0; i < 4; i++) {
        *connect = (struct audio_port_connect){
            .header = audio_port_header(service, 0, sizeof *connect, AUDIO_PORT_CONNECT),
            .body = {1},
            .notices = audio_port_right(tries[i],
                                        i < 2 ? MACH_MSG_TYPE_COPY_SEND : MACH_MSG_TYPE_MAKE_SEND),
            .version = AUDIO_PORT_VERSION};
        CHECK(talk(&buffer, MACH_MSGH_BITS_COMPLEX, true) == AUDIO_PORT_ACCEPT);
        CHECK((accept->connection.name != MACH_PORT_NULL) == (i == 2));
        connection = i == 2 ? accept->connection.name : connection;
    }
    // Any bytes, of any length, with any number.
    srandom(7);
    unsigned answers = 0;
    for (int i = 0; i < 3000; i++) {
        const size_t size = (size_t)(random() % (i % 2 == 0 ? 64 : AUDIO_MESSAGE_MOST + 400)) / 4;
        buffer.header =
            audio_port_header(i % 5 == 0 ? service : connection, 0, sizeof buffer.header + 4 * size,
                              AUDIO_PORT_CONNECT + (mach_msg_id_t)(random() % 9));
        uint32_t *words = (uint32_t *)(&buffer.header + 1);
        for (size_t k = 0; k < size && 4 * (k + 1) <= sizeof buffer - sizeof buffer.header; k++) {
            words[k] = (uint32_t)random();
        }
        if (i % 3 == 0 && size > 1) { // one that looks like ours
            words[0] = (uint32_t)(4 * size);
            words[1] = AUDIO_MESSAGE_VERSION | (uint32_t)(random() % 12) << 16;
        }
        answers += talk(&buffer, 0, true) != 0;
    }
    // Rights that nobody asked for, in every kind of message.
    for (int i = 0; i < 2000; i++) {
        *connect = (struct audio_port_connect){
            .header = audio_port_header(i % 2 == 0 ? service : connection, 0, sizeof *connect,
                                        AUDIO_PORT_CONNECT + i % 7),
            .body = {1},
            .notices = audio_port_right(notices, MACH_MSG_TYPE_MAKE_SEND),
            .version = (uint32_t)i};
        answers += talk(&buffer, MACH_MSGH_BITS_COMPLEX, true) != 0;
    }
    printf("audio: %u of 5000 strange messages ended with an answer or a refusal\n", answers);
    CHECK(answers == 5000);
}

// ---- root

static pid_t service_find(void)
{
    static struct kinfo_proc all[256];
    int what[] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL};
    size_t size = sizeof all;
    if (sysctl(what, 3, all, &size, NULL, 0) != 0) {
        return 0;
    }
    for (size_t i = 0; i < size / sizeof *all; i++) {
        if (strcmp(all[i].kp_proc.p_comm, "coreaudiod") == 0 && all[i].kp_proc.p_stat != SZOMB) {
            CHECK(all[i].kp_eproc.e_ucred.cr_uid == SERVICE_USER);
            return all[i].kp_proc.p_pid;
        }
    }
    return 0;
}

static pid_t begin(const char *what)
{
    extern char **environ;
    char *const arguments[] = {"/bin/sounds", (char *)what, NULL};
    pid_t child = 0;
    CHECK(posix_spawn(&child, arguments[0], NULL, NULL, arguments, environ) == 0);
    return child;
}

static void finish(pid_t child)
{
    int status = -1;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    CHECK(status == 0);
}

static void run(const char *what)
{
    printf("audio: %s\n", what);
    finish(begin(what));
}

static void pull_out(int nothing)
{
    (void)nothing;
    kill(service_find(), SIGUSR1);
}

static void end_service(int nothing)
{
    (void)nothing;
    kill(service_find(), SIGKILL);
}

static void wait_for_file(void)
{
    struct stat about;
    for (int i = 0; i < 1000 && stat(PLACE "/settings", &about) != 0; i++) {
        usleep(10000);
    }
    CHECK(stat(PLACE "/settings", &about) == 0 && about.st_uid == SERVICE_USER &&
          (about.st_mode & 0777) == 0600);
}

static void do_all(void)
{
    extern char **environ;
    char *const mount[] = {"/sbin/mount_tmpfs", "/private/var/db", NULL};
    pid_t child = 0;
    CHECK(posix_spawn(&child, mount[0], NULL, NULL, mount, environ) == 0);
    finish(child);
    CHECK(mkdir(PLACE, 0700) == 0 && chown(PLACE, SERVICE_USER, SERVICE_USER) == 0);
    signal(SIGUSR1, pull_out);
    signal(SIGUSR2, end_service);

    run("look");
    run("play 1");

    run("user 2"); // not at the screen: not heard
    child = begin("user 3");
    sleep(1);
    CHECK(chown("/dev/console", USER, (gid_t)-1) == 0); // as login does
    finish(child);

    child = begin("hang");
    sleep(1);
    run("play 4");
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);

    const pid_t first = service_find();
    run("strange");
    CHECK(first > 0 && service_find() == first);
    run("play 5");

    run("quieter");
    wait_for_file();
    CHECK(kill(first, SIGKILL) == 0);
    run("louder");
    CHECK(service_find() != first);
    run("play 6");

    run("through");
    run("wake");
    run("move");
}

int main(int count, char **arguments)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (count < 2) {
        do_all();
        printf("audio: %u checks, %u failed\n", checks, failures);
        printf("audio: done\n");
        for (;;) {
            pause();
        }
    }
    const char *what = arguments[1];
    if (strncmp(what, "user ", 5) == 0) {
        CHECK(setgid(USER) == 0 && setuid(USER) == 0 && geteuid() == USER);
        play_on(get_default(), (uint32_t)atoi(what + 5), 4);
    }
    else if (strncmp(what, "play ", 5) == 0) {
        play_on(get_default(), (uint32_t)atoi(what + 5), 3);
    }
    else if (strcmp(what, "look") == 0) {
        look_around();
        set_volume(1);
    }
    else if (strcmp(what, "hang") == 0) {
        AudioDeviceIOProcID id = NULL;
        const AudioObjectID device = get_default();
        CHECK(AudioDeviceCreateIOProcID(device, hang, NULL, &id) == noErr);
        CHECK(AudioDeviceStart(device, id) == noErr);
        for (;;) {
            pause();
        }
    }
    else if (strcmp(what, "quieter") == 0) {
        set_volume(0.25f);
    }
    else if (strcmp(what, "louder") == 0) {
        CHECK(fabsf(get_volume() - 0.25f) < 0.001f);
        set_volume(1);
    }
    else if (strcmp(what, "strange") == 0) {
        be_strange();
    }
    else if (strcmp(what, "wake") == 0) {
        CHECK(system_thread("wake", wake_often, NULL));
        while (!measured) {
            usleep(100000);
        }
    }
    else if (strcmp(what, "through") == 0) {
        play_through();
    }
    else if (strcmp(what, "move") == 0) {
        play_and_move();
    }
    fflush(stdout);
    return failures != 0;
}
