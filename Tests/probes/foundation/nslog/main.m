// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Records the exact stderr line that Foundation's NSLog writes on macOS.
// The line is between the two nslog-begin/nslog-end markers in the results file.

#import <Foundation/Foundation.h>
#include <stdio.h>

#include "../../probe.h"

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    fprintf(stderr, "nslog-begin\n");
    fflush(stderr);
    NSLog(@"graphyx-nslog %d", 42);
    fflush(stderr);
    fprintf(stderr, "nslog-end\n");
    fflush(stderr);
    probe_note("line", "the exact NSLog stderr line is between nslog-begin and nslog-end");
    return 0;
}
