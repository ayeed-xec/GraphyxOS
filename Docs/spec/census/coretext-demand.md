<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreText: what real programs import

The names that two programs import from
`/System/Library/Frameworks/CoreText.framework/Versions/A/CoreText`, taken from the
demand files in this directory: Keynote 14.4
(`com-apple-iwork-keynote-demand.md`, 152 names) and Gemini
(`com-google-geminimacos-demand.md`, 88 names). Those files were read out of the
programs' own Mach-O files; nothing here is inferred. The Firefox seed
(`firefox-seed.md`) names CoreText as a loaded library but lists no names for it.

171 distinct names: 69 in both programs, 83 only in Keynote, 19 only in Gemini.
114 are functions and 57 are exported constants.

The names lead with an underscore, as in the symbol table. Every one of them is
in Apple's public documentation; none is private.

## Names

### CTFont (45)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTFontCopyAvailableTables` | yes |  |
| `_CTFontCopyCharacterSet` | yes |  |
| `_CTFontCopyDefaultCascadeListForLanguages` | yes | yes |
| `_CTFontCopyDisplayName` | yes |  |
| `_CTFontCopyFamilyName` | yes | yes |
| `_CTFontCopyFeatureSettings` | yes |  |
| `_CTFontCopyFeatures` | yes |  |
| `_CTFontCopyFontDescriptor` | yes | yes |
| `_CTFontCopyFullName` | yes |  |
| `_CTFontCopyGraphicsFont` | yes |  |
| `_CTFontCopyLocalizedName` | yes |  |
| `_CTFontCopyName` | yes |  |
| `_CTFontCopyPostScriptName` | yes | yes |
| `_CTFontCopyTable` | yes | yes |
| `_CTFontCopyTraits` | yes |  |
| `_CTFontCopyVariation` |  | yes |
| `_CTFontCreateCopyWithAttributes` | yes | yes |
| `_CTFontCreateCopyWithSymbolicTraits` | yes | yes |
| `_CTFontCreateForString` | yes |  |
| `_CTFontCreatePathForGlyph` | yes |  |
| `_CTFontCreateUIFontForLanguage` | yes | yes |
| `_CTFontCreateWithFontDescriptor` | yes | yes |
| `_CTFontCreateWithFontDescriptorAndOptions` | yes |  |
| `_CTFontCreateWithGraphicsFont` | yes | yes |
| `_CTFontCreateWithName` | yes | yes |
| `_CTFontCreateWithNameAndOptions` | yes |  |
| `_CTFontDrawGlyphs` | yes | yes |
| `_CTFontGetAdvancesForGlyphs` | yes | yes |
| `_CTFontGetAscent` | yes | yes |
| `_CTFontGetBoundingBox` | yes |  |
| `_CTFontGetBoundingRectsForGlyphs` | yes | yes |
| `_CTFontGetCapHeight` | yes | yes |
| `_CTFontGetDescent` | yes | yes |
| `_CTFontGetGlyphsForCharacters` | yes | yes |
| `_CTFontGetLeading` | yes | yes |
| `_CTFontGetSize` | yes | yes |
| `_CTFontGetSlantAngle` | yes |  |
| `_CTFontGetStringEncoding` | yes |  |
| `_CTFontGetSymbolicTraits` | yes | yes |
| `_CTFontGetTypeID` | yes |  |
| `_CTFontGetUnderlinePosition` | yes |  |
| `_CTFontGetUnderlineThickness` | yes | yes |
| `_CTFontGetUnitsPerEm` |  | yes |
| `_CTFontGetVerticalTranslationsForGlyphs` | yes |  |
| `_CTFontGetXHeight` | yes |  |

### CTFontCollection (3)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTFontCollectionCopyFontAttribute` | yes |  |
| `_CTFontCollectionCreateFromAvailableFonts` | yes |  |
| `_CTFontCollectionCreateMatchingFontDescriptors` | yes |  |

### CTFontDescriptor (11)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTFontDescriptorCopyAttribute` | yes |  |
| `_CTFontDescriptorCopyAttributes` | yes |  |
| `_CTFontDescriptorCopyLocalizedAttribute` | yes |  |
| `_CTFontDescriptorCreateCopyWithAttributes` | yes | yes |
| `_CTFontDescriptorCreateCopyWithFamily` | yes |  |
| `_CTFontDescriptorCreateCopyWithSymbolicTraits` | yes |  |
| `_CTFontDescriptorCreateMatchingFontDescriptor` | yes |  |
| `_CTFontDescriptorCreateMatchingFontDescriptors` | yes | yes |
| `_CTFontDescriptorCreateWithAttributes` | yes | yes |
| `_CTFontDescriptorCreateWithNameAndSize` | yes | yes |
| `_CTFontDescriptorMatchFontDescriptorsWithProgressHandler` | yes |  |

### CTFontManager (6)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTFontManagerCopyAvailableFontFamilyNames` |  | yes |
| `_CTFontManagerCopyAvailablePostScriptNames` |  | yes |
| `_CTFontManagerCreateFontDescriptorsFromURL` | yes |  |
| `_CTFontManagerRegisterFontURLs` |  | yes |
| `_CTFontManagerRegisterFontsForURL` | yes | yes |
| `_CTFontManagerUnregisterFontsForURL` |  | yes |

### CTFrame (3)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTFrameDraw` | yes | yes |
| `_CTFrameGetLineOrigins` | yes | yes |
| `_CTFrameGetLines` | yes | yes |

### CTFramesetter (4)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTFramesetterCreateFrame` | yes | yes |
| `_CTFramesetterCreateWithAttributedString` | yes | yes |
| `_CTFramesetterGetTypesetter` |  | yes |
| `_CTFramesetterSuggestFrameSizeWithConstraints` | yes | yes |

### CTLine (15)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTLineCreateJustifiedLine` | yes |  |
| `_CTLineCreateTruncatedLine` | yes | yes |
| `_CTLineCreateWithAttributedString` | yes | yes |
| `_CTLineDraw` | yes | yes |
| `_CTLineEnumerateCaretOffsets` | yes |  |
| `_CTLineGetBoundsWithOptions` | yes | yes |
| `_CTLineGetGlyphCount` | yes |  |
| `_CTLineGetGlyphRuns` | yes | yes |
| `_CTLineGetImageBounds` | yes |  |
| `_CTLineGetOffsetForStringIndex` | yes | yes |
| `_CTLineGetPenOffsetForFlush` | yes |  |
| `_CTLineGetStringIndexForPosition` | yes | yes |
| `_CTLineGetStringRange` | yes | yes |
| `_CTLineGetTrailingWhitespaceWidth` | yes | yes |
| `_CTLineGetTypographicBounds` | yes | yes |

### CTParagraphStyle (3)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTParagraphStyleCreate` | yes | yes |
| `_CTParagraphStyleGetTypeID` |  | yes |
| `_CTParagraphStyleGetValueForSpecifier` |  | yes |

### CTRubyAnnotation (1)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTRubyAnnotationCreate` | yes |  |

### CTRun (12)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTRunDraw` | yes |  |
| `_CTRunGetAdvances` | yes |  |
| `_CTRunGetAttributes` | yes | yes |
| `_CTRunGetGlyphCount` | yes | yes |
| `_CTRunGetGlyphs` | yes | yes |
| `_CTRunGetImageBounds` | yes |  |
| `_CTRunGetPositions` | yes | yes |
| `_CTRunGetStatus` | yes | yes |
| `_CTRunGetStringIndices` | yes |  |
| `_CTRunGetStringRange` | yes | yes |
| `_CTRunGetTextMatrix` | yes |  |
| `_CTRunGetTypographicBounds` | yes | yes |

### CTRunDelegate (1)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTRunDelegateCreate` | yes | yes |

### CTTextTab (2)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTTextTabCreate` | yes | yes |
| `_CTTextTabGetLocation` | yes |  |

### CTTypesetter (8)

| Name | Keynote | Gemini |
|---|---|---|
| `_CTTypesetterCreateLine` | yes | yes |
| `_CTTypesetterCreateLineWithOffset` | yes |  |
| `_CTTypesetterCreateWithAttributedString` | yes | yes |
| `_CTTypesetterCreateWithAttributedStringAndOptions` | yes |  |
| `_CTTypesetterSuggestClusterBreak` |  | yes |
| `_CTTypesetterSuggestClusterBreakWithOffset` | yes |  |
| `_CTTypesetterSuggestLineBreak` | yes | yes |
| `_CTTypesetterSuggestLineBreakWithOffset` | yes |  |

### constants (57)

| Name | Keynote | Gemini |
|---|---|---|
| `_kCTAdaptiveImageProviderAttributeName` | yes |  |
| `_kCTFontAttributeName` | yes | yes |
| `_kCTFontCascadeListAttribute` | yes | yes |
| `_kCTFontCollectionRemoveDuplicatesOption` | yes |  |
| `_kCTFontDescriptorMatchingDescriptors` | yes |  |
| `_kCTFontDescriptorMatchingError` | yes |  |
| `_kCTFontDescriptorMatchingResult` | yes |  |
| `_kCTFontDescriptorMatchingSourceDescriptor` | yes |  |
| `_kCTFontDescriptorMatchingTotalAssetSize` | yes |  |
| `_kCTFontDescriptorMatchingTotalDownloadedSize` | yes |  |
| `_kCTFontDisplayNameAttribute` | yes |  |
| `_kCTFontDownloadableAttribute` | yes |  |
| `_kCTFontDownloadedAttribute` | yes |  |
| `_kCTFontEnabledAttribute` | yes |  |
| `_kCTFontFamilyNameAttribute` | yes | yes |
| `_kCTFontFamilyNameKey` | yes |  |
| `_kCTFontFeatureSelectorIdentifierKey` | yes |  |
| `_kCTFontFeatureSettingsAttribute` | yes |  |
| `_kCTFontFeatureTypeIdentifierKey` | yes |  |
| `_kCTFontFeatureTypeSelectorsKey` | yes |  |
| `_kCTFontMacintoshEncodingsAttribute` | yes |  |
| `_kCTFontManagerErrorDomain` | yes | yes |
| `_kCTFontManagerRegisteredFontsChangedNotification` | yes |  |
| `_kCTFontNameAttribute` | yes |  |
| `_kCTFontOrientationAttribute` | yes |  |
| `_kCTFontPostScriptNameKey` | yes |  |
| `_kCTFontSizeAttribute` | yes |  |
| `_kCTFontStyleNameAttribute` | yes |  |
| `_kCTFontSymbolicTrait` | yes |  |
| `_kCTFontTraitsAttribute` | yes |  |
| `_kCTFontVariationAttribute` |  | yes |
| `_kCTFontVariationAxisDefaultValueKey` |  | yes |
| `_kCTFontVariationAxisHiddenKey` |  | yes |
| `_kCTFontVariationAxisIdentifierKey` |  | yes |
| `_kCTFontVariationAxisMaximumValueKey` |  | yes |
| `_kCTFontVariationAxisMinimumValueKey` |  | yes |
| `_kCTFontVariationAxisNameKey` |  | yes |
| `_kCTFontWeightTrait` | yes |  |
| `_kCTFontWidthTrait` | yes |  |
| `_kCTForegroundColorAttributeName` | yes | yes |
| `_kCTForegroundColorFromContextAttributeName` | yes | yes |
| `_kCTHorizontalInVerticalFormsAttributeName` | yes |  |
| `_kCTKernAttributeName` | yes | yes |
| `_kCTLanguageAttributeName` |  | yes |
| `_kCTLigatureAttributeName` | yes |  |
| `_kCTParagraphStyleAttributeName` | yes | yes |
| `_kCTRubyAnnotationAttributeName` | yes |  |
| `_kCTRunDelegateAttributeName` | yes | yes |
| `_kCTStrokeColorAttributeName` | yes | yes |
| `_kCTStrokeWidthAttributeName` | yes | yes |
| `_kCTSuperscriptAttributeName` | yes | yes |
| `_kCTTabColumnTerminatorsAttributeName` | yes |  |
| `_kCTTypesetterOptionAllowUnboundedLayout` | yes |  |
| `_kCTUnderlineColorAttributeName` |  | yes |
| `_kCTUnderlineStyleAttributeName` | yes | yes |
| `_kCTVerticalFormsAttributeName` | yes |  |
| `_kCTWritingDirectionAttributeName` | yes |  |
