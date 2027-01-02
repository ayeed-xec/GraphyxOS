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
    WS_SEND_GONE, // the client is dead; the host calls ws_server_disconnect soon
};

// No callback may call back into the server, but during_frame as it says. None may be NULL, but
// during_frame.
//
// The server calls `send` by itself, from within any of the calls below that made something to
// send, also in ws_server_receive. After WS_SEND_FULL it calls it for that client only again
// from ws_server_writable; after WS_SEND_GONE never.
struct ws_server_host {
    void *context;
    enum ws_send_result (*send)(void *context, ws_client_id client, const void *bytes,
                                size_t length);
    // The server disconnected the client by itself, because a HELLO took its place, and forgot it
    // before this call. What the host has of that connection it must let go soon: it counts against
    // no limit any more.
    void (*replaced)(void *context, ws_client_id client);
    // Makes the memory that came with an ADD_SURFACE readable and says where it is. Called
    // only from within the ws_server_receive of that message, for which the host keeps the
    // right that came with it; a right that is not mapped when ws_server_receive returns is
    // dropped by the host. The host checks that the memory holds height * row_bytes; false
    // refuses the surface. The server counts surfaces and not their bytes, up to WS_SURFACES_MAX
    // for a program, WS_SERVER_USER_SURFACES_MAX for a user and WS_SERVER_SURFACES_MAX in all: the
    // host must keep the bytes mapped for one program, over all its connections,
    // under a limit of its own, and refuse the surface that goes past it.
    bool (*map_surface)(void *context, ws_client_id client, const struct ws_surface_info *info,
                        struct ws_image *out);
    void (*unmap_surface)(void *context, ws_client_id client, uint32_t surface);
    // The buffer to draw the next frame of a display into. `age` is how many frames ago it was
    // given to end_frame: 1 for the last frame, 0 when its contents are not known; frames that
    // failed do not count. false: none is free, and the server tries again at the next refresh
    // by itself. Every buffer given is followed by one end_frame, and only those are.
    bool (*begin_frame)(void *context, uint32_t display, struct ws_image *out, uint32_t *age);
    // The buffer is ready to be shown at `vsync_ns`, which is also the frame's name: for one
    // display each is later than the last (ADR-592). `drawn` is what was drawn in it, in global
    // points and within the display. vsync_ns 0: drawing failed, the buffer is not to be shown,
    // its contents are not known, and `drawn` is empty.
    void (*end_frame)(void *context, uint32_t display, uint64_t vsync_ns,
                      const struct ws_region *drawn);
    // Called again and again while a frame is made, also before begin_frame, every few ms, so that
    // an input does not wait for a frame that takes long. It may call ws_server_input with inputs
    // that have come, and nothing else of the server: until the frame is done every other call that
    // changes something does nothing, and returns WS_ERR_INVALID if it returns a status. The frame
    // shows what was before the inputs.
    void (*during_frame)(void *context);
};

struct ws_server_config {
    uint32_t epoch;      // 1..WS_EPOCH_MAX, another one after each restart
    uint32_t background; // 0xFFRRGGBB, where no window is
    uint64_t budget_ns;  // see ws_pacer.h; for a display where it is 0 or more than half the
                         // refresh time, half of that is used
    // Seals a few bytes (ADR-590): 32 bytes nobody can guess, the same ones for the same input
    // across this server's restarts, so that a client can prove that something was given to it
    // and a restarted server can check that without any memory of it. Services/WindowServer
    // computes HMAC-SHA-256 under the key in the epoch file, which only the _windowserver user
    // reads, and makes a new key when the epochs start again at 1; a host test gives a plain
    // function. The input is made by the server and begins with a byte that names its kind:
    //   1, u32 epoch, u32 client, u32 pid, u32 version    the token of a connection
    //   2, u32 window, u32 pid, u32 version               the ticket of a window
    //   3                                                 the round of the book
    // with the numbers little-endian. `context` is the host's. It may not be NULL.
    void (*seal)(void *context, const uint8_t *bytes, size_t length,
                 uint8_t out[WS_WIRE_TOKEN_SIZE]);
    // sizeof(struct ws_book) bytes that the next server gets as this one leaves them, whenever and
    // however it ends, so that windows of different programs keep their order (ADR-666). Anything
    // may be in them at first. They must outlive the server. NULL: after a restart, the windows of
    // who comes back last are in front.
    void *book;
    struct ws_router_config router;
};

struct ws_server; // opaque

// NULL when there is no memory, a callback is NULL, or the epoch is wrong.
struct ws_server *ws_server_create(const struct ws_server_config *config,
                                   const struct ws_server_host *host);
void ws_server_destroy(struct ws_server *server); // unmaps every surface

// Up to WS_DISPLAYS_MAX displays, the main one first; none is allowed. Tells every client that
// they changed. A display with the same id, bounds, scale and refresh as before keeps its pace.
// Everything is drawn again. Any failure leaves the old ones. WS_ERR_INVALID, with the old ones
// kept, for an id of 0 or used twice, a scale outside 1..4, bounds that are empty or fail
// ws_rect_valid, a refresh of 0, a first one that is not at 0, 0, or places so far apart that the
// bounds of all fail ws_rect_valid.
enum ws_status ws_server_set_displays(struct ws_server *server, const struct ws_display *displays,
                                      size_t count, uint64_t now);

// Who a program is, from the kernel's audit token of the first message and never from the client.
// The pid and its version are the program: the version is another one after each fork and exec, so
// a pid that is used again is another program. The user is as of that message.
struct ws_program_id {
    uint32_t pid;
    uint32_t version;
    uint32_t user; // effective
};

// A client may do nothing before its HELLO. WS_ERR_LIMIT when the program has
// WS_SERVER_PROGRAM_CONNECTIONS_MAX connections, its user WS_SERVER_USER_CONNECTIONS_MAX, or the
// server WS_SERVER_CONNECTIONS_MAX. A client number is not used again until all the others were.
#define WS_SERVER_CONNECTIONS_MAX 4096u
#define WS_SERVER_USER_CONNECTIONS_MAX 3072u // so one user cannot keep the others out
#define WS_SERVER_PROGRAM_CONNECTIONS_MAX 8u
enum ws_status ws_server_connect(struct ws_server *server, struct ws_program_id program,
                                 ws_client_id *out);

// The client is gone: its windows, surfaces, events, capture and focus go. When a HELLO names a
// client of this epoch that is still here, of the same program and with that client's WELCOME
// token, the server does this for that one by itself; it never sends to a client that is gone, and
// a call for one does nothing. A HELLO whose claim does not stand is that of a new client. What
// gives a window number back is its ticket alone, in RESTORE_WINDOW (ADR-590). When the active
// client goes or gives up being it, the client of the front window on screen at level 0 that is not
// its own becomes active, or nobody. ACTIVATE with 0 from a client that is not active changes
// nothing. That is our choice; macOS's rule is not known.
void ws_server_disconnect(struct ws_server *server, ws_client_id client, uint64_t now);

// One message from a client. WS_OK also when the request was refused, for then the client
// has its REPLY. Anything else means the bytes were no message, or the client broke the
// protocol (a second HELLO, anything before it or after a refused one, a server's message,
// serial 0, more than WS_SERVER_OPEN_REQUESTS_MAX open requests), or, with WS_ERR_NO_MEMORY,
// that not even a refusal could be answered. Then nothing was done, and the caller must
// disconnect it. A HELLO of another version is WS_OK and gets its REPLY.
// A request is open until `send` has taken all of its answer. Memory for the answer is taken
// before anything is done, so a change is never made without its REPLY. A COMMIT's bytes must be
// private to the server and unchanged until all its ops are read (no other thread may see
// or change that memory), and the server must read the ops to the end and check that the
// number read equals the commit's count before it applies any of them.
// One message takes a bounded time, up to about 15 ms for a COMMIT that destroys WS_WIRE_MAX_OPS
// windows, refused or not. New contents for a window, its bounds, opacity and flags cost the same
// whatever other clients have. What changes the order of the windows costs something for each one
// on screen, and a frame does; the limits below bound how many there are. But nothing here bounds
// how many messages a client sends. So the host takes one message of each client in turn, and
// between two of them looks for input and for ws_server_wake_time.
#define WS_SERVER_OPEN_REQUESTS_MAX 1024u
// CREATE_WINDOW past this many by one program in this epoch, over all its connections, is
// WS_ERR_LIMIT; RESTORE_WINDOW does not count (ADR-403, ADR-591). Both are WS_ERR_LIMIT when the
// program has WS_SCENE_MAX_WINDOWS_PER_CLIENT windows over all its connections, its user
// WS_SERVER_USER_WINDOWS_MAX or the server WS_SERVER_WINDOWS_MAX. ADD_SURFACE is WS_ERR_LIMIT past
// the numbers of map_surface, two for each of those windows. LIST_WINDOWS is WS_ERR_LIMIT when what
// other lists of the user have not sent yet and this one are more than WS_SERVER_USER_LISTED_MAX
// windows; one list alone never is. One user alone never reaches what is for all (ADR-659).
#define WS_SERVER_CREATED_WINDOWS_MAX 1048576u
#define WS_SERVER_USER_WINDOWS_MAX 12288u
#define WS_SERVER_WINDOWS_MAX 16384u
#define WS_SERVER_USER_SURFACES_MAX 24576u
#define WS_SERVER_SURFACES_MAX 32768u
#define WS_SERVER_USER_LISTED_MAX 262144u
enum ws_status ws_server_receive(struct ws_server *server, ws_client_id client, const void *bytes,
                                 size_t length, uint64_t now);

// There is room again. First go the waiting answers and notices, in the order they were made,
// then the events; an event that `send` refused is kept and goes first of these. Of
// VISIBILITY only the last for each window waits, of SURFACE_RELEASED the last for each
// surface, of DISPLAYS_CHANGED one; a newer one goes to the end of the order.
void ws_server_writable(struct ws_server *server, ws_client_id client);

// One input. WS_ERR_INVALID and WS_ERR_NO_MEMORY as ws_router_input, with nothing done.
enum ws_status ws_server_input(struct ws_server *server, const struct ws_input *input);

// A refresh of a display at `vsync_ns`. `shown` is the vsync_ns that end_frame was given for
// the frame that is now on the glass, or 0 when no new one came; every frame taken by
// end_frame must be reported so, or a later one. On the main display this makes PRESENTED, with
// vsync_ns as the time, the commits in frames up to `shown` and those applied before `vsync_ns`
// that changed no pixel of it. A commit is in the first frame composed after it. When the main
// display changes they go by the new one, and with no display they are PRESENTED at once, with
// the call's `now` as the time (ADR-592).
void ws_server_vsync(struct ws_server *server, uint32_t display, uint64_t vsync_ns, uint64_t shown);
// While this is true the host must report every refresh of the display: something waits to be
// drawn or, on the main one, a commit waits to be PRESENTED.
bool ws_server_wants_vsync(const struct ws_server *server, uint32_t display);

// When to call ws_server_compose: 0 for no need.
uint64_t ws_server_wake_time(const struct ws_server *server);

// How many more windows this epoch has numbers for. A host whose server is started again when it
// ends lets it end when WS_SERVER_CREATED_WINDOWS_MAX are not left: the next one has all numbers,
// and no program loses a window by it.
uint32_t ws_server_numbers_left(const struct ws_server *server);

// Draws every display whose time has come, and tells the clients which of their windows are seen.
// In one frame the see-through layers of one program, those not opaque and shadows, take at most
// WS_SERVER_GLASS_MAX times what one window of the display's size takes whose surface has as many
// pixels, as ws_layer_cost counts it, from its front window back. Contents that would go
// past it are not drawn, nor the window's shadow then; a shadow that would is left out alone
// (ADR-595). Opaque layers cost at most the display, however they lie (ADR-596). On failure, or
// without a free buffer, the damage is kept and the display's next refresh is asked for, and the
// other displays are still drawn; the first failure is returned.
#define WS_SERVER_GLASS_MAX 16u
enum ws_status ws_server_compose(struct ws_server *server, uint64_t now);

#endif
