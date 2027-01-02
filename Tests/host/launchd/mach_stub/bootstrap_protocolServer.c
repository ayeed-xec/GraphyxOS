/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host stand-in for the MIG-generated bootstrap_protocolServer.c. Checks are
 * the ones MIG emits: exact request size, no complex flag on plain requests,
 * one MOVE_SEND port descriptor on register, and a valid service name.
 */

#include <string.h>

#include <mach/mach.h>

#include "bootstrap_protocol.h"
#include "bootstrap_protocolServer.h"

/* MIG writes these into each server file; no installed header has them. */
#define msgh_request_port msgh_local_port
#define msgh_reply_port msgh_remote_port
#define MACH_MSGH_BITS_REPLY(bits) MACH_MSGH_BITS_REMOTE(bits)

static boolean_t name_ok(const service_name_t name)
{
    return memchr(name, '\0', sizeof(service_name_t)) != NULL;
}

static boolean_t path_ok(const bundle_path_t path)
{
    return memchr(path, '\0', sizeof(bundle_path_t)) != NULL;
}

static void error_reply(mach_msg_header_t *out, int code)
{
    mig_reply_error_t *err = (mig_reply_error_t *)out;

    err->NDR = NDR_record;
    err->RetCode = code;
    out->msgh_size = (mach_msg_size_t)sizeof(mig_reply_error_t);
}

static void setup_reply(mach_msg_header_t *in, mach_msg_header_t *out)
{
    memset(out, 0, 1024);
    out->msgh_bits = MACH_MSGH_BITS(MACH_MSGH_BITS_REPLY(in->msgh_bits), 0);
    out->msgh_remote_port = in->msgh_reply_port;
    out->msgh_size = (mach_msg_size_t)sizeof(mig_reply_error_t);
    out->msgh_id = in->msgh_id + 100;
}

static void port_reply(mach_msg_header_t *out, mach_port_t name, size_t size)
{
    mach_msg_body_t *body;
    mach_msg_port_descriptor_t *desc;

    out->msgh_bits |= MACH_MSGH_BITS_COMPLEX;
    out->msgh_size = (mach_msg_size_t)size;
    body = (mach_msg_body_t *)(out + 1);
    body->msgh_descriptor_count = 1;
    desc = (mach_msg_port_descriptor_t *)(body + 1);
    desc->name = name;
    desc->disposition = MACH_MSG_TYPE_MOVE_SEND;
    desc->type = MACH_MSG_PORT_DESCRIPTOR;
}

boolean_t bootstrap_protocol_server(mach_msg_header_t *in, mach_msg_header_t *out)
{
    kern_return_t kr = KERN_SUCCESS;
    mach_port_t bootstrap = in->msgh_request_port;

    setup_reply(in, out);
    switch (in->msgh_id) {
    case 401: {
        __Request__check_in_t *r = (__Request__check_in_t *)in;
        mach_port_t service = MACH_PORT_NULL;

        if (in->msgh_bits & MACH_MSGH_BITS_COMPLEX) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (in->msgh_size != sizeof(*r)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (!name_ok(r->name)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        kr = bootstrap_handle_check_in(bootstrap, &service, r->name, r->flags);
        if (kr == KERN_SUCCESS) {
            port_reply(out, service, sizeof(__Reply__check_in_t));
            ((__Reply__check_in_t *)out)->service.disposition = MACH_MSG_TYPE_MOVE_RECEIVE;
            return TRUE;
        }
        break;
    }
    case 402: {
        __Request__register_t *r = (__Request__register_t *)in;
        mach_msg_body_t *body;

        if ((in->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (in->msgh_size != sizeof(*r)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        body = (mach_msg_body_t *)(in + 1);
        if (body->msgh_descriptor_count != 1) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (r->service.type != MACH_MSG_PORT_DESCRIPTOR) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (r->service.disposition != MACH_MSG_TYPE_MOVE_SEND &&
            r->service.disposition != MACH_MSG_TYPE_MOVE_RECEIVE &&
            r->service.disposition != MACH_MSG_TYPE_MOVE_SEND_ONCE) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (!name_ok(r->name)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        kr = bootstrap_handle_register(bootstrap, r->service.name, r->name, r->flags);
        break;
    }
    case 403: {
        __Request__look_up_t *r = (__Request__look_up_t *)in;
        mach_port_t service = MACH_PORT_NULL;

        if (in->msgh_bits & MACH_MSGH_BITS_COMPLEX) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (in->msgh_size != sizeof(*r)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (!name_ok(r->name)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        kr = bootstrap_handle_look_up(bootstrap, &service, r->name, r->target, r->flags);
        if (kr == KERN_SUCCESS) {
            port_reply(out, service, sizeof(__Reply__look_up_t));
            return TRUE;
        }
        break;
    }
    case 404: {
        mach_port_t parent = MACH_PORT_NULL;

        if (in->msgh_bits & MACH_MSGH_BITS_COMPLEX) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (in->msgh_size != sizeof(__Request__parent_t)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        kr = bootstrap_handle_parent(bootstrap, &parent);
        if (kr == KERN_SUCCESS) {
            port_reply(out, parent, sizeof(__Reply__parent_t));
            return TRUE;
        }
        break;
    }
    case 405: {
        __Request__swap_integer_t *r = (__Request__swap_integer_t *)in;
        int64_t value = 0;

        if (in->msgh_bits & MACH_MSGH_BITS_COMPLEX) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (in->msgh_size != sizeof(*r)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        kr = bootstrap_handle_swap_integer(bootstrap, r->in_key, r->out_key, r->in_value, &value);
        if (kr == KERN_SUCCESS) {
            __Reply__swap_integer_t *rep = (__Reply__swap_integer_t *)out;
            out->msgh_size = (mach_msg_size_t)sizeof(*rep);
            rep->RetCode = KERN_SUCCESS;
            rep->out_value = value;
            return TRUE;
        }
        break;
    }
    case 406: {
        __Request__switch_session_t *r = (__Request__switch_session_t *)in;
        mach_port_t session = MACH_PORT_NULL;

        if (in->msgh_bits & MACH_MSGH_BITS_COMPLEX) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (in->msgh_size != sizeof(*r)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (!name_ok(r->name)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        kr = bootstrap_handle_switch_session(bootstrap, &session, r->name);
        if (kr == KERN_SUCCESS) {
            port_reply(out, session, sizeof(__Reply__switch_session_t));
            return TRUE;
        }
        break;
    }
    case 407: {
        __Request__look_up_bundle_t *r = (__Request__look_up_bundle_t *)in;
        mach_port_t service = MACH_PORT_NULL;

        if (in->msgh_bits & MACH_MSGH_BITS_COMPLEX) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (in->msgh_size != sizeof(*r)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        if (!name_ok(r->name) || !path_ok(r->path)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        kr = bootstrap_handle_look_up_bundle(bootstrap, &service, r->name, r->path);
        if (kr == KERN_SUCCESS) {
            port_reply(out, service, sizeof(__Reply__look_up_bundle_t));
            return TRUE;
        }
        break;
    }
    case 409: {
        __Request__activate_socket_t *r = (__Request__activate_socket_t *)in;
        __Reply__activate_socket_t *rep = (__Reply__activate_socket_t *)out;
        mach_msg_type_number_t count = SOCKET_PORTS_MAX;
        socket_ports_t sockets;

        if ((in->msgh_bits & MACH_MSGH_BITS_COMPLEX) || in->msgh_size != sizeof(*r) ||
            !name_ok(r->name)) {
            kr = MIG_BAD_ARGUMENTS;
            break;
        }
        kr = bootstrap_handle_activate_socket(bootstrap, r->name, sockets, &count);
        if (kr != KERN_SUCCESS) {
            break;
        }
        out->msgh_bits |= MACH_MSGH_BITS_COMPLEX;
        out->msgh_size = (mach_msg_size_t)sizeof(*rep);
        rep->msgh_body.msgh_descriptor_count = SOCKET_PORTS_MAX;
        for (size_t i = 0; i < SOCKET_PORTS_MAX; i++) {
            rep->sockets[i].name = sockets[i];
            rep->sockets[i].disposition = MACH_MSG_TYPE_MOVE_SEND;
            rep->sockets[i].type = MACH_MSG_PORT_DESCRIPTOR;
        }
        rep->NDR = NDR_record;
        rep->socketsCnt = count;
        return TRUE;
    }
    default:
        kr = MIG_BAD_ID;
        break;
    }
    error_reply(out, kr);
    return TRUE;
}
