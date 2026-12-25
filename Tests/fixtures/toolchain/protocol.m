// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Objective-C that needs no runtime library: a protocol and a reference to its
// metadata, which the compiler emits into __DATA,__objc_protolist.

@protocol Fixture
- (int)answer;
@end

int fixture_has_protocol(void)
{
    return @protocol(Fixture) != 0;
}
