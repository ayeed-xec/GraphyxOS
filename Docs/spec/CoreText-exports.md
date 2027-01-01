<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreText exports

Parity target for `CoreText.framework` on x86_64 and arm64. The names are those that
Apple's public documentation gives for macOS, read on 2027-01-01 from the index and
the page of each symbol under `https://developer.apple.com/documentation/coretext`.
Enumerators, types and macros are not exports and are left out. Nothing is copied
from the SDK. Whether the 26.5 binary exports each name, and which other names it
exports, is not measured: probe R330 asks for every name here.

The format is that of `CoreFoundation-exports.md`, so that `Tools/ci/exports.sh --list`
can read it: a name moves to `built` in the pull request that builds it.

Total: 327; built 0; gap-other 327

## built

None.

## gap-other

Functions (201):

`_CTFontCollectionCopyExclusionDescriptors`, `_CTFontCollectionCopyFontAttribute`,
`_CTFontCollectionCopyFontAttributes`, `_CTFontCollectionCopyQueryDescriptors`,
`_CTFontCollectionCreateCopyWithFontDescriptors`, `_CTFontCollectionCreateFromAvailableFonts`,
`_CTFontCollectionCreateMatchingFontDescriptors`,
`_CTFontCollectionCreateMatchingFontDescriptorsForFamily`,
`_CTFontCollectionCreateMatchingFontDescriptorsSortedWithCallback`,
`_CTFontCollectionCreateMatchingFontDescriptorsWithOptions`, `_CTFontCollectionCreateMutableCopy`,
`_CTFontCollectionCreateWithFontDescriptors`, `_CTFontCollectionGetTypeID`,
`_CTFontCollectionSetExclusionDescriptors`, `_CTFontCollectionSetQueryDescriptors`,
`_CTFontCopyAttribute`, `_CTFontCopyAvailableTables`, `_CTFontCopyCharacterSet`,
`_CTFontCopyDefaultCascadeListForLanguages`, `_CTFontCopyDisplayName`, `_CTFontCopyFamilyName`,
`_CTFontCopyFeatureSettings`, `_CTFontCopyFeatures`, `_CTFontCopyFontDescriptor`,
`_CTFontCopyFullName`, `_CTFontCopyGraphicsFont`, `_CTFontCopyLocalizedName`, `_CTFontCopyName`,
`_CTFontCopyNameForGlyph`, `_CTFontCopyPostScriptName`, `_CTFontCopySupportedLanguages`,
`_CTFontCopyTable`, `_CTFontCopyTraits`, `_CTFontCopyVariation`, `_CTFontCopyVariationAxes`,
`_CTFontCreateCopyWithAttributes`, `_CTFontCreateCopyWithFamily`,
`_CTFontCreateCopyWithSymbolicTraits`, `_CTFontCreateForString`,
`_CTFontCreateForStringWithLanguage`, `_CTFontCreatePathForGlyph`, `_CTFontCreateUIFontForLanguage`,
`_CTFontCreateWithFontDescriptor`, `_CTFontCreateWithFontDescriptorAndOptions`,
`_CTFontCreateWithGraphicsFont`, `_CTFontCreateWithName`, `_CTFontCreateWithNameAndOptions`,
`_CTFontCreateWithPlatformFont`, `_CTFontCreateWithQuickdrawInstance`,
`_CTFontDescriptorCopyAttribute`, `_CTFontDescriptorCopyAttributes`,
`_CTFontDescriptorCopyLocalizedAttribute`, `_CTFontDescriptorCreateCopyWithAttributes`,
`_CTFontDescriptorCreateCopyWithFamily`, `_CTFontDescriptorCreateCopyWithFeature`,
`_CTFontDescriptorCreateCopyWithSymbolicTraits`, `_CTFontDescriptorCreateCopyWithVariation`,
`_CTFontDescriptorCreateMatchingFontDescriptor`, `_CTFontDescriptorCreateMatchingFontDescriptors`,
`_CTFontDescriptorCreateWithAttributes`, `_CTFontDescriptorCreateWithNameAndSize`,
`_CTFontDescriptorGetTypeID`, `_CTFontDescriptorMatchFontDescriptorsWithProgressHandler`,
`_CTFontDrawGlyphs`, `_CTFontDrawImageFromAdaptiveImageProviderAtPoint`,
`_CTFontGetAdvancesForGlyphs`, `_CTFontGetAscent`, `_CTFontGetBoundingBox`,
`_CTFontGetBoundingRectsForGlyphs`, `_CTFontGetCapHeight`, `_CTFontGetDescent`,
`_CTFontGetGlyphCount`, `_CTFontGetGlyphWithName`, `_CTFontGetGlyphsForCharacters`,
`_CTFontGetLeading`, `_CTFontGetLigatureCaretPositions`, `_CTFontGetMatrix`,
`_CTFontGetOpticalBoundsForGlyphs`, `_CTFontGetPlatformFont`, `_CTFontGetSize`,
`_CTFontGetSlantAngle`, `_CTFontGetStringEncoding`, `_CTFontGetSymbolicTraits`, `_CTFontGetTypeID`,
`_CTFontGetTypographicBoundsForAdaptiveImageProvider`, `_CTFontGetUIFontType`,
`_CTFontGetUnderlinePosition`, `_CTFontGetUnderlineThickness`, `_CTFontGetUnitsPerEm`,
`_CTFontGetVerticalTranslationsForGlyphs`, `_CTFontGetXHeight`, `_CTFontHasTable`,
`_CTFontManagerCompareFontFamilyNames`, `_CTFontManagerCopyAvailableFontFamilyNames`,
`_CTFontManagerCopyAvailableFontURLs`, `_CTFontManagerCopyAvailablePostScriptNames`,
`_CTFontManagerCreateFontDescriptorFromData`, `_CTFontManagerCreateFontDescriptorsFromData`,
`_CTFontManagerCreateFontDescriptorsFromURL`, `_CTFontManagerCreateFontRequestRunLoopSource`,
`_CTFontManagerEnableFontDescriptors`, `_CTFontManagerGetAutoActivationSetting`,
`_CTFontManagerGetScopeForURL`, `_CTFontManagerIsSupportedFont`,
`_CTFontManagerRegisterFontDescriptors`, `_CTFontManagerRegisterFontURLs`,
`_CTFontManagerRegisterFontsForURL`, `_CTFontManagerRegisterFontsForURLs`,
`_CTFontManagerRegisterGraphicsFont`, `_CTFontManagerSetAutoActivationSetting`,
`_CTFontManagerUnregisterFontDescriptors`, `_CTFontManagerUnregisterFontURLs`,
`_CTFontManagerUnregisterFontsForURL`, `_CTFontManagerUnregisterFontsForURLs`,
`_CTFontManagerUnregisterGraphicsFont`, `_CTFrameDraw`, `_CTFrameGetFrameAttributes`,
`_CTFrameGetLineOrigins`, `_CTFrameGetLines`, `_CTFrameGetPath`, `_CTFrameGetStringRange`,
`_CTFrameGetTypeID`, `_CTFrameGetVisibleStringRange`, `_CTFramesetterCreateFrame`,
`_CTFramesetterCreateWithAttributedString`, `_CTFramesetterCreateWithTypesetter`,
`_CTFramesetterGetTypeID`, `_CTFramesetterGetTypesetter`,
`_CTFramesetterSuggestFrameSizeWithConstraints`, `_CTGetCoreTextVersion`,
`_CTGlyphInfoCreateWithCharacterIdentifier`, `_CTGlyphInfoCreateWithGlyph`,
`_CTGlyphInfoCreateWithGlyphName`, `_CTGlyphInfoGetCharacterCollection`,
`_CTGlyphInfoGetCharacterIdentifier`, `_CTGlyphInfoGetGlyph`, `_CTGlyphInfoGetGlyphName`,
`_CTGlyphInfoGetTypeID`, `_CTLineCreateJustifiedLine`, `_CTLineCreateTruncatedLine`,
`_CTLineCreateWithAttributedString`, `_CTLineDraw`, `_CTLineEnumerateCaretOffsets`,
`_CTLineGetBoundsWithOptions`, `_CTLineGetGlyphCount`, `_CTLineGetGlyphRuns`,
`_CTLineGetImageBounds`, `_CTLineGetOffsetForStringIndex`, `_CTLineGetPenOffsetForFlush`,
`_CTLineGetStringIndexForPosition`, `_CTLineGetStringRange`, `_CTLineGetTrailingWhitespaceWidth`,
`_CTLineGetTypeID`, `_CTLineGetTypographicBounds`, `_CTParagraphStyleCreate`,
`_CTParagraphStyleCreateCopy`, `_CTParagraphStyleGetTypeID`,
`_CTParagraphStyleGetValueForSpecifier`, `_CTRubyAnnotationCreate`, `_CTRubyAnnotationCreateCopy`,
`_CTRubyAnnotationCreateWithAttributes`, `_CTRubyAnnotationGetAlignment`,
`_CTRubyAnnotationGetOverhang`, `_CTRubyAnnotationGetSizeFactor`,
`_CTRubyAnnotationGetTextForPosition`, `_CTRubyAnnotationGetTypeID`, `_CTRunDelegateCreate`,
`_CTRunDelegateGetRefCon`, `_CTRunDelegateGetTypeID`, `_CTRunDraw`, `_CTRunGetAdvances`,
`_CTRunGetAdvancesPtr`, `_CTRunGetAttributes`, `_CTRunGetBaseAdvancesAndOrigins`,
`_CTRunGetGlyphCount`, `_CTRunGetGlyphs`, `_CTRunGetGlyphsPtr`, `_CTRunGetImageBounds`,
`_CTRunGetPositions`, `_CTRunGetPositionsPtr`, `_CTRunGetStatus`, `_CTRunGetStringIndices`,
`_CTRunGetStringIndicesPtr`, `_CTRunGetStringRange`, `_CTRunGetTextMatrix`, `_CTRunGetTypeID`,
`_CTRunGetTypographicBounds`, `_CTTextTabCreate`, `_CTTextTabGetAlignment`, `_CTTextTabGetLocation`,
`_CTTextTabGetOptions`, `_CTTextTabGetTypeID`, `_CTTypesetterCreateLine`,
`_CTTypesetterCreateLineWithOffset`, `_CTTypesetterCreateWithAttributedString`,
`_CTTypesetterCreateWithAttributedStringAndOptions`, `_CTTypesetterGetTypeID`,
`_CTTypesetterSuggestClusterBreak`, `_CTTypesetterSuggestClusterBreakWithOffset`,
`_CTTypesetterSuggestLineBreak`, `_CTTypesetterSuggestLineBreakWithOffset`

Constants (126):

`_kCTAdaptiveImageProviderAttributeName`, `_kCTBackgroundColorAttributeName`,
`_kCTBaselineClassAttributeName`, `_kCTBaselineClassHanging`,
`_kCTBaselineClassIdeographicCentered`, `_kCTBaselineClassIdeographicHigh`,
`_kCTBaselineClassIdeographicLow`, `_kCTBaselineClassMath`, `_kCTBaselineClassRoman`,
`_kCTBaselineInfoAttributeName`, `_kCTBaselineOffsetAttributeName`, `_kCTBaselineOriginalFont`,
`_kCTBaselineReferenceFont`, `_kCTBaselineReferenceInfoAttributeName`,
`_kCTCharacterShapeAttributeName`, `_kCTFontAttributeName`, `_kCTFontBaselineAdjustAttribute`,
`_kCTFontCascadeListAttribute`, `_kCTFontCharacterSetAttribute`,
`_kCTFontCollectionDisallowAutoActivationOption`, `_kCTFontCollectionIncludeDisabledFontsOption`,
`_kCTFontCollectionRemoveDuplicatesOption`, `_kCTFontCopyrightNameKey`,
`_kCTFontDescriptionNameKey`, `_kCTFontDescriptorLanguageAttribute`,
`_kCTFontDescriptorMatchingCurrentAssetSize`, `_kCTFontDescriptorMatchingDescriptors`,
`_kCTFontDescriptorMatchingError`, `_kCTFontDescriptorMatchingPercentage`,
`_kCTFontDescriptorMatchingResult`, `_kCTFontDescriptorMatchingSourceDescriptor`,
`_kCTFontDescriptorMatchingTotalAssetSize`, `_kCTFontDescriptorMatchingTotalDownloadedSize`,
`_kCTFontDesignerNameKey`, `_kCTFontDesignerURLNameKey`, `_kCTFontDisplayNameAttribute`,
`_kCTFontDownloadableAttribute`, `_kCTFontDownloadedAttribute`, `_kCTFontEnabledAttribute`,
`_kCTFontFamilyNameAttribute`, `_kCTFontFamilyNameKey`, `_kCTFontFeatureSampleTextKey`,
`_kCTFontFeatureSelectorDefaultKey`, `_kCTFontFeatureSelectorIdentifierKey`,
`_kCTFontFeatureSelectorNameKey`, `_kCTFontFeatureSelectorSettingKey`,
`_kCTFontFeatureSettingsAttribute`, `_kCTFontFeatureTooltipTextKey`,
`_kCTFontFeatureTypeExclusiveKey`, `_kCTFontFeatureTypeIdentifierKey`, `_kCTFontFeatureTypeNameKey`,
`_kCTFontFeatureTypeSelectorsKey`, `_kCTFontFeaturesAttribute`, `_kCTFontFixedAdvanceAttribute`,
`_kCTFontFormatAttribute`, `_kCTFontFullNameKey`, `_kCTFontLanguagesAttribute`,
`_kCTFontLicenseNameKey`, `_kCTFontLicenseURLNameKey`, `_kCTFontMacintoshEncodingsAttribute`,
`_kCTFontManagerBundleIdentifier`, `_kCTFontManagerErrorDomain`, `_kCTFontManagerErrorFontURLsKey`,
`_kCTFontManagerRegisteredFontsChangedNotification`, `_kCTFontManufacturerNameKey`,
`_kCTFontMatrixAttribute`, `_kCTFontNameAttribute`, `_kCTFontOpenTypeFeatureTag`,
`_kCTFontOpenTypeFeatureValue`, `_kCTFontOpticalSizeAttribute`, `_kCTFontOrientationAttribute`,
`_kCTFontPostScriptCIDNameKey`, `_kCTFontPostScriptNameKey`, `_kCTFontPriorityAttribute`,
`_kCTFontRegistrationScopeAttribute`, `_kCTFontSampleTextNameKey`, `_kCTFontSizeAttribute`,
`_kCTFontSlantTrait`, `_kCTFontStyleNameAttribute`, `_kCTFontStyleNameKey`,
`_kCTFontSubFamilyNameKey`, `_kCTFontSymbolicTrait`, `_kCTFontTrademarkNameKey`,
`_kCTFontTraitsAttribute`, `_kCTFontURLAttribute`, `_kCTFontUniqueNameKey`,
`_kCTFontVariationAttribute`, `_kCTFontVariationAxesAttribute`,
`_kCTFontVariationAxisDefaultValueKey`, `_kCTFontVariationAxisHiddenKey`,
`_kCTFontVariationAxisIdentifierKey`, `_kCTFontVariationAxisMaximumValueKey`,
`_kCTFontVariationAxisMinimumValueKey`, `_kCTFontVariationAxisNameKey`, `_kCTFontVendorURLNameKey`,
`_kCTFontVersionNameKey`, `_kCTFontWeightTrait`, `_kCTFontWidthTrait`,
`_kCTForegroundColorAttributeName`, `_kCTForegroundColorFromContextAttributeName`,
`_kCTFrameClippingPathsAttributeName`, `_kCTFramePathClippingPathAttributeName`,
`_kCTFramePathFillRuleAttributeName`, `_kCTFramePathWidthAttributeName`,
`_kCTFrameProgressionAttributeName`, `_kCTGlyphInfoAttributeName`,
`_kCTHorizontalInVerticalFormsAttributeName`, `_kCTKernAttributeName`, `_kCTLanguageAttributeName`,
`_kCTLigatureAttributeName`, `_kCTParagraphStyleAttributeName`, `_kCTRubyAnnotationAttributeName`,
`_kCTRubyAnnotationScaleToFitAttributeName`, `_kCTRubyAnnotationSizeFactorAttributeName`,
`_kCTRunDelegateAttributeName`, `_kCTStrokeColorAttributeName`, `_kCTStrokeWidthAttributeName`,
`_kCTSuperscriptAttributeName`, `_kCTTabColumnTerminatorsAttributeName`,
`_kCTTrackingAttributeName`, `_kCTTypesetterOptionAllowUnboundedLayout`,
`_kCTTypesetterOptionForcedEmbeddingLevel`, `_kCTUnderlineColorAttributeName`,
`_kCTUnderlineStyleAttributeName`, `_kCTVerticalFormsAttributeName`,
`_kCTWritingDirectionAttributeName`

## Deprecated, still wanted

Programs built years ago import these, so they stay in the list above. The version is
the macOS release that deprecated the name.

| Name | Since |
|---|---|
| `CTFontCreateWithPlatformFont` | 11.0 |
| `CTFontCreateWithQuickdrawInstance` | 10.15 |
| `CTFontGetPlatformFont` | 11.0 |
| `CTFontManagerCreateFontRequestRunLoopSource` | 11.0 |
| `CTFontManagerRegisterFontsForURLs` | 10.15 |
| `CTFontManagerRegisterGraphicsFont` | 15.0 |
| `CTFontManagerUnregisterFontsForURLs` | 10.15 |
| `CTFontManagerUnregisterGraphicsFont` | 15.0 |
| `CTGetCoreTextVersion` | 11.0 |
| `kCTCharacterShapeAttributeName` | 10.11 |

## Documented, but not for macOS

The documentation names other platforms only, or none. R330 asks for them as well;
we do not build them unless the Mac has them.

`_CTFontManagerCopyRegisteredFontDescriptors`, `_CTFontManagerRegisterFontsWithAssetNames`,
`_CTFontManagerRequestFonts`, `_kCTFontManagerErrorFontAssetNameKey`,
`_kCTFontManagerErrorFontDescriptorsKey`, `_kCTFontRegistrationUserInfoAttribute`,
`_kCTTypesetterOptionDisableBidiProcessing`

## Not in the documentation index

Asked by R330 because names beside them are documented; not a target.

`_kCTFontWeightBlack`, `_kCTFontWeightLight`, `_kCTFontWeightSemibold`
