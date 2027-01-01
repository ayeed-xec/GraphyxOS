<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreGraphics 26.5: the exported names

The C names that `CoreGraphics.framework` has to export, by public header and by the phase of
`Docs/design/COREGRAPHICS.md` that implements them. A name is exported from its phase on and
not before (ADR-900); `Tests/userland/CoreGraphics` compares the built library with this file.

Where the list comes from: Apple's public documentation of Core Graphics (D1 of
`Docs/spec/CoreGraphics.md`), header by header, and the probe `coregraphics/library` (M2 there),
which printed the 862 names that a header of the 26.5 SDK declares and macOS 26.3 exports. All of
them are below. `CGImageCreateWithEDRHeadroom` is documented and was not among them.

863 names of macOS: 272 in phase 1, 22 in phase 2, 10 in phase 3, 13 in phase 4, 3 in phase 5, 78 in
phase 6, 55 in phase 7, 145 in phase 8, 9 in phase 10, 221 in phase 11 and 35 not placed yet.
Functions that the headers define inline (`CGPointMake`, `CGSizeMake`, `CGVectorMake`,
`CGRectMake`) are not exports and are not listed.

A mark after a name says which program of the census imports it: K for Keynote 14.4
(`Docs/spec/census/com-apple-iwork-keynote-demand.md`, which lists the first 200 of its 343),
G for the Gemini app (`com-google-geminimacos-demand.md`). Of the 260 C names those two files
show, 258 are below.

## Names that programs import and the documentation does not have

- `CGEventGetWindowLocation`, `CGEventSetWindowLocation` (G). They are declared in no public
  header. They are exported in phase 11 with the meaning their names and their use in open
  source programs show, once a probe has recorded what they return.
- The Swift names of the module `CoreGraphics` (38 in G, such as
  `CGMutablePath.addRoundedRect(in:cornerWidth:cornerHeight:transform:)` and
  `CGPath.union(_:using:)`): phase 12.
- Names beginning `CGS` and `SLS` that Firefox calls (`Docs/spec/census/firefox-seed.md`) are
  SkyLight's and are in `Docs/spec/windowserver.md`.

## Measured names that are not placed yet

The probe found these 35 names, which a header of the SDK declares and the documentation that was
read for the list does not show. Each moves to its header's section, with its declaration, in the
phase that implements it; the host suite compares those sections with our headers.

Functions: `CGColorSpaceCopyBaseColorSpace`, `CGContextSynchronizeAttributes`,
`CGEXRToneMappingGammaGetDefaultOptions`, `CGRenderingBufferLockBytePtr`,
`CGRenderingBufferProviderCreate`, `CGRenderingBufferProviderCreateWithCFData`,
`CGRenderingBufferProviderGetSize`, `CGRenderingBufferProviderGetTypeID`,
`CGRenderingBufferUnlockBytePtr`, `CGShadingGetContentHeadroom`.

Data: `kCGAdaptiveMaximumBitDepth`, `kCGColorSpaceDisplayP3_PQ_EOTF`, `kCGColorSpaceExtendedRange`,
`kCGColorSpaceITUR_2020_HLG`, `kCGColorSpaceITUR_2020_PQ`, `kCGColorSpaceITUR_2020_PQ_EOTF`,
`kCGContentAverageLightLevel`, `kCGContentAverageLightLevelNits`,
`kCGDefaultHDRImageContentHeadroom`, `kCGDynamicRangeConstrained`, `kCGDynamicRangeHigh`,
`kCGDynamicRangeStandard`, `kCGEXRToneMappingGammaDefog`, `kCGEXRToneMappingGammaExposure`,
`kCGEXRToneMappingGammaKneeHigh`, `kCGEXRToneMappingGammaKneeLow`, `kCGPDFTagPropertyActualText`,
`kCGPDFTagPropertyAlternativeText`, `kCGPDFTagPropertyLanguageText`, `kCGPDFTagPropertyTitleText`,
`kCGPreferredDynamicRange`, `kCGSkipBoostToHDR`, `kCGUse100nitsHLGOOTF`,
`kCGUseBT1886ForCoreVideoGamma`, `kCGUseLegacyHDREcosystem`.

## By header

### `CGGeometry.h` — phase 1

Functions: `CGRectGetMinX`, `CGRectGetMidX`, `CGRectGetMaxX`, `CGRectGetMinY`, `CGRectGetMidY`,
`CGRectGetMaxY`, `CGRectGetWidth`, `CGRectGetHeight`, `CGPointEqualToPoint`, `CGSizeEqualToSize`,
`CGRectEqualToRect`, `CGRectStandardize`, `CGRectIsEmpty`, `CGRectIsNull`, `CGRectIsInfinite`,
`CGRectInset`, `CGRectIntegral`, `CGRectUnion`, `CGRectIntersection`, `CGRectOffset`,
`CGRectDivide`, `CGRectContainsPoint`, `CGRectContainsRect`, `CGRectIntersectsRect`,
`CGPointCreateDictionaryRepresentation`, `CGSizeCreateDictionaryRepresentation`,
`CGRectCreateDictionaryRepresentation`, `CGPointMakeWithDictionaryRepresentation`,
`CGSizeMakeWithDictionaryRepresentation`, `CGRectMakeWithDictionaryRepresentation`.

Data: `CGPointZero`, `CGSizeZero`, `CGRectZero`, `CGRectNull`, `CGRectInfinite`.


### `CGAffineTransform.h` — phase 1

Functions: `CGAffineTransformMake`, `CGAffineTransformMakeTranslation` (GK),
`CGAffineTransformMakeScale` (GK), `CGAffineTransformMakeRotation` (GK),
`CGAffineTransformIsIdentity` (GK), `CGAffineTransformTranslate` (GK), `CGAffineTransformScale`
(GK), `CGAffineTransformRotate` (GK), `CGAffineTransformInvert` (GK), `CGAffineTransformConcat`
(GK), `CGAffineTransformEqualToTransform` (K), `CGPointApplyAffineTransform`,
`CGSizeApplyAffineTransform`, `CGRectApplyAffineTransform`, `CGAffineTransformDecompose`,
`CGAffineTransformMakeWithComponents`.

Data: `CGAffineTransformIdentity` (GK).


### `CGColorSpace.h` — phase 1

Functions: `CGColorSpaceGetTypeID`, `CGColorSpaceRetain` (K), `CGColorSpaceRelease` (GK),
`CGColorSpaceCreateDeviceGray` (GK), `CGColorSpaceCreateDeviceRGB` (GK),
`CGColorSpaceCreateDeviceCMYK` (K), `CGColorSpaceCreateWithName` (GK), `CGColorSpaceGetName` (K),
`CGColorSpaceCopyName`, `CGColorSpaceGetModel` (GK), `CGColorSpaceGetNumberOfComponents`,
`CGColorSpaceGetBaseColorSpace`, `CGColorSpaceIsWideGamutRGB` (K), `CGColorSpaceUsesExtendedRange`
(K), `CGColorSpaceSupportsOutput` (K), `CGColorSpaceCreateExtended`,
`CGColorSpaceCreateExtendedLinearized`, `CGColorSpaceCreateLinearized`,
`CGColorSpaceCreateCopyWithStandardRange`.

Data: `kCGColorSpaceSRGB`, `kCGColorSpaceLinearSRGB`, `kCGColorSpaceExtendedSRGB`,
`kCGColorSpaceExtendedLinearSRGB`, `kCGColorSpaceDisplayP3`, `kCGColorSpaceLinearDisplayP3`,
`kCGColorSpaceExtendedDisplayP3`, `kCGColorSpaceExtendedLinearDisplayP3`,
`kCGColorSpaceGenericGrayGamma2_2`, `kCGColorSpaceLinearGray`, `kCGColorSpaceExtendedGray`,
`kCGColorSpaceExtendedLinearGray`.


### `CGColorSpace.h` — phase 3

Functions: `CGColorSpaceCreatePattern` (K).


### `CGColorSpace.h` — phase 6

Functions: `CGColorSpaceCreateCalibratedGray`, `CGColorSpaceCreateCalibratedRGB`,
`CGColorSpaceCreateLab` (K), `CGColorSpaceCreateICCBased` (K), `CGColorSpaceCreateWithICCData`,
`CGColorSpaceCreateWithICCProfile`, `CGColorSpaceCreateWithColorSyncProfile`,
`CGColorSpaceCreateIndexed`, `CGColorSpaceGetColorTableCount`, `CGColorSpaceGetColorTable`,
`CGColorSpaceCopyICCData` (K), `CGColorSpaceCopyICCProfile`, `CGColorSpaceCopyPropertyList` (K),
`CGColorSpaceCreateWithPropertyList` (K), `CGColorSpaceCreateWithPlatformColorSpace`,
`CGColorSpaceIsHDR`, `CGColorSpaceIsPQBased` (K), `CGColorSpaceIsHLGBased` (K),
`CGColorSpaceUsesITUR_2100TF` (K).

Data: `kCGColorSpaceGenericGray`, `kCGColorSpaceGenericRGB`, `kCGColorSpaceGenericCMYK`,
`kCGColorSpaceGenericRGBLinear`, `kCGColorSpaceAdobeRGB1998`, `kCGColorSpaceGenericXYZ`,
`kCGColorSpaceGenericLab`, `kCGColorSpaceACESCGLinear`, `kCGColorSpaceITUR_709`,
`kCGColorSpaceITUR_2020`, `kCGColorSpaceROMMRGB`, `kCGColorSpaceDCIP3`,
`kCGColorSpaceExtendedITUR_2020`, `kCGColorSpaceExtendedLinearITUR_2020`,
`kCGColorSpaceLinearITUR_2020`, `kCGColorSpaceITUR_2100_PQ`, `kCGColorSpaceITUR_2100_HLG`,
`kCGColorSpaceDisplayP3_PQ`, `kCGColorSpaceDisplayP3_HLG`, `kCGColorSpaceITUR_709_PQ`,
`kCGColorSpaceITUR_709_HLG`, `kCGColorSpaceITUR_2020_sRGBGamma`, `kCGColorSpaceCoreMedia709`.


### `CGColor.h` — phase 1

Functions: `CGColorGetTypeID` (GK), `CGColorRetain` (K), `CGColorRelease` (GK), `CGColorCreate`
(GK), `CGColorCreateGenericGrayGamma2_2`, `CGColorCreateSRGB` (G), `CGColorGetConstantColor` (K),
`CGColorCreateCopy` (K), `CGColorCreateCopyWithAlpha` (GK),
`CGColorCreateCopyByMatchingToColorSpace` (K), `CGColorEqualToColor` (GK),
`CGColorGetNumberOfComponents` (GK), `CGColorGetComponents` (GK), `CGColorGetAlpha` (GK),
`CGColorGetColorSpace` (GK).

Data: `kCGColorWhite`, `kCGColorBlack`, `kCGColorClear`.


### `CGColor.h` — phase 3

Functions: `CGColorCreateWithPattern` (K), `CGColorGetPattern` (K).


### `CGColor.h` — phase 6

Functions: `CGColorCreateGenericCMYK`, `CGColorCreateGenericGray` (GK), `CGColorCreateGenericRGB`
(GK), `CGColorCreateWithContentHeadroom`, `CGColorGetContentHeadroom`.

The three `Generic` functions make colours in the generic colour spaces, which are defined by
profiles and come with the other spaces of phase 6.


### `CGColorConversionInfo.h` — phase 6

Functions: `CGColorConversionInfoGetTypeID`, `CGColorConversionInfoCreate` (K),
`CGColorConversionInfoCreateWithOptions` (K), `CGColorConversionInfoCreateFromList`,
`CGColorConversionInfoCreateFromListWithArguments`, `CGColorConversionInfoCreateForToneMapping`,
`CGColorConversionInfoConvertData`, `CGConvertColorDataWithFormat`.

Data: `kCGColorConversionBlackPointCompensation`, `kCGColorConversionTRCSize`.


### `CGPath.h` — phase 1

Functions: `CGPathGetTypeID`, `CGPathRetain`, `CGPathRelease`, `CGPathCreateMutable`,
`CGPathCreateCopy`, `CGPathCreateMutableCopy`, `CGPathCreateCopyByTransformingPath`,
`CGPathCreateMutableCopyByTransformingPath`, `CGPathCreateWithRect`,
`CGPathCreateWithEllipseInRect`, `CGPathCreateWithRoundedRect`, `CGPathCreateCopyByDashingPath`,
`CGPathCreateCopyByStrokingPath`, `CGPathCreateCopyByFlattening`, `CGPathEqualToPath`,
`CGPathMoveToPoint`, `CGPathAddLineToPoint`, `CGPathAddQuadCurveToPoint`, `CGPathAddCurveToPoint`,
`CGPathCloseSubpath`, `CGPathAddRect`, `CGPathAddRects`, `CGPathAddLines`,
`CGPathAddEllipseInRect`, `CGPathAddRoundedRect`, `CGPathAddRelativeArc`, `CGPathAddArc`,
`CGPathAddArcToPoint`, `CGPathAddPath`, `CGPathIsEmpty`, `CGPathIsRect`, `CGPathGetCurrentPoint`,
`CGPathGetBoundingBox`, `CGPathGetPathBoundingBox`, `CGPathContainsPoint`, `CGPathApply`,
`CGPathApplyWithBlock`.


### `CGPath.h` — phase 10

Functions: `CGPathCreateCopyByNormalizing`, `CGPathCreateCopyByUnioningPath`,
`CGPathCreateCopyByIntersectingPath`, `CGPathCreateCopyBySubtractingPath`,
`CGPathCreateCopyBySymmetricDifferenceOfPath`, `CGPathCreateCopyOfLineBySubtractingPath`,
`CGPathCreateCopyOfLineByIntersectingPath`, `CGPathCreateSeparateComponents`,
`CGPathIntersectsPath`.


### `CGDataProvider.h` — phase 1

Functions: `CGDataProviderGetTypeID`, `CGDataProviderRetain`, `CGDataProviderRelease` (GK),
`CGDataProviderCreateSequential` (K), `CGDataProviderCreateDirect` (K),
`CGDataProviderCreateWithData` (GK), `CGDataProviderCreateWithCFData` (GK),
`CGDataProviderCreateWithURL` (G), `CGDataProviderCreateWithFilename` (GK),
`CGDataProviderCopyData` (GK), `CGDataProviderGetInfo`.


### `CGDataConsumer.h` — phase 1

Functions: `CGDataConsumerGetTypeID`, `CGDataConsumerRetain`, `CGDataConsumerRelease` (K),
`CGDataConsumerCreate` (K), `CGDataConsumerCreateWithURL` (K), `CGDataConsumerCreateWithCFData`
(K).


### `CGImage.h` — phase 1

Functions: `CGImageGetTypeID`, `CGImageRetain`, `CGImageRelease`, `CGImageCreate` (K),
`CGImageMaskCreate`, `CGImageCreateCopy` (K), `CGImageCreateWithImageInRect` (K),
`CGImageCreateWithMask`, `CGImageCreateWithMaskingColors`, `CGImageCreateCopyWithColorSpace` (K),
`CGImageIsMask`, `CGImageGetWidth`, `CGImageGetHeight`, `CGImageGetBitsPerComponent` (K),
`CGImageGetBitsPerPixel` (K), `CGImageGetBytesPerRow` (K), `CGImageGetColorSpace` (K),
`CGImageGetAlphaInfo` (K), `CGImageGetDataProvider` (K), `CGImageGetDecode`,
`CGImageGetShouldInterpolate`, `CGImageGetRenderingIntent`, `CGImageGetBitmapInfo` (K),
`CGImageGetByteOrderInfo`, `CGImageGetPixelFormatInfo`, `CGImageGetUTType`.


### `CGImage.h` — phase 6

Functions: `CGImageCreateWithJPEGDataProvider`, `CGImageCreateWithPNGDataProvider` (K),
`CGImageCreateWithContentHeadroom`, `CGImageCreateCopyWithContentHeadroom` (K),
`CGImageGetContentHeadroom` (K), `CGImageShouldToneMap`,
`CGImageContainsImageSpecificToneMappingMetadata`, `CGImageCreateWithEDRHeadroom`,
`CGImageCreateCopyWithCalculatedHDRStats`, `CGImageCreateCopyWithContentAverageLightLevel`,
`CGImageGetContentAverageLightLevel`, `CGImageCalculateContentHeadroom`,
`CGImageCalculateContentAverageLightLevel`.


### `CGBitmapContext.h` — phase 1

Functions: `CGBitmapContextCreate` (GK), `CGBitmapContextCreateWithData` (K),
`CGBitmapContextGetData` (GK), `CGBitmapContextGetWidth` (GK), `CGBitmapContextGetHeight` (GK),
`CGBitmapContextGetBitsPerComponent` (K), `CGBitmapContextGetBitsPerPixel` (K),
`CGBitmapContextGetBytesPerRow` (GK), `CGBitmapContextGetColorSpace` (K),
`CGBitmapContextGetAlphaInfo`, `CGBitmapContextGetBitmapInfo` (K), `CGBitmapContextCreateImage`
(GK).


### `CGBitmapContext.h` — phase 6

Functions: `CGBitmapContextCreateAdaptive`.


### `CGContext.h` — phase 1

Functions: `CGContextGetTypeID`, `CGContextRetain` (K), `CGContextRelease` (GK),
`CGContextSaveGState` (GK), `CGContextRestoreGState` (GK), `CGContextScaleCTM` (GK),
`CGContextTranslateCTM` (GK), `CGContextRotateCTM` (GK), `CGContextConcatCTM` (GK),
`CGContextGetCTM` (GK), `CGContextSetLineWidth` (GK), `CGContextSetLineCap` (GK),
`CGContextSetLineJoin` (GK), `CGContextSetMiterLimit` (GK), `CGContextSetLineDash` (GK),
`CGContextSetFlatness` (K), `CGContextSetAlpha` (GK), `CGContextSetBlendMode` (GK),
`CGContextBeginPath` (GK), `CGContextMoveToPoint` (GK), `CGContextAddLineToPoint` (GK),
`CGContextAddCurveToPoint` (GK), `CGContextAddQuadCurveToPoint` (GK), `CGContextClosePath` (GK),
`CGContextAddRect` (GK), `CGContextAddRects`, `CGContextAddLines`, `CGContextAddEllipseInRect`
(GK), `CGContextAddArc` (GK), `CGContextAddArcToPoint` (K), `CGContextAddPath` (GK),
`CGContextReplacePathWithStrokedPath` (GK), `CGContextIsPathEmpty`,
`CGContextGetPathCurrentPoint`, `CGContextGetPathBoundingBox` (G), `CGContextCopyPath` (G),
`CGContextPathContainsPoint`, `CGContextDrawPath` (GK), `CGContextFillPath` (GK),
`CGContextEOFillPath` (GK), `CGContextStrokePath` (GK), `CGContextFillRect` (GK),
`CGContextFillRects` (K), `CGContextStrokeRect` (GK), `CGContextStrokeRectWithWidth` (K),
`CGContextClearRect` (GK), `CGContextFillEllipseInRect` (GK), `CGContextStrokeEllipseInRect` (G),
`CGContextStrokeLineSegments` (K), `CGContextClip` (GK), `CGContextEOClip` (K),
`CGContextResetClip` (K), `CGContextGetClipBoundingBox` (GK), `CGContextClipToRect` (GK),
`CGContextClipToRects` (K), `CGContextSetFillColorWithColor` (GK),
`CGContextSetStrokeColorWithColor` (GK), `CGContextSetFillColorSpace` (K),
`CGContextSetStrokeColorSpace` (K), `CGContextSetFillColor` (K), `CGContextSetStrokeColor`,
`CGContextSetGrayFillColor` (GK), `CGContextSetGrayStrokeColor` (GK), `CGContextSetRGBFillColor`
(GK), `CGContextSetRGBStrokeColor` (GK), `CGContextSetRenderingIntent`,
`CGContextSetShouldAntialias` (GK), `CGContextSetAllowsAntialiasing` (GK),
`CGContextSetInterpolationQuality` (GK), `CGContextGetInterpolationQuality`,
`CGContextGetUserSpaceToDeviceSpaceTransform` (GK), `CGContextConvertPointToDeviceSpace` (K),
`CGContextConvertPointToUserSpace` (K), `CGContextConvertSizeToDeviceSpace` (K),
`CGContextConvertSizeToUserSpace` (K), `CGContextConvertRectToDeviceSpace` (K),
`CGContextConvertRectToUserSpace` (K), `CGContextFlush` (K), `CGContextSynchronize`.


### `CGRasterPrivate.h` — phase 1

Ours, for QuartzCore (ADR-906); macOS does not have them. 4 names.

`CGRasterCreate`, `CGRasterDestroy`, `CGRasterFillPath`, `CGRasterStrokePath`

### `CGContext.h` — phase 2

Functions: `CGContextDrawLinearGradient` (GK), `CGContextDrawRadialGradient` (GK),
`CGContextDrawConicGradient`, `CGContextDrawShading` (K).


### `CGContext.h` — phase 3

Functions: `CGContextSetFillPattern`, `CGContextSetStrokePattern`, `CGContextSetPatternPhase` (K).


### `CGContext.h` — phase 4

Functions: `CGContextBeginTransparencyLayer` (GK), `CGContextBeginTransparencyLayerWithRect` (GK),
`CGContextEndTransparencyLayer` (GK), `CGContextSetShadowWithColor` (GK), `CGContextSetShadow`.


### `CGContext.h` — phase 5

Functions: `CGContextDrawImage` (GK), `CGContextDrawTiledImage` (K), `CGContextClipToMask` (GK).


### `CGContext.h` — phase 6

Functions: `CGContextSetCMYKFillColor`, `CGContextSetCMYKStrokeColor`,
`CGContextSetEDRTargetHeadroom` (K), `CGContextGetEDRTargetHeadroom` (K),
`CGContextDrawImageApplyingToneMapping`, `CGContextGetContentToneMappingInfo`,
`CGContextSetContentToneMappingInfo`.


### `CGContext.h` — phase 7

Functions: `CGContextSetCharacterSpacing`, `CGContextSetTextPosition` (GK),
`CGContextGetTextPosition` (K), `CGContextSetTextMatrix` (GK), `CGContextGetTextMatrix` (K),
`CGContextSetTextDrawingMode` (K), `CGContextSetFont` (K), `CGContextSetFontSize` (K),
`CGContextShowGlyphsAtPositions` (K), `CGContextSetShouldSmoothFonts` (K),
`CGContextSetAllowsFontSmoothing` (K), `CGContextSetShouldSubpixelPositionFonts` (GK),
`CGContextSetAllowsFontSubpixelPositioning` (G), `CGContextSetShouldSubpixelQuantizeFonts` (GK),
`CGContextSetAllowsFontSubpixelQuantization` (GK), `CGContextSelectFont`, `CGContextShowText`,
`CGContextShowTextAtPoint`, `CGContextShowGlyphs`, `CGContextShowGlyphsAtPoint`,
`CGContextShowGlyphsWithAdvances`.


### `CGContext.h` — phase 8

Functions: `CGContextDrawPDFPage` (K), `CGContextBeginPage` (K), `CGContextEndPage` (K),
`CGContextDrawPDFDocument`.


### `CGGradient.h` — phase 2

Functions: `CGGradientGetTypeID`, `CGGradientRetain`, `CGGradientRelease` (K),
`CGGradientCreateWithColorComponents` (K), `CGGradientCreateWithColors` (K),
`CGGradientCreateWithContentHeadroom`, `CGGradientGetContentHeadroom`.


### `CGShading.h` — phase 2

Functions: `CGShadingGetTypeID`, `CGShadingRetain`, `CGShadingRelease`, `CGShadingCreateAxial`,
`CGShadingCreateRadial`, `CGShadingCreateAxialWithContentHeadroom`,
`CGShadingCreateRadialWithContentHeadroom`.


### `CGFunction.h` — phase 2

Functions: `CGFunctionGetTypeID`, `CGFunctionRetain`, `CGFunctionRelease` (K), `CGFunctionCreate`
(K).


### `CGPattern.h` — phase 3

Functions: `CGPatternGetTypeID`, `CGPatternRetain`, `CGPatternRelease`, `CGPatternCreate`.


### `CGLayer.h` — phase 4

Functions: `CGLayerGetTypeID`, `CGLayerRetain`, `CGLayerRelease`, `CGLayerCreateWithContext`,
`CGLayerGetSize`, `CGLayerGetContext`, `CGContextDrawLayerInRect` (K),
`CGContextDrawLayerAtPoint`.


### `CGFont.h` — phase 7

Functions: `CGFontGetTypeID`, `CGFontRetain` (G), `CGFontRelease` (K),
`CGFontCreateWithDataProvider` (GK), `CGFontCreateWithFontName`, `CGFontCreateCopyWithVariations`,
`CGFontCreateWithPlatformFont`, `CGFontGetNumberOfGlyphs`, `CGFontGetUnitsPerEm` (K),
`CGFontCopyPostScriptName` (G), `CGFontCopyFullName` (G), `CGFontGetAscent` (K),
`CGFontGetDescent` (K), `CGFontGetLeading`, `CGFontGetCapHeight`, `CGFontGetXHeight`,
`CGFontGetFontBBox`, `CGFontGetItalicAngle`, `CGFontGetStemV`, `CGFontCopyVariationAxes`,
`CGFontCopyVariations`, `CGFontGetGlyphAdvances` (K), `CGFontGetGlyphBBoxes`,
`CGFontGetGlyphWithGlyphName` (G), `CGFontCopyGlyphNameForGlyph` (G),
`CGFontCanCreatePostScriptSubset`, `CGFontCreatePostScriptSubset`,
`CGFontCreatePostScriptEncoding`, `CGFontCopyTableTags`, `CGFontCopyTableForTag`.

Data: `kCGFontVariationAxisName`, `kCGFontVariationAxisMinValue`, `kCGFontVariationAxisMaxValue`,
`kCGFontVariationAxisDefaultValue`.


### `CGPDFDocument.h`, `CGPDFPage.h` — phase 8

Functions: `CGPDFDocumentGetTypeID`, `CGPDFDocumentRetain`, `CGPDFDocumentRelease`,
`CGPDFDocumentCreateWithProvider`, `CGPDFDocumentCreateWithURL`, `CGPDFDocumentGetVersion`,
`CGPDFDocumentIsEncrypted`, `CGPDFDocumentUnlockWithPassword`, `CGPDFDocumentIsUnlocked`,
`CGPDFDocumentAllowsPrinting`, `CGPDFDocumentAllowsCopying`, `CGPDFDocumentGetNumberOfPages`,
`CGPDFDocumentGetPage`, `CGPDFDocumentGetCatalog`, `CGPDFDocumentGetInfo`, `CGPDFDocumentGetID`,
`CGPDFDocumentGetOutline`, `CGPDFDocumentGetAccessPermissions`, `CGPDFDocumentGetMediaBox`,
`CGPDFDocumentGetCropBox`, `CGPDFDocumentGetBleedBox`, `CGPDFDocumentGetTrimBox`,
`CGPDFDocumentGetArtBox`, `CGPDFDocumentGetRotationAngle`, `CGPDFPageGetTypeID`,
`CGPDFPageRetain`, `CGPDFPageRelease`, `CGPDFPageGetDocument`, `CGPDFPageGetPageNumber`,
`CGPDFPageGetBoxRect`, `CGPDFPageGetRotationAngle`, `CGPDFPageGetDrawingTransform`,
`CGPDFPageGetDictionary`.

Data: `kCGPDFOutlineTitle`, `kCGPDFOutlineChildren`, `kCGPDFOutlineDestination`,
`kCGPDFOutlineDestinationRect`.


### `CGPDFObject.h`, `CGPDFArray.h`, `CGPDFDictionary.h`, `CGPDFStream.h`, `CGPDFString.h` — phase 8

Functions: `CGPDFObjectGetType`, `CGPDFObjectGetValue`, `CGPDFArrayGetCount`,
`CGPDFArrayGetObject`, `CGPDFArrayGetNull`, `CGPDFArrayGetBoolean`, `CGPDFArrayGetInteger`,
`CGPDFArrayGetNumber`, `CGPDFArrayGetName`, `CGPDFArrayGetString`, `CGPDFArrayGetArray`,
`CGPDFArrayGetDictionary`, `CGPDFArrayGetStream`, `CGPDFArrayApplyBlock`,
`CGPDFDictionaryGetCount`, `CGPDFDictionaryGetObject`, `CGPDFDictionaryGetBoolean`,
`CGPDFDictionaryGetInteger`, `CGPDFDictionaryGetNumber`, `CGPDFDictionaryGetName`,
`CGPDFDictionaryGetString`, `CGPDFDictionaryGetArray`, `CGPDFDictionaryGetDictionary`,
`CGPDFDictionaryGetStream`, `CGPDFDictionaryApplyFunction`, `CGPDFDictionaryApplyBlock`,
`CGPDFStreamGetDictionary`, `CGPDFStreamCopyData`, `CGPDFStringGetLength`,
`CGPDFStringGetBytePtr`, `CGPDFStringCopyTextString`, `CGPDFStringCopyDate`.


### `CGPDFScanner.h`, `CGPDFContentStream.h`, `CGPDFOperatorTable.h` — phase 8

Functions: `CGPDFScannerCreate`, `CGPDFScannerRetain`, `CGPDFScannerRelease`, `CGPDFScannerScan`,
`CGPDFScannerGetContentStream`, `CGPDFScannerStop`, `CGPDFScannerPopObject`,
`CGPDFScannerPopBoolean`, `CGPDFScannerPopInteger`, `CGPDFScannerPopNumber`,
`CGPDFScannerPopName`, `CGPDFScannerPopString`, `CGPDFScannerPopArray`,
`CGPDFScannerPopDictionary`, `CGPDFScannerPopStream`, `CGPDFContentStreamCreateWithPage`,
`CGPDFContentStreamCreateWithStream`, `CGPDFContentStreamRetain`, `CGPDFContentStreamRelease`,
`CGPDFContentStreamGetStreams`, `CGPDFContentStreamGetResource`, `CGPDFOperatorTableCreate`,
`CGPDFOperatorTableRetain`, `CGPDFOperatorTableRelease`, `CGPDFOperatorTableSetCallback`.


### `CGPDFContext.h`, `CGPSConverter.h` — phase 8

Functions: `CGPDFContextCreate`, `CGPDFContextCreateWithURL`, `CGPDFContextClose`,
`CGPDFContextBeginPage`, `CGPDFContextEndPage`, `CGPDFContextAddDocumentMetadata`,
`CGPDFContextSetParentTree`, `CGPDFContextSetIDTree`, `CGPDFContextSetPageTagStructureTree`,
`CGPDFContextSetURLForRect`, `CGPDFContextAddDestinationAtPoint`,
`CGPDFContextSetDestinationForRect`, `CGPDFContextSetOutline`, `CGPDFContextBeginTag`,
`CGPDFContextEndTag`, `CGPDFTagTypeGetName`, `CGPSConverterGetTypeID`, `CGPSConverterCreate`,
`CGPSConverterConvert`, `CGPSConverterAbort`, `CGPSConverterIsConverting`.

Data: `kCGPDFContextMediaBox`, `kCGPDFContextCropBox`, `kCGPDFContextBleedBox`,
`kCGPDFContextTrimBox`, `kCGPDFContextArtBox`, `kCGPDFContextTitle`, `kCGPDFContextAuthor`,
`kCGPDFContextSubject`, `kCGPDFContextKeywords`, `kCGPDFContextCreator`,
`kCGPDFContextOwnerPassword`, `kCGPDFContextUserPassword`, `kCGPDFContextEncryptionKeyLength`,
`kCGPDFContextAllowsPrinting`, `kCGPDFContextAllowsCopying`, `kCGPDFContextOutputIntent`,
`kCGPDFContextOutputIntents`, `kCGPDFContextAccessPermissions`,
`kCGPDFContextCreateLinearizedPDF`, `kCGPDFContextCreatePDFA`, `kCGPDFXOutputIntentSubtype`,
`kCGPDFXOutputConditionIdentifier`, `kCGPDFXOutputCondition`, `kCGPDFXRegistryName`,
`kCGPDFXInfo`, `kCGPDFXDestinationOutputProfile`.


### `CGDirectDisplay.h`, `CGDisplayConfiguration.h`, `CGDisplayFade.h`, `CGDirectPalette.h` — phase 11

Functions: `CGMainDisplayID`, `CGGetDisplaysWithPoint` (G), `CGGetDisplaysWithRect` (G),
`CGGetDisplaysWithOpenGLDisplayMask`, `CGGetActiveDisplayList` (G), `CGGetOnlineDisplayList`,
`CGDisplayIDToOpenGLDisplayMask`, `CGOpenGLDisplayMaskToDisplayID`, `CGDisplayBounds` (G),
`CGDisplayPixelsWide`, `CGDisplayPixelsHigh`, `CGDisplayCopyAllDisplayModes` (G),
`CGDisplayCopyDisplayMode` (G), `CGDisplaySetDisplayMode`, `CGDisplayModeGetWidth` (G),
`CGDisplayModeGetHeight` (G), `CGDisplayModeGetPixelWidth` (G), `CGDisplayModeGetPixelHeight` (G),
`CGDisplayModeGetRefreshRate`, `CGDisplayModeGetIOFlags`, `CGDisplayModeGetIODisplayModeID` (G),
`CGDisplayModeIsUsableForDesktopGUI`, `CGDisplayModeGetTypeID`, `CGDisplayModeRetain`,
`CGDisplayModeRelease`, `CGDisplayModeCopyPixelEncoding`, `CGSetDisplayTransferByFormula`,
`CGGetDisplayTransferByFormula`, `CGDisplayGammaTableCapacity`, `CGSetDisplayTransferByTable`,
`CGGetDisplayTransferByTable`, `CGSetDisplayTransferByByteTable`,
`CGDisplayRestoreColorSyncSettings`, `CGDisplayCapture`, `CGDisplayCaptureWithOptions`,
`CGDisplayRelease`, `CGCaptureAllDisplays`, `CGCaptureAllDisplaysWithOptions`,
`CGReleaseAllDisplays`, `CGDisplayIsCaptured`, `CGShieldingWindowID`, `CGShieldingWindowLevel`,
`CGDisplayCreateImage` (G), `CGDisplayCreateImageForRect`, `CGDisplayHideCursor`,
`CGDisplayShowCursor` (K), `CGDisplayMoveCursorToPoint` (K), `CGGetLastMouseDelta`,
`CGDisplayGetDrawingContext`, `CGBeginDisplayConfiguration` (G), `CGConfigureDisplayOrigin` (G),
`CGConfigureDisplayWithDisplayMode` (G), `CGConfigureDisplayStereoOperation`,
`CGConfigureDisplayMirrorOfDisplay` (G), `CGCancelDisplayConfiguration` (G),
`CGCompleteDisplayConfiguration` (G), `CGRestorePermanentDisplayConfiguration`,
`CGDisplayRegisterReconfigurationCallback` (GK), `CGDisplayRemoveReconfigurationCallback` (GK),
`CGDisplaySetStereoOperation`, `CGDisplayIsActive`, `CGDisplayIsAsleep`, `CGDisplayIsOnline` (G),
`CGDisplayIsMain` (G), `CGDisplayIsBuiltin` (GK), `CGDisplayIsInMirrorSet` (G),
`CGDisplayIsAlwaysInMirrorSet`, `CGDisplayIsInHWMirrorSet`, `CGDisplayMirrorsDisplay` (GK),
`CGDisplayUsesOpenGLAcceleration`, `CGDisplayIsStereo`, `CGDisplayPrimaryDisplay`,
`CGDisplayUnitNumber`, `CGDisplayVendorNumber` (G), `CGDisplayModelNumber` (G),
`CGDisplaySerialNumber` (G), `CGDisplayScreenSize`, `CGDisplayRotation` (G),
`CGDisplayCopyColorSpace`, `CGConfigureDisplayFadeEffect`, `CGAcquireDisplayFadeReservation`,
`CGReleaseDisplayFadeReservation`, `CGDisplayFade`, `CGDisplayFadeOperationInProgress`,
`CGDisplayStreamGetTypeID`, `CGDisplayStreamCreate`, `CGDisplayStreamCreateWithDispatchQueue`,
`CGDisplayStreamStart`, `CGDisplayStreamStop`, `CGDisplayStreamGetRunLoopSource`,
`CGDisplayStreamUpdateGetTypeID`, `CGDisplayStreamUpdateGetRects`,
`CGDisplayStreamUpdateCreateMergedUpdate`, `CGDisplayStreamUpdateGetMovedRectsDelta`,
`CGDisplayStreamUpdateGetDropCount`, `CGDirectDisplayCopyCurrentMetalDevice` (K),
`CGConfigureDisplayMode`, `CGDisplayAvailableModes`, `CGDisplayBestModeForParameters`,
`CGDisplayBestModeForParametersAndRefreshRate`, `CGDisplayCurrentMode`, `CGDisplayIOServicePort`,
`CGDisplaySwitchToMode`, `CGErrorSetCallback`.

Data: `kCGDisplayShowDuplicateLowResolutionModes`, `kCGDisplayStreamSourceRect`,
`kCGDisplayStreamDestinationRect`, `kCGDisplayStreamPreserveAspectRatio`,
`kCGDisplayStreamColorSpace`, `kCGDisplayStreamMinimumFrameTime`, `kCGDisplayStreamShowCursor`,
`kCGDisplayStreamQueueDepth`, `kCGDisplayStreamYCbCrMatrix`,
`kCGDisplayStreamYCbCrMatrix_ITU_R_601_4`, `kCGDisplayStreamYCbCrMatrix_ITU_R_709_2`,
`kCGDisplayStreamYCbCrMatrix_SMPTE_240M_1995`.


### `CGWindow.h`, `CGWindowLevel.h`, `CGSession.h` — phase 11

Functions: `CGWindowListCopyWindowInfo`, `CGWindowListCreate`,
`CGWindowListCreateDescriptionFromArray`, `CGWindowListCreateImage`,
`CGWindowListCreateImageFromArray`, `CGWindowLevelForKey`, `CGSessionCopyCurrentDictionary`,
`CGPreflightScreenCaptureAccess`, `CGRequestScreenCaptureAccess`.

Data: `kCGWindowNumber`, `kCGWindowStoreType`, `kCGWindowLayer`, `kCGWindowBounds`,
`kCGWindowSharingState`, `kCGWindowAlpha`, `kCGWindowOwnerPID`, `kCGWindowMemoryUsage`,
`kCGWindowOwnerName`, `kCGWindowName`, `kCGWindowIsOnscreen`,
`kCGWindowBackingLocationVideoMemory`, `kCGSSessionConsoleSetKey`, `kCGSSessionOnConsoleKey`,
`kCGSSessionUserIDKey`, `kCGSSessionUserNameKey`, `kCGWindowWorkspace`.


### `CGEvent.h`, `CGEventSource.h`, `CGRemoteOperation.h` — phase 11

Functions: `CGEventGetTypeID`, `CGEventCreate` (G), `CGEventCreateData`, `CGEventCreateFromData`,
`CGEventCreateMouseEvent` (G), `CGEventCreateKeyboardEvent` (G), `CGEventCreateScrollWheelEvent`,
`CGEventCreateScrollWheelEvent2` (G), `CGEventCreateCopy` (G), `CGEventCreateSourceFromEvent`,
`CGEventSetSource`, `CGEventGetType` (G), `CGEventSetType` (G), `CGEventGetTimestamp` (G),
`CGEventSetTimestamp` (G), `CGEventGetLocation` (G), `CGEventGetUnflippedLocation`,
`CGEventSetLocation` (G), `CGEventGetFlags` (G), `CGEventSetFlags` (G),
`CGEventKeyboardGetUnicodeString`, `CGEventKeyboardSetUnicodeString` (G),
`CGEventGetIntegerValueField` (G), `CGEventSetIntegerValueField` (G), `CGEventGetDoubleValueField`,
`CGEventSetDoubleValueField` (G), `CGEventTapCreate`, `CGEventTapCreateForPSN`,
`CGEventTapCreateForPid`, `CGEventTapEnable`, `CGEventTapIsEnabled`, `CGEventTapPostEvent`,
`CGEventPost` (G), `CGEventPostToPSN`, `CGEventPostToPid` (G), `CGGetEventTapList`,
`CGPreflightListenEventAccess`, `CGRequestListenEventAccess`, `CGPreflightPostEventAccess`,
`CGRequestPostEventAccess`, `CGEventSourceGetTypeID`, `CGEventSourceCreate` (G),
`CGEventSourceGetKeyboardType`, `CGEventSourceSetKeyboardType`, `CGEventSourceGetPixelsPerLine`,
`CGEventSourceSetPixelsPerLine`, `CGEventSourceGetSourceStateID`, `CGEventSourceButtonState` (G),
`CGEventSourceKeyState`, `CGEventSourceFlagsState`, `CGEventSourceSecondsSinceLastEventType` (G),
`CGEventSourceCounterForEventType`, `CGEventSourceSetUserData`, `CGEventSourceGetUserData`,
`CGEventSourceSetLocalEventsFilterDuringSuppressionState`,
`CGEventSourceGetLocalEventsFilterDuringSuppressionState`,
`CGEventSourceSetLocalEventsSuppressionInterval`, `CGEventSourceGetLocalEventsSuppressionInterval`,
`CGWarpMouseCursorPosition`, `CGAssociateMouseAndMouseCursorPosition`,
`CGWindowServerCreateServerPort`, `CGRegisterScreenRefreshCallback`,
`CGUnregisterScreenRefreshCallback`, `CGWaitForScreenRefreshRects`, `CGScreenRegisterMoveCallback`,
`CGScreenUnregisterMoveCallback`, `CGWaitForScreenUpdateRects`, `CGReleaseScreenRefreshRects`,
`CGCursorIsVisible`, `CGCursorIsDrawnInFramebuffer`, `CGEnableEventStateCombining`,
`CGInhibitLocalEvents`, `CGPostKeyboardEvent`, `CGPostMouseEvent`, `CGPostScrollWheelEvent`,
`CGSetLocalEventsFilterDuringSuppressionState`, `CGSetLocalEventsFilterDuringSupressionState`,
`CGSetLocalEventsSuppressionInterval`, `CGWindowServerCFMachPort`.
