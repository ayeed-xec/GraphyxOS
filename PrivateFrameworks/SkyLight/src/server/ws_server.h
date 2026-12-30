// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The window server without its machine: it joins the scene, router, pacer, compositor and
// wire format, and reaches clients, surfaces and displays only through the callbacks
// below. A test gives it callbacks of its own; the real program gives it Mach messages,
// IOSurface and a display. One thread uses a server. No call blocks or reads a clock.

#ifndef WS_SERVER_H
#define WS_SERVER_H

#include "../shared/ws_wire.h"
#include "ws_composite.h"
#include "ws_router.h"

enum ws_send_result {
    WS_SEND_OK,
    WS_SEND_FULL, // not taken; ws_server_writable is called when there is room again
    WS_SEND_GONE, // the client is dead; ws_server_disconnect follows
};

// No callback may call back into the server. send may not be NULL: ws_server_create refuses a
// host without it, since the server has no other way to reach a client.
struct ws_server_host {
    void *context;
    enum ws_send_result (*send)(void *context, ws_client_id client, const void *bytes,
                                size_t length);
    // Makes the memory that came with an ADD_SURFACE readable and says where it is. Called
    // only from within the ws_server_receive of that message, for which the host keeps the
    // right that came with it; a right that is not mapped when ws_server_receive returns is
    // dropped by the host. The host checks that the memory holds height * row_bytes; false
    // refuses the surface.
    bool (*map_surface)(void *context, ws_client_id client, const struct ws_surface_info *info,
                        struct ws_image *out);
    void (*unmap_surface)(void *context, ws_client_id client, uint32_t surface);
    // The buffer to draw the next frame of a display into. `age` is how many frames ago
    // its contents were shown: 1 for the last frame, 0 when they are not known. false:
    // none is free, and the server tries again at the next refresh. Every buffer given is
    // followed by one end_frame.
    bool (*begin_frame)(void *context, uint32_t display, struct ws_image *out, uint32_t *age);
    // The buffer is ready to be shown at `vsync_ns`; `drawn` is what changed in it, in global
    // points. vsync_ns 0: drawing failed, the buffer is not to be shown, and its contents are
    // not known.
    void (*end_frame)(void *context, uint32_t display, uint64_t vsync_ns,
                      const struct ws_region *drawn);
};

struct ws_server_config {
    uint32_t epoch;      // 1..WS_EPOCH_MAX, another one after each restart
    uint32_t background; // 0xFFRRGGBB, where no window is
    uint64_t budget_ns;  // see ws_pacer.h; for a display where it is more than half the
                         // refresh time, half of that is used
    // Draws the connection token (ADR-401): 32 unguessable bytes for an epoch and a client
    // number, the same bytes for the same pair across this server's restarts, so that a
    // client can prove a number was given to it and a restarted server can check that
    // without any memory of it. Services/WindowServer keys it with libcommonCrypto from the
    // epoch file, which only the _windowserver user reads; a host test gives a plain
    // function of the pair. NULL: ws_server_create fails with WS_ERR_INVALID.
    void (*token)(void *context, uint32_t epoch, ws_client_id client,
                  uint8_t out[WS_WIRE_TOKEN_SIZE]);
    struct ws_router_config router;
};

struct ws_server; // opaque

struct ws_server *ws_server_create(const struct ws_server_config *config,
                                   const struct ws_server_host *host);
void ws_server_destroy(struct ws_server *server); // unmaps every surface

// Up to WS_DISPLAYS_MAX displays, the main one first; none is allowed. Tells every client that
// they changed. WS_ERR_INVALID, with the old ones kept, for an id of 0 or used twice, a scale
// outside 1..4, bounds that are empty or fail ws_rect_valid, a refresh of 0, a first one
// that is not at 0, 0, or places so far apart that the bounds of all fail ws_rect_valid.
enum ws_status ws_server_set_displays(struct ws_server *server, const struct ws_display *displays,
                                      size_t count, uint64_t now);

// `pid` comes from the kernel (the audit token of the first message), never from the
// client. Client numbers are not used again. A client may do nothing before its HELLO.
enum ws_status ws_server_connect(struct ws_server *server, uint32_t pid, ws_client_id *out);

// The HELLO's claim of a former connection is checked, never believed (ADR-401, ADR-402): a
// claim on an earlier epoch stands when `token` gives exactly the former_token bytes for
// that epoch and client number, a claim on this epoch when that client is still here with
// the same pid and its WELCOME token. What stands, gives the old numbers back to
// RESTORE_WINDOW; anything else is a new connection: new numbers, nothing restored.

// The client is gone: its windows, surfaces, events, capture and focus go, and its numbers
// are not handed out again in this epoch (ADR-402). When a HELLO names a former client of
// this epoch, with the same pid and that client's WELCOME token, that is still here, the
// server does this for that one by itself, and `send` is not called for it again; a call for
// a client that is gone does nothing. When the active client goes or gives up being it, the client
// of the front window on screen at level 0 that is not its own becomes active, or nobody. ACTIVATE
// with 0 from a client that is not active changes nothing. That is our choice; macOS's rule is not
// known.
void ws_server_disconnect(struct ws_server *server, ws_client_id client, uint64_t now);

// One message from a client. WS_OK also when the request was refused, for then the client
// has its REPLY. Anything else means the bytes were no message, or the client broke the
// protocol (a second HELLO, anything before it, a server's message, serial 0, more than
// WS_SERVER_OPEN_REQUESTS_MAX open requests), and the caller must disconnect it. A request is
// open until `send` has taken all of its answer. Memory for the answer is taken before
// anything is done, so a change is never made without its REPLY. A COMMIT's bytes must be
// private to the server and unchanged until all its ops are read (no other thread may see
// or change that memory), and the server must read the ops to the end and check that the
// number read equals the commit's count before it applies any of them.
#define WS_SERVER_OPEN_REQUESTS_MAX 1024u
// CREATE_WINDOW past this many in one connection is WS_ERR_LIMIT. RESTORE_WINDOW does not count.
#define WS_SERVER_CREATED_WINDOWS_MAX 1048576u
enum ws_status ws_server_receive(struct ws_server *server, ws_client_id client, const void *bytes,
                                 size_t length, uint64_t now);

// There is room again. First go the waiting answers and notices, in the order they were made,
// then the events; an event that `send` refused is kept and goes first of these. Of
// VISIBILITY only the last for each window waits, of SURFACE_RELEASED the last for each
// surface, of DISPLAYS_CHANGED one.
void ws_server_writable(struct ws_server *server, ws_client_id client);

enum ws_status ws_server_input(struct ws_server *server, const struct ws_input *input);

// A refresh of a display at `vsync_ns`. `shown` is the vsync_ns that end_frame was given for
// the frame that is now on the glass, or 0 when no new one came. On the main display this
// makes PRESENTED, with vsync_ns, the commits in frames up to `shown` and those before
// `vsync_ns` that changed no pixel of it. When the main display changes they go by the new
// one, and with no display they are PRESENTED at once, with the call's `now` as the time.
void ws_server_vsync(struct ws_server *server, uint32_t display, uint64_t vsync_ns, uint64_t shown);
// While this is true the host must report every refresh of the display.
bool ws_server_wants_vsync(const struct ws_server *server, uint32_t display);

// When to call ws_server_compose: 0 for no need.
uint64_t ws_server_wake_time(const struct ws_server *server);

// Draws every display whose time has come. On failure the damage is kept and drawn at a later
// refresh, and the other displays are still drawn; the first failure is returned.
enum ws_status ws_server_compose(struct ws_server *server, uint64_t now);

#endif
