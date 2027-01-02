/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * launchd, as far as libxpc needs one: it holds each service's port while no
 * process serves it, and gets it back, with the messages in it, when the
 * process that did ends. A service in a bundle belongs to one client and has a
 * process of its own for it.
 */

#include "model.h"

#include <bootstrap_priv.h>
#include <bootstrap_protocol.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/codesign.h>
#include <sys/fileport.h>

#define MAX_SERVICES 32

struct service {
    char name[128];
    /* In launchd's own task: a send right always, the receive right while no
     * process has the service. */
    mach_port_t port;
    int owner;
    bool privileged;
    /* A service in a bundle: the task it is for, or -1, and the one that may
     * check it in. */
    int client;
    int runner;
    char path[1024];
    bool refused;
};

mach_port_t bootstrap_port = 0x707;
/* What a program run by this one would get. */
mach_port_t inherited_bootstrap_port = 0x707;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct service services[MAX_SERVICES];
static int service_count;
static int look_ups;
static int launchd = -1;
static int64_t values[64];
static const unsigned char *signature;
static size_t signature_length;

void launchd_start(void)
{
    launchd = task_create(1, 0, 0);
}

static struct service *service_create(const char *name)
{
    struct service *service = &services[service_count];
    int task = task_current();

    if (service_count++ == MAX_SERVICES) {
        abort();
    }
    memset(service, 0, sizeof(*service));
    strcpy(service->name, name);
    service->owner = launchd;
    service->client = -1;
    service->runner = -1;
    task_enter(launchd);
    if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &service->port) != 0 ||
        mach_port_insert_right(mach_task_self(), service->port, service->port,
                               MACH_MSG_TYPE_MAKE_SEND) != 0) {
        abort();
    }
    port_is_service(service->port);
    task_enter(task);
    return service;
}

void launchd_add(const char *name, bool privileged)
{
    service_create(name)->privileged = privileged;
}

/* The service of the name in the client's domain; -1 is the system's. */
static struct service *find(int client, const char *name)
{
    for (int i = 0; i < service_count; i++) {
        if (services[i].client == client && strcmp(services[i].name, name) == 0) {
            return &services[i];
        }
    }
    return NULL;
}

int launchd_spawn(int client, const char *name, uint32_t pid)
{
    struct service *service = find(client, name);

    service->runner = task_create(pid, 1501, 20);
    return service->runner;
}

int launchd_waiting(int client, const char *name)
{
    struct service *service;
    int waiting = -1;

    pthread_mutex_lock(&lock);
    service = find(client, name);
    if (service != NULL && !service->refused) {
        waiting = task_queued(launchd, service->port);
    }
    pthread_mutex_unlock(&lock);
    return waiting;
}

const char *launchd_path(int client, const char *name)
{
    const struct service *service = find(client, name);

    return service != NULL ? service->path : NULL;
}

int launchd_look_ups(void)
{
    return look_ups;
}

/* Called with the lock held. */
static void service_destroy(struct service *service)
{
    int task = task_current();

    if (service->refused) {
        return;
    }
    service->refused = true;
    task_enter(launchd);
    if (service->owner == launchd) {
        (void)mach_port_mod_refs(mach_task_self(), service->port, MACH_PORT_RIGHT_RECEIVE, -1);
    }
    (void)mach_port_deallocate(mach_task_self(), service->port);
    task_enter(task);
}

void launchd_refuse(int client, const char *name)
{
    pthread_mutex_lock(&lock);
    service_destroy(find(client, name));
    pthread_mutex_unlock(&lock);
}

void launchd_client_ended(int client)
{
    pthread_mutex_lock(&lock);
    for (int i = 0; i < service_count; i++) {
        if (services[i].client == client) {
            if (services[i].runner != -1) {
                task_kill(services[i].runner);
            }
            service_destroy(&services[i]);
            services[i].client = -2;
        }
    }
    pthread_mutex_unlock(&lock);
}

/* Takes the service's port back from the process serving it. */
void launchd_reclaim(int task, const char *name, mach_port_t port)
{
    for (int i = 0; i < service_count; i++) {
        if (services[i].owner == task && strcmp(services[i].name, name) == 0) {
            task_move_receive(task, port, launchd);
            services[i].owner = launchd;
            services[i].runner = -1;
        }
    }
}

void launchd_stop(void)
{
    task_kill(launchd);
    service_count = 0;
}

kern_return_t bootstrap_send_check_in(mach_port_t bootstrap, mach_port_t *out, service_name_t name,
                                      uint64_t flags)
{
    struct service *service = NULL;

    (void)flags;
    if (bootstrap != bootstrap_port) {
        return MACH_SEND_INVALID_DEST;
    }
    for (int i = 0; i < service_count; i++) {
        if (services[i].runner == task_current() && strcmp(services[i].name, name) == 0) {
            service = &services[i];
        }
    }
    if (service == NULL) {
        service = find(-1, name);
    }
    if (service == NULL || service->refused) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if (service->owner != launchd) {
        return BOOTSTRAP_SERVICE_ACTIVE;
    }
    service->owner = task_current();
    *out = task_move_receive(launchd, service->port, service->owner);
    return KERN_SUCCESS;
}

/* Nothing in this model has a socket; Tests/host/launchd_sockets has the tests of launch.c. */
kern_return_t bootstrap_send_activate_socket(mach_port_t bootstrap, service_name_t name,
                                             socket_ports_t sockets,
                                             mach_msg_type_number_t *socketsCnt)
{
    (void)bootstrap;
    (void)name;
    (void)sockets;
    *socketsCnt = 0;
    return BOOTSTRAP_UNKNOWN_SERVICE;
}

int fileport_makefd(fileport_t port)
{
    (void)port;
    return -1;
}

/* An answer about a service of the caller's own, also about its refusal. */
kern_return_t bootstrap_send_look_up_bundle(mach_port_t bootstrap, mach_port_t *out,
                                            service_name_t name, bundle_path_t path)
{
    struct service *service;
    kern_return_t kr = KERN_SUCCESS;

    if (bootstrap != bootstrap_port) {
        return MACH_SEND_INVALID_DEST;
    }
    pthread_mutex_lock(&lock);
    look_ups++;
    service = find(task_current(), name);
    if (service == NULL) {
        service = service_create(name);
        service->client = task_current();
        strcpy(service->path, path);
    }
    if (strcmp(service->path, path) != 0) {
        kr = BOOTSTRAP_NOT_PRIVILEGED;
    }
    else if (service->refused) {
        kr = BOOTSTRAP_UNKNOWN_SERVICE;
    }
    else {
        *out = task_copy_send(launchd, service->port, task_current());
    }
    pthread_mutex_unlock(&lock);
    return kr;
}

kern_return_t bootstrap_send_register(mach_port_t bootstrap, mach_port_t port, service_name_t name,
                                      uint64_t flags)
{
    struct service *service;

    (void)flags;
    if (bootstrap != bootstrap_port) {
        return MACH_SEND_INVALID_DEST;
    }
    if (find(-1, name) != NULL) {
        return BOOTSTRAP_SERVICE_ACTIVE;
    }
    service = &services[service_count++];
    memset(service, 0, sizeof(*service));
    strcpy(service->name, name);
    service->client = -1;
    service->runner = -1;
    service->owner = task_current();
    service->port = task_copy_send(service->owner, port, launchd);
    return KERN_SUCCESS;
}

kern_return_t bootstrap_send_look_up(mach_port_t bootstrap, mach_port_t *out, service_name_t name,
                                     int target, uint64_t flags)
{
    struct service *service = NULL;

    (void)target;
    if (bootstrap != bootstrap_port) {
        return MACH_SEND_INVALID_DEST;
    }
    if ((flags & BOOTSTRAP_PRIVILEGED_SERVER) == 0) {
        service = find(task_current(), name);
    }
    if (service == NULL) {
        service = find(-1, name);
    }
    if (service == NULL || service->refused ||
        ((flags & BOOTSTRAP_PRIVILEGED_SERVER) != 0 && !service->privileged)) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    *out = task_copy_send(launchd, service->port, task_current());
    return KERN_SUCCESS;
}

kern_return_t bootstrap_send_parent(mach_port_t bootstrap, mach_port_t *parent)
{
    if (bootstrap != bootstrap_port) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    *parent = bootstrap_port;
    return KERN_SUCCESS;
}

kern_return_t bootstrap_send_swap_integer(mach_port_t bootstrap, int in_key, int out_key,
                                          int64_t in_value, int64_t *out_value)
{
    (void)bootstrap;
    *out_value = out_key != 0 ? values[out_key] : 0;
    if (in_key != 0) {
        values[in_key] = in_value;
    }
    return KERN_SUCCESS;
}

/* A session is the service of its name. */
kern_return_t bootstrap_send_switch_session(mach_port_t bootstrap, mach_port_t *session,
                                            service_name_t name)
{
    return bootstrap_send_look_up(bootstrap, session, name, 0, 0);
}

kern_return_t task_set_bootstrap_port(mach_port_t task, mach_port_t port)
{
    (void)task;
    inherited_bootstrap_port = port;
    return KERN_SUCCESS;
}

char *mach_error_string(kern_return_t error)
{
    (void)error;
    return "mach error";
}

void codesign_set(const void *blob, size_t length)
{
    signature = blob;
    signature_length = length;
}

/* The kernel's answer: ERANGE and the blob's header for a buffer too small. */
int csops(pid_t pid, unsigned int operation, void *address, size_t size)
{
    (void)pid;
    if (operation != CS_OPS_ENTITLEMENTS_BLOB || signature == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (size < signature_length) {
        memcpy(address, signature, 8);
        errno = ERANGE;
        return -1;
    }
    memcpy(address, signature, signature_length);
    return 0;
}
