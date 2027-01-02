// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The bytes between a client and the window server. Carrying them (Mach messages, port
// rights for surfaces) is the transport's work, not this file's. All numbers are
// little-endian, every field is at a multiple of its size, and unused bytes are 0 and
// are checked. Decoding trusts nothing: any input gives a status, never an
// out-of-bounds read.
//
// header, 16 bytes: u32 magic, u16 version, u16 type, u32 length of the whole message,
// u32 serial. A client's serials rise by 1 from message to message and skip 0; they are
// compared as (int32_t)(a - b). The serial of a request comes back in its reply; it is 0 in
// a message the server sends by itself.
//
// HELLO, WELCOME and the REPLY to a HELLO carry their layout in the header's version
// field, so that any two ends can agree or fail in words. Version 2 added the connection
// token (ADR-401), version 3 the window tickets (ADR-590). A HELLO with no version in common
// gets REPLY WS_ERR_VERSION, and the connection is of no further use. The header, and the
// whole of a REPLY, are the same in every version, so a HELLO of another version is refused
// with a REPLY in that version, which its sender can read (ws_wire_refuse_hello).

#ifndef WS_WIRE_H
#define WS_WIRE_H

#include "ws_types.h"

#define WS_WIRE_MAGIC 0x31565357u // the bytes "WSV1"
#define WS_WIRE_VERSION 3u
#define WS_WIRE_TOKEN_SIZE 32u // of a connection's token and of a window's ticket
#define WS_WIRE_HEADER_SIZE 16u
#define WS_WIRE_MAX_MESSAGE 65536u
#define WS_WIRE_MAX_OPS 1024u

enum ws_message_type {
    // from a client
    WS_MSG_HELLO = 1,
    WS_MSG_CREATE_WINDOW,
    WS_MSG_RESTORE_WINDOW, // after the connection was lost: ask for the old number again
    WS_MSG_COMMIT,
    WS_MSG_QUERY_WINDOW,
    WS_MSG_LIST_WINDOWS,
    WS_MSG_LIST_DISPLAYS,  // the main one first
    WS_MSG_ADD_SURFACE,    // the transport carries the right to its memory beside it
    WS_MSG_REMOVE_SURFACE, // no later commit names this number until it is added again
    WS_MSG_SET_KEY_WINDOW, // which of the client's windows gets keys; 0 for none
    WS_MSG_ACTIVATE,       // the client asks to become the active one, or not to be it
    WS_MSG_SET_CURSOR,     // the pointer's picture while this client is active
    // from the server
    WS_MSG_WELCOME = 0x100,
    WS_MSG_REPLY,
    WS_MSG_WINDOW_INFO,
    WS_MSG_EVENT,
    WS_MSG_VISIBILITY,       // a window became wholly covered, or seen again; until the first
                             // one a window counts as not visible
    WS_MSG_SURFACE_RELEASED, // the server reads this surface no more. It comes in order: after the
                             // REPLY of every message that shows the surface and was applied first
    WS_MSG_PRESENTED,        // a commit reached the display
    WS_MSG_DISPLAY_INFO,
    WS_MSG_DISPLAYS_CHANGED, // ask for the list again
    WS_MSG_WINDOW_CREATED,   // the window's number, and the ticket that gives it back
};

// Answers. Every message from a client has a serial that is not 0 and gets exactly one
// REPLY with it, sent before anything the message causes, except that
//   - a HELLO that is accepted gets WELCOME, a CREATE_WINDOW that succeeds gets
//     WINDOW_CREATED, and a QUERY_WINDOW that finds its window, of any client, gets
//     WINDOW_INFO, in place of the REPLY;
//   - LIST_WINDOWS and LIST_DISPLAYS get a REPLY whose value is the count, followed by
//     that many WINDOW_INFO or DISPLAY_INFO with the same serial.
// A COMMIT that succeeds is followed later by one PRESENTED. Refusals, besides WS_ERR_LIMIT
// and WS_ERR_NO_MEMORY:
//   CREATE_WINDOW, RESTORE_WINDOW, COMMIT: see ws_scene.h. RESTORE_WINDOW is WS_ERR_NOT_OWNER
//     when its ticket is not the one of this number and this process (ADR-590). A COMMIT that
//     names a surface never added or already removed is WS_ERR_NOT_FOUND, and one that gives
//     it another size than ADD_SURFACE did is WS_ERR_INVALID; both are found before the scene
//     is asked. Surface 0 takes a window's contents away and is always known. WS_ERR_LIMIT
//     while the client has WS_PRESENTED_MAX commits whose PRESENTED has not come.
//   QUERY_WINDOW: WS_ERR_NOT_FOUND.
//   LIST_WINDOWS, LIST_DISPLAYS: WS_ERR_LIMIT while an earlier list is not yet all sent, or too
//   much
//     of the lists of the user's other clients.
//   ADD_SURFACE: WS_ERR_INVALID for a bad size or row length, a number that is in use, or was
//     removed and is still shown, or memory that the host refuses; WS_ERR_LIMIT past
//     WS_SURFACES_MAX, or what the server has for the user or for all.
//   REMOVE_SURFACE: WS_ERR_NOT_FOUND. A surface still shown stays until its window drops it.
//     No SURFACE_RELEASED comes for a removed number.
//   SET_KEY_WINDOW: WS_ERR_NOT_FOUND, WS_ERR_NOT_OWNER.
//   SET_CURSOR: as COMMIT for the surface; WS_ERR_INVALID for a bad scale or hot spot, or a
//     side above WS_CURSOR_SIDE_MAX.
//   HELLO: WS_ERR_VERSION.
#define WS_PRESENTED_MAX 1024u

// How the pixels of a surface lie in its memory. The format is that of ws_composite.h.
struct ws_surface_info {
    uint32_t surface; // chosen by the client, not 0, and its own: other clients may use
                      // the same number for another surface
    uint32_t width;   // pixels, 1..WS_SURFACE_SIDE_MAX
    uint32_t height;
    uint32_t row_bytes; // a multiple of 4, at least width * 4, at most WS_ROW_BYTES_MAX
};
#define WS_SURFACE_SIDE_MAX 16384u
#define WS_ROW_BYTES_MAX 131072u // wider than macOS's 32768 (claim 32); ours
#define WS_SURFACES_MAX 12288u   // for one program: three for each of 4096 windows

enum ws_cursor_shape {
    WS_CURSOR_ARROW = 0, // drawn by the server; also before any SET_CURSOR
    WS_CURSOR_HIDDEN,
    WS_CURSOR_SURFACE, // in use until a SET_CURSOR without this surface is applied; setting
                       // the same surface again releases nothing
};
#define WS_CURSOR_SIDE_MAX 256u // points

struct ws_cursor {
    uint32_t shape;   // enum ws_cursor_shape; for the first two everything below is 0
    uint32_t surface; // with its size as added
    uint32_t scale;   // its pixels for one point, 1..4; divides both sides
    int32_t hot_x;    // the point of the picture that points: inside it, in points
    int32_t hot_y;
};

struct ws_window_info {
    ws_window_id window;
    ws_client_id client;
    uint32_t pid;          // of the owner, told to the server by the kernel
    struct ws_rect bounds; // all zero until the window was first ordered in (claim 17)
    int32_t level;
    float alpha;
    uint32_t flags; // enum ws_window_flags
    uint32_t on_screen;
};

struct ws_message {
    uint16_t type; // enum ws_message_type
    uint32_t serial;
    union {
        struct {
            uint16_t version_min;
            uint16_t version_max;
            uint32_t former_epoch;      // of the last WELCOME this client had, or 0
            ws_client_id former_client; // its number then, or 0. When former_epoch is the
                                        // server's own and it still has that client, with
                                        // the same pid and token, that one is disconnected
                                        // first. A claim that does not stand does nothing
            uint8_t former_token[WS_WIRE_TOKEN_SIZE]; // the token of that WELCOME, all
                                                      // zero when former_epoch is 0: the
                                                      // proof that the client that asks is
                                                      // the one the server greeted then
                                                      // (ADR-401)
        } hello;
        struct {
            uint16_t version;
            ws_client_id client;
            uint32_t epoch;                    // changes when the server restarts
            uint8_t token[WS_WIRE_TOKEN_SIZE]; // of this connection: unguessable, and
                                               // what a later HELLO presents back
        } welcome;
        struct {
            ws_window_id window;
        } window; // QUERY_WINDOW and SET_KEY_WINDOW
        struct {
            ws_window_id window;
            uint8_t ticket[WS_WIRE_TOKEN_SIZE]; // proves that the number was given to this
                                                // process (ADR-590). The program is not told it
        } ticket;                               // WINDOW_CREATED and RESTORE_WINDOW
        struct {
            uint32_t status; // enum ws_status
            uint32_t value;  // of a request that was done: the window after RESTORE, the
                             // surface after ADD, REMOVE or SET_CURSOR, the count after LIST.
                             // The index of the op at fault after a COMMIT that failed. Else 0
        } reply;
        struct ws_window_info info;
        struct ws_event event;
        struct {
            ws_window_id window;
            uint32_t visible;
        } visibility;
        struct {
            uint32_t surface;
        } surface; // REMOVE_SURFACE, SURFACE_RELEASED
        struct ws_surface_info add_surface;
        struct ws_cursor cursor; // SET_CURSOR
        struct {
            uint32_t all; // 0: windows on screen, front to back. 1: then the others too, by
                          // number
        } list;           // LIST_WINDOWS
        struct {
            uint32_t active; // 1 to become active, 0 to stop
        } activate;
        struct ws_display display;
        struct {
            uint32_t commit_serial;
            uint64_t time_ns;
        } presented;
        struct {
            uint32_t count;
            const uint8_t *bytes; // points into the decoded buffer
            size_t size;
        } commit;
    } u;
};

// Writes any message but COMMIT. CREATE_WINDOW, LIST_DISPLAYS and DISPLAYS_CHANGED are a
// header alone. Returns the length, or 0 when it does not fit or the message is not one that
// can be written, which includes all that ws_wire_decode would refuse.
size_t ws_wire_encode(const struct ws_message *message, void *buffer, size_t capacity);

// For bytes that ws_wire_decode called WS_ERR_VERSION: when they are a HELLO of another
// version, with its serial, writes the REPLY WS_ERR_VERSION in that version and returns its
// length. 0 for anything else.
size_t ws_wire_refuse_hello(const void *hello, size_t length, void *buffer, size_t capacity);

// Reads one whole message of exactly `length` bytes. For a COMMIT every op is checked
// here, so that ws_wire_next_op cannot fail later. A COMMIT's op bytes (`commit.bytes`,
// `commit.count` ops) point into `buffer`: they must stay private to the server and
// unchanged until all its ops are read, and the reader must read until ws_wire_next_op
// returns false and check that the number of ops read equals `commit.count` (a short read
// is an error, not a commit with fewer ops). `out` is written only on WS_OK. The checks,
// in this order:
//   fewer than 16 bytes: WS_ERR_TRUNCATED; the magic: WS_ERR_INVALID; the version:
//   WS_ERR_VERSION; a length field above WS_WIRE_MAX_MESSAGE: WS_ERR_LIMIT; above `length`:
//   WS_ERR_TRUNCATED; below it: WS_ERR_INVALID; more than WS_WIRE_MAX_OPS ops: WS_ERR_LIMIT;
//   everything else, such as an unknown type, a flag of 0 or 1 that is neither, or a HELLO
//   with version_min above version_max: WS_ERR_INVALID.
// An unknown op kind, ws_place or cursor shape is refused here. Not checked here: serial 0,
// sizes, ws_rect_valid, window flags, the scale and hot spot of a cursor, and whether numbers
// exist. A COMMIT with no ops is valid.
enum ws_status ws_wire_decode(const void *buffer, size_t length, struct ws_message *out);

// Reads the ops of a decoded commit in order. Start with *offset 0; false at the end.
bool ws_wire_next_op(const struct ws_message *commit, size_t *offset, struct ws_op *out);

// Writes a COMMIT: begin, add each op, end. After a failure `end` returns 0.
struct ws_commit_writer {
    uint8_t *buffer;
    size_t capacity;
    size_t length;
    uint32_t count;
    bool failed;
};
void ws_commit_begin(struct ws_commit_writer *writer, void *buffer, size_t capacity,
                     uint32_t serial);
bool ws_commit_add(struct ws_commit_writer *writer, const struct ws_op *op);
size_t ws_commit_end(struct ws_commit_writer *writer);

#endif
