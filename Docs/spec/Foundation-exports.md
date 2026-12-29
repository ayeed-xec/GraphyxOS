<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Foundation exports

Parity target for `Foundation.framework` on x86_64 and arm64 (F1a). The names
below are the ones the F1a sources in `Frameworks/Foundation/src` define and
export; `Manifests/Foundation/Foundation.tbd` lists the same names for the
linker. `Tools/ci/foundation-exports.sh` fails when the two disagree, and also
checks the built dylib when a build directory is given.

Classes built by CoreFoundation (`__NSCFString`, `__NSCFNumber`,
`__NSCFBoolean`, `__NSCFConstantString`, `NSTaggedPointerString`, `NSException`,
`NSNull`) are exported by `CoreFoundation.framework`, not here.

## Both targets:

  `_NSLog` `_NSLogv` `_NSStringFromRange` `_NSRangeFromString`
  `_NSCocoaErrorDomain` `_NSPOSIXErrorDomain` `_NSOSStatusErrorDomain` `_NSMachErrorDomain`
  `_NSUnderlyingErrorKey` `_NSLocalizedDescriptionKey` `_NSLocalizedFailureReasonErrorKey`
  `_NSLocalizedRecoverySuggestionErrorKey` `_NSLocalizedRecoveryOptionsErrorKey`
  `_NSRecoveryAttempterErrorKey` `_NSHelpAnchorErrorKey` `_NSFilePathErrorKey`
  `_NSStringEncodingErrorKey` `_NSDebugDescriptionErrorKey`
  `_NSGenericException` `_NSRangeException` `_NSInvalidArgumentException`
  `_NSInternalInconsistencyException` `_NSMallocException`
  `_NSObjectInaccessibleException` `_NSUnderflowException` `_NSParseErrorException`
  `_NSFileHandleOperationException`
  `_OBJC_CLASS_$_NSString` `_OBJC_METACLASS_$_NSString`
  `_OBJC_CLASS_$_NSMutableString` `_OBJC_METACLASS_$_NSMutableString`
  `_OBJC_CLASS_$_NSNumber` `_OBJC_METACLASS_$_NSNumber`
  `_OBJC_CLASS_$_NSConstantIntegerNumber` `_OBJC_METACLASS_$_NSConstantIntegerNumber`
  `_OBJC_CLASS_$_NSConstantFloatNumber` `_OBJC_METACLASS_$_NSConstantFloatNumber`
  `_OBJC_CLASS_$_NSConstantDoubleNumber` `_OBJC_METACLASS_$_NSConstantDoubleNumber`
  `_OBJC_CLASS_$_NSValue` `_OBJC_METACLASS_$_NSValue`
  `_OBJC_CLASS_$_NSConcreteValue` `_OBJC_METACLASS_$_NSConcreteValue`
  `_OBJC_CLASS_$_NSError` `_OBJC_METACLASS_$_NSError`
  `_OBJC_CLASS_$_NSAutoreleasePool` `_OBJC_METACLASS_$_NSAutoreleasePool`
  `_OBJC_CLASS_$_NSAssertionHandler` `_OBJC_METACLASS_$_NSAssertionHandler`
