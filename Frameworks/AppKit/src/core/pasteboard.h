/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

// What one pasteboard holds, without objects and without a server (ADR-999): a change
// count, and items that each have data for an ordered list of types. NSPasteboard is
// written on top of it. This is the store inside the process, for a pasteboard with a
// unique name that one program made for itself; the pasteboard daemon will keep the same
// structure for the shared ones. Types are opaque byte strings to this code (AppKit gives
// uniform type identifiers in UTF-8) and are compared byte for byte.
// No global state, no clock, no input or output, no system header beyond C11's. It does
// not lock: the caller does. Every allocation may fail, and then the function reports it
// and leaves the pasteboard exactly as it was.
// When two refusals apply, STALE is the answer. A writer that is refused changes nothing
// and leaves every pointer given out before valid. Out-pointers may be NULL.

#ifndef APPKIT_CORE_PASTEBOARD_H
#define APPKIT_CORE_PASTEBOARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum pasteboard_status {
    PASTEBOARD_OK = 0,
    PASTEBOARD_NO_MEMORY,
    PASTEBOARD_INVALID,   // a NULL or empty type, an item index past the end, a limit passed
    PASTEBOARD_NOT_FOUND, // the item has no such type
    PASTEBOARD_STALE,     // the writer's change count is not the current one
};

#define PASTEBOARD_ITEMS_MAX 65536u      // items on one pasteboard
#define PASTEBOARD_TYPES_MAX 1024u       // types of one item
#define PASTEBOARD_TYPE_LENGTH_MAX 1024u // bytes of one type name

// The store does not limit the bytes of data it holds: it takes what its caller gives it, and
// answers PASTEBOARD_NO_MEMORY when memory ends. The limit on the total size belongs to the
// owner of the store. The pasteboard server holds data of programs it does not trust, so it
// must check each client's total against its own limit before it calls into the store.

struct pasteboard; // opaque

// A new pasteboard is empty and its change count is 0.
struct pasteboard *pasteboard_create(void);             // NULL: no memory
void pasteboard_destroy(struct pasteboard *pasteboard); // NULL is allowed

// The count goes up by one with every pasteboard_clear and never otherwise, so a reader
// that remembers it knows whether the contents are still the ones it saw.
int64_t pasteboard_change_count(const struct pasteboard *pasteboard);

// Removes every item and gives the new change count. This is how a writer takes the
// pasteboard: what it adds afterwards it adds with this count. Cannot fail.
int64_t pasteboard_clear(struct pasteboard *pasteboard);

// Adds an empty item at the end, for the writer that holds `change_count`; STALE when
// somebody cleared the pasteboard since. *index gets its place, counted from 0.
enum pasteboard_status pasteboard_add_item(struct pasteboard *pasteboard, int64_t change_count,
                                           size_t *index);

// Gives an item data for a type, copied. A type the item has already keeps its place in the
// item's order and gets the new data; a new type goes to the end. `length` 0 is allowed and
// is data (an empty string), with `bytes` then ignored; `bytes` NULL with a length is
// INVALID. STALE as above.
enum pasteboard_status pasteboard_set_data(struct pasteboard *pasteboard, int64_t change_count,
                                           size_t item, const char *type, size_t type_length,
                                           const void *bytes, size_t length);

// Says that the item will have data for the type when somebody asks: the type is listed,
// and pasteboard_data gives `promised` until pasteboard_set_data brings the data. A type
// that has data already loses it and is promised again. STALE as above.
enum pasteboard_status pasteboard_promise(struct pasteboard *pasteboard, int64_t change_count,
                                          size_t item, const char *type, size_t type_length);

size_t pasteboard_item_count(const struct pasteboard *pasteboard);

// The item's types in its order. NULL past the end, and for an item past the end. The
// bytes are valid until the pasteboard is next changed and are not terminated.
size_t pasteboard_item_type_count(const struct pasteboard *pasteboard, size_t item);
const char *pasteboard_item_type(const struct pasteboard *pasteboard, size_t item, size_t index,
                                 size_t *type_length);

// The types of the whole pasteboard: each type once, in the order in which a walk over the
// items and their types first meets it. Same validity as above.
size_t pasteboard_type_count(const struct pasteboard *pasteboard);
const char *pasteboard_type(const struct pasteboard *pasteboard, size_t index, size_t *type_length);

// An item's data for a type. OK with *promised false: *bytes and *length are the data
// (*bytes may be NULL when *length is 0), valid until the pasteboard is next changed. OK
// with *promised true: the owner must be asked; *bytes is NULL and *length 0. NOT_FOUND:
// the item has no such type. INVALID: no such item, or a NULL or empty type.
enum pasteboard_status pasteboard_data(const struct pasteboard *pasteboard, size_t item,
                                       const char *type, size_t type_length, const void **bytes,
                                       size_t *length, bool *promised);

// The first item, in order, that has the type, promised or not; false when none has.
bool pasteboard_first_item_with_type(const struct pasteboard *pasteboard, const char *type,
                                     size_t type_length, size_t *item);

#endif
