<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Foundation exports

Parity target for `Foundation.framework` on x86_64 and arm64. The names below
are the ones the sources in `Frameworks/Foundation/src` define and
export; `Manifests/Foundation/Foundation.tbd` lists the same names for the
linker. `Tools/ci/foundation-exports.sh` fails when the two disagree, and also
checks the built dylib when a build directory is given.

Classes built by CoreFoundation (`__NSCFString`, `__NSCFNumber`,
`__NSCFBoolean`, `__NSCFConstantString`, `NSTaggedPointerString`, `NSException`,
`NSNull`) are exported by `CoreFoundation.framework`, not here.

## Both targets:

  `_NSLog` `_NSLogv` `_NSStringFromRange` `_NSRangeFromString`
  `_NSGetSizeAndAlignment`
  `_NSUnionRange` `_NSIntersectionRange` `_NSEqualPoints` `_NSEqualSizes`
  `_NSEqualRects` `_NSIsEmptyRect` `_NSPointInRect` `_NSInsetRect` `_NSOffsetRect`
  `_NSIntegralRect` `_NSUnionRect` `_NSZeroPoint` `_NSZeroSize` `_NSZeroRect`
  `_NSIntersectsRect` `_NSIntersectionRect` `_NSContainsRect` `_NSMouseInRect`
  `_NSDivideRect` `_NSIntegralRectWithOptions` `_NSEdgeInsetsEqual` `_NSEdgeInsetsZero`
  `_NSStringFromPoint` `_NSStringFromSize` `_NSStringFromRect` `_NSPointFromString`
  `_NSSizeFromString` `_NSRectFromString`
  `_NSCocoaErrorDomain` `_NSPOSIXErrorDomain` `_NSOSStatusErrorDomain` `_NSMachErrorDomain`
  `_NSUnderlyingErrorKey` `_NSLocalizedDescriptionKey` `_NSLocalizedFailureReasonErrorKey`
  `_NSLocalizedRecoverySuggestionErrorKey` `_NSLocalizedRecoveryOptionsErrorKey`
  `_NSRecoveryAttempterErrorKey` `_NSHelpAnchorErrorKey` `_NSFilePathErrorKey`
  `_NSStringEncodingErrorKey` `_NSDebugDescriptionErrorKey`
  `_NSGenericException` `_NSRangeException` `_NSInvalidArgumentException`
  `_NSInternalInconsistencyException` `_NSMallocException`
  `_NSObjectInaccessibleException` `_NSParseErrorException`
  `_NSFileHandleOperationException`
  `_OBJC_CLASS_$_NSString` `_OBJC_METACLASS_$_NSString`
  `_OBJC_CLASS_$_NSMutableString` `_OBJC_METACLASS_$_NSMutableString`
  `_OBJC_CLASS_$_NSNumber` `_OBJC_METACLASS_$_NSNumber`
  `_OBJC_CLASS_$_NSValue` `_OBJC_METACLASS_$_NSValue`
  `_OBJC_CLASS_$_NSConcreteValue` `_OBJC_METACLASS_$_NSConcreteValue`
  `_OBJC_CLASS_$_NSError` `_OBJC_METACLASS_$_NSError`
  `_OBJC_CLASS_$_NSAutoreleasePool` `_OBJC_METACLASS_$_NSAutoreleasePool`
  `_OBJC_CLASS_$_NSAssertionHandler` `_OBJC_METACLASS_$_NSAssertionHandler`
  `_NSDecimalAdd` `_NSDecimalCompact` `_NSDecimalCompare` `_NSDecimalCopy`
  `_NSDecimalDivide` `_NSDecimalMultiply` `_NSDecimalMultiplyByPowerOf10`
  `_NSDecimalNormalize` `_NSDecimalPower` `_NSDecimalRound` `_NSDecimalString`
  `_NSDecimalSubtract` `_NSDecimalNumberExactnessException`
  `_NSDecimalNumberOverflowException` `_NSDecimalNumberUnderflowException`
  `_NSDecimalNumberDivideByZeroException`
  `_OBJC_CLASS_$_NSUUID` `_OBJC_METACLASS_$_NSUUID`
  `_OBJC_CLASS_$_NSDecimalNumber` `_OBJC_METACLASS_$_NSDecimalNumber`
  `_OBJC_CLASS_$_NSDecimalNumberHandler` `_OBJC_METACLASS_$_NSDecimalNumberHandler`
  `_OBJC_CLASS_$_NSAffineTransform` `_OBJC_METACLASS_$_NSAffineTransform`
  `_OBJC_CLASS_$_NSIndexSet` `_OBJC_METACLASS_$_NSIndexSet`
  `_OBJC_CLASS_$_NSMutableIndexSet` `_OBJC_METACLASS_$_NSMutableIndexSet`
  `_OBJC_CLASS_$_NSIndexPath` `_OBJC_METACLASS_$_NSIndexPath`
  `_OBJC_CLASS_$_NSCountedSet` `_OBJC_METACLASS_$_NSCountedSet`
  `_NSAverageKeyValueOperator` `_NSClassFromString` `_NSCountKeyValueOperator`
  `_NSDistinctUnionOfArraysKeyValueOperator` `_NSDistinctUnionOfObjectsKeyValueOperator`
  `_NSDistinctUnionOfSetsKeyValueOperator` `_NSMaximumKeyValueOperator`
  `_NSMinimumKeyValueOperator` `_NSProtocolFromString` `_NSSelectorFromString`
  `_NSStringFromClass` `_NSStringFromProtocol` `_NSStringFromSelector`
  `_NSSumKeyValueOperator` `_NSTargetObjectUserInfoKey` `_NSUndefinedKeyException`
  `_NSUndoManagerCheckpointNotification` `_NSUndoManagerDidCloseUndoGroupNotification`
  `_NSUndoManagerDidOpenUndoGroupNotification` `_NSUndoManagerDidRedoChangeNotification`
  `_NSUndoManagerDidUndoChangeNotification` `_NSUndoManagerGroupIsDiscardableKey`
  `_NSUndoManagerWillCloseUndoGroupNotification`
  `_NSUndoManagerWillRedoChangeNotification` `_NSUndoManagerWillUndoChangeNotification`
  `_NSUnionOfArraysKeyValueOperator` `_NSUnionOfObjectsKeyValueOperator`
  `_NSUnionOfSetsKeyValueOperator` `_NSUnknownUserInfoKey`
  `_OBJC_CLASS_$_NSAutoContentAccessingProxy` `_OBJC_METACLASS_$_NSAutoContentAccessingProxy`
  `_OBJC_CLASS_$_NSConstantString` `_OBJC_METACLASS_$_NSConstantString`
  `_OBJC_CLASS_$_NSInvocation` `_OBJC_METACLASS_$_NSInvocation`
  `_OBJC_CLASS_$_NSMethodSignature` `_OBJC_METACLASS_$_NSMethodSignature`
  `_OBJC_CLASS_$_NSNotification` `_OBJC_METACLASS_$_NSNotification`
  `_OBJC_CLASS_$_NSNotificationCenter` `_OBJC_METACLASS_$_NSNotificationCenter`
  `_OBJC_CLASS_$_NSNotificationQueue` `_OBJC_METACLASS_$_NSNotificationQueue`
  `_OBJC_CLASS_$_NSOrderedCollectionChange` `_OBJC_METACLASS_$_NSOrderedCollectionChange`
  `_OBJC_CLASS_$_NSOrderedCollectionDifference` `_OBJC_METACLASS_$_NSOrderedCollectionDifference`
  `_OBJC_CLASS_$_NSProtocolChecker` `_OBJC_METACLASS_$_NSProtocolChecker`
  `_OBJC_CLASS_$_NSProxy` `_OBJC_METACLASS_$_NSProxy`
  `_OBJC_CLASS_$_NSPurgeableData` `_OBJC_METACLASS_$_NSPurgeableData`
  `_OBJC_CLASS_$_NSSimpleCString` `_OBJC_METACLASS_$_NSSimpleCString`
  `_OBJC_CLASS_$_NSUndoManager` `_OBJC_METACLASS_$_NSUndoManager`
