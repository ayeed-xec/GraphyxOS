<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Parity: Foundation

Generation: 27.x index snapshot 2026-12-30

Demand counts nodes of Apple's public documentation index by type. Supply counts the `@interface` and `@protocol` declarations in our headers under the component's `include/` and in the pristine seed its manifest names. Names and counts only.

## Demand

| type | count |
| --- | ---: |
| class | 637 |
| protocol | 142 |
| method | 8533 |
| property | 20590 |
| struct | 1122 |
| enum | 701 |
| typealias | 629 |
| article | 84 |
| associatedtype | 20 |
| case | 3552 |
| collection | 482 |
| func | 394 |
| groupMarker | 9281 |
| init | 2078 |
| macro | 258 |
| module | 2 |
| op | 126 |
| sampleCode | 15 |
| subscript | 142 |
| symbol | 108 |
| var | 2606 |
| total | 51502 |

## Supply

| declaration | count |
| --- | ---: |
| class | 25 |
| protocol | 3 |
| total | 28 |

## Gap

| kind | demand | supply | gap |
| --- | ---: | ---: | ---: |
| class | 637 | 25 | 612 |
| protocol | 142 | 3 | 139 |

## Supplied names

class: NSArray NSAssertionHandler NSAutoreleasePool NSCountedSet NSData NSDictionary NSEnumerator NSError NSException NSIndexPath NSIndexSet NSMutableArray NSMutableData NSMutableDictionary NSMutableIndexSet NSMutableOrderedSet NSMutableSet NSMutableString NSNull NSNumber NSObject NSOrderedSet NSSet NSString NSValue
protocol: NSCopying NSFastEnumeration NSMutableCopying
