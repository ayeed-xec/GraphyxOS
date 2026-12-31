/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The classes that are toll-free bridged with CoreFoundation's types, as
 * CoreFoundation calls them. Foundation declares them in full; CoreFoundation is
 * below it and sends only these messages. The type of each is what the function
 * that sends it passes and returns.
 */

#ifndef CFBridgedClasses_h
#define CFBridgedClasses_h

#include <CoreFoundation/CFCalendar.h>
#include <CoreFoundation/CFStream.h>
#include <CoreFoundation/CoreFoundation.h>
#include <objc/NSObject.h>
#include <objc/message.h>
#include <objc/runtime.h>

typedef unsigned short unichar;
typedef double NSTimeInterval;
typedef NSUInteger NSCalendarUnit;
typedef NSUInteger NSStringCompareOptions;
typedef NSInteger NSTimeZoneNameStyle;

typedef struct _NSRange {
    NSUInteger location;
    NSUInteger length;
} NSRange;

static inline NSRange NSMakeRange(NSUInteger location, NSUInteger length)
{
    NSRange range = {location, length};
    return range;
}

@class NSArray, NSDate, NSDictionary, NSLocale, NSNumber, NSString, NSTimeZone;

/* Gives the types their classes; __CFInitialize calls it before it makes the first object. */
CF_PRIVATE void __CFInitializeObjC(void);

/* The autorelease pool around each callout of a run loop. */
CF_EXPORT uintptr_t _CFAutoreleasePoolPush(void);
CF_EXPORT void _CFAutoreleasePoolPop(uintptr_t pool);

/* What CoreFoundation asks of every object. */
@interface NSObject (CFBridging)
- (CFTypeID)_cfTypeID;
- (CFStringRef)_copyDescription;
@end

/* The protocols that the collections and data adopt; Foundation's headers have them too. */
struct _NSZone;

typedef struct {
    unsigned long state;
    id *itemsPtr;
    unsigned long *mutationsPtr;
    unsigned long extra[5];
} NSFastEnumerationState;

@protocol NSCopying
- (id)copyWithZone:(struct _NSZone *)zone;
@end

@protocol NSMutableCopying
- (id)mutableCopyWithZone:(struct _NSZone *)zone;
@end

@protocol NSFastEnumeration
- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length;
@end

@interface NSArray : NSObject <NSCopying, NSMutableCopying, NSFastEnumeration>
- (NSUInteger)count;
- (id)objectAtIndex:(NSUInteger)index;
- (void)getObjects:(id *)objects range:(NSRange)range;
@end

@interface NSMutableArray : NSArray
- (void)addObject:(id)object;
- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second;
- (void)insertObject:(id)object atIndex:(NSUInteger)index;
- (void)removeAllObjects;
- (void)removeObjectAtIndex:(NSUInteger)index;
- (void)replaceObjectsInRange:(NSRange)range withObjects:(id *)objects count:(NSUInteger)count;
- (void)setObject:(id)object atIndex:(NSUInteger)index;
@end

@interface NSDictionary : NSObject <NSCopying, NSMutableCopying, NSFastEnumeration>
- (NSUInteger)count;
- (NSUInteger)countForKey:(id)key;
- (NSUInteger)countForObject:(id)object;
- (BOOL)containsKey:(id)key;
- (BOOL)containsObject:(id)object;
- (id)objectForKey:(id)key;
- (BOOL)__getKey:(id *)actual forKey:(id)key;
- (BOOL)__getValue:(id *)value forKey:(id)key;
- (id)_cfMutableCopy;
- (void)__apply:(void (*)(const void *, const void *, void *))applier context:(void *)context;
- (void)enumerateKeysAndObjectsWithOptions:(NSUInteger)options
                                usingBlock:(void (^)(id, id, BOOL *))block;
- (void)getObjects:(id *)objects andKeys:(id *)keys;
@end

@interface NSMutableDictionary : NSDictionary
- (void)__addObject:(id)object forKey:(id)key;
- (void)__setObject:(id)object forKey:(id)key;
- (void)removeAllObjects;
- (void)removeObjectForKey:(id)key;
- (void)replaceObject:(id)object forKey:(id)key;
@end

@interface NSSet : NSObject <NSCopying, NSMutableCopying, NSFastEnumeration>
- (NSUInteger)count;
- (NSUInteger)countForObject:(id)object;
- (BOOL)containsObject:(id)object;
- (id)member:(id)object;
- (BOOL)__getValue:(id *)value forObj:(id)object;
- (void)__applyValues:(void (*)(const void *, void *))applier context:(void *)context;
- (void)getObjects:(id *)objects;
@end

@interface NSMutableSet : NSSet
- (void)addObject:(id)object;
- (void)removeAllObjects;
- (void)removeObject:(id)object;
- (void)replaceObject:(id)object;
- (void)setObject:(id)object;
@end

/*
 * Foundation's public root classes (ADR-314). CoreFoundation never references their
 * class symbols: it looks them up by name at startup and attaches them as
 * superclasses of __NSCFString and __NSCFNumber when Foundation is linked. In a
 * CoreFoundation-only process these names are only declarations for the message
 * signatures it compiles.
 */
@interface NSString : NSObject
- (NSUInteger)length;
- (unichar)characterAtIndex:(NSUInteger)index;
- (NSString *)substringWithRange:(NSRange)range;
- (id)copy;
- (id)mutableCopy;
- (void)getCharacters:(unichar *)buffer range:(NSRange)range;
- (void)getLineStart:(NSUInteger *)start
                 end:(NSUInteger *)end
         contentsEnd:(NSUInteger *)contentsEnd
            forRange:(NSRange)range;
- (void)getParagraphStart:(NSUInteger *)start
                      end:(NSUInteger *)end
              contentsEnd:(NSUInteger *)contentsEnd
                 forRange:(NSRange)range;
- (CFStringRef)_createSubstringWithRange:(NSRange)range;
- (BOOL)_encodingCantBeStoredInEightBitCFString;
- (const char *)_fastCStringContents:(BOOL)nullTerminated;
- (const unichar *)_fastCharacterContents;
- (CFStringEncoding)_fastestEncodingInCFStringEncoding;
- (CFStringEncoding)_smallestEncodingInCFStringEncoding;
- (BOOL)_getCString:(char *)buffer maxLength:(NSUInteger)length encoding:(CFStringEncoding)encoding;
@end

@interface NSMutableString : NSString
- (void)appendCharacters:(const unichar *)characters length:(NSUInteger)length;
- (void)appendString:(NSString *)string;
- (void)deleteCharactersInRange:(NSRange)range;
- (void)insertString:(NSString *)string atIndex:(NSUInteger)index;
- (void)replaceCharactersInRange:(NSRange)range withString:(NSString *)string;
- (NSUInteger)replaceOccurrencesOfString:(NSString *)target
                              withString:(NSString *)replacement
                                 options:(NSStringCompareOptions)options
                                   range:(NSRange)range;
- (void)setString:(NSString *)string;
- (void)_cfAppendCString:(const unsigned char *)string length:(NSInteger)length;
- (void)_cfCapitalize:(const void *)locale;
- (void)_cfLowercase:(const void *)locale;
- (void)_cfUppercase:(const void *)locale;
- (void)_cfNormalize:(CFStringNormalizationForm)form;
- (void)_cfPad:(CFStringRef)pad length:(uint32_t)length padIndex:(uint32_t)index;
- (void)_cfTrim:(CFStringRef)string;
- (void)_cfTrimWS;
@end

@interface NSAttributedString : NSObject
- (NSUInteger)length;
- (NSString *)string;
- (id)attribute:(NSString *)name atIndex:(NSUInteger)index effectiveRange:(NSRange *)range;
- (id)attribute:(NSString *)name
                  atIndex:(NSUInteger)index
    longestEffectiveRange:(NSRange *)longest
                  inRange:(NSRange)range;
- (NSDictionary *)attributesAtIndex:(NSUInteger)index effectiveRange:(NSRange *)range;
- (NSDictionary *)attributesAtIndex:(NSUInteger)index
              longestEffectiveRange:(NSRange *)longest
                            inRange:(NSRange)range;
- (NSAttributedString *)_createAttributedSubstringWithRange:(NSRange)range;
@end

@interface NSMutableAttributedString : NSAttributedString
- (NSMutableString *)mutableString;
- (void)addAttribute:(NSString *)name value:(id)value range:(NSRange)range;
- (void)addAttributes:(NSDictionary *)attributes range:(NSRange)range;
- (void)beginEditing;
- (void)endEditing;
- (void)removeAttribute:(NSString *)name range:(NSRange)range;
- (void)replaceCharactersInRange:(NSRange)range withAttributedString:(NSAttributedString *)string;
- (void)replaceCharactersInRange:(NSRange)range withString:(NSString *)string;
- (void)setAttributes:(NSDictionary *)attributes range:(NSRange)range;
@end

@interface NSCharacterSet : NSObject
- (BOOL)hasMemberInPlane:(uint8_t)plane;
- (NSCharacterSet *)invertedSet;
- (BOOL)longCharacterIsMember:(UTF32Char)character;
- (CFCharacterSetRef)_expandedCFCharacterSet;
- (CFDataRef)_retainedBitmapRepresentation;
@end

@interface NSMutableCharacterSet : NSCharacterSet
- (void)addCharactersInRange:(NSRange)range;
- (void)addCharactersInString:(NSString *)string;
- (void)formIntersectionWithCharacterSet:(NSCharacterSet *)other;
- (void)formUnionWithCharacterSet:(NSCharacterSet *)other;
- (void)invert;
- (void)removeCharactersInRange:(NSRange)range;
- (void)removeCharactersInString:(NSString *)string;
@end

@interface NSData : NSObject <NSCopying, NSMutableCopying>
- (NSUInteger)length;
- (const void *)bytes;
- (void)getBytes:(void *)buffer range:(NSRange)range;
@end

@interface NSMutableData : NSData
- (void *)mutableBytes;
- (void)appendBytes:(const void *)bytes length:(NSUInteger)length;
- (void)increaseLengthBy:(NSUInteger)extra;
- (void)replaceBytesInRange:(NSRange)range withBytes:(const void *)bytes length:(NSUInteger)length;
- (void)setLength:(NSUInteger)length;
@end

@interface NSValue : NSObject
- (void)getValue:(void *)value;
- (const char *)objCType;
@end

@interface NSNumber : NSValue
- (BOOL)boolValue;
- (CFComparisonResult)compare:(NSNumber *)other;
- (CFNumberType)_cfNumberType;
- (Boolean)_getValue:(void *)value forType:(CFNumberType)type;
- (CFComparisonResult)_reverseCompare:(NSNumber *)other;
@end

@interface NSDate : NSObject
- (CFComparisonResult)compare:(NSDate *)other;
- (NSTimeInterval)timeIntervalSinceDate:(NSDate *)other;
- (NSTimeInterval)timeIntervalSinceReferenceDate;
@end

@interface NSError : NSObject
- (NSInteger)code;
- (NSString *)domain;
- (NSDictionary *)userInfo;
- (NSString *)localizedDescription;
- (NSString *)localizedFailureReason;
@end

@interface NSLocale : NSObject
- (NSString *)localeIdentifier;
- (id)objectForKey:(id)key;
- (CFStringRef)_copyDisplayNameForKey:(id)key value:(id)value;
- (BOOL)_doesNotRequireSpecialCaseHandling;
- (void)_setDoesNotRequireSpecialCaseHandling;
- (CFDictionaryRef)_prefs;
@end

@interface NSTimeZone : NSObject
- (NSString *)name;
- (NSData *)data;
- (NSString *)localizedName:(NSTimeZoneNameStyle)style locale:(NSLocale *)locale;
- (NSTimeInterval)_daylightSavingTimeOffsetForAbsoluteTime:(CFAbsoluteTime)time;
- (NSTimeInterval)_nextDaylightSavingTimeTransitionAfterAbsoluteTime:(CFAbsoluteTime)time;
@end

@interface NSCalendar : NSObject
- (NSString *)calendarIdentifier;
- (NSUInteger)firstWeekday;
- (void)setFirstWeekday:(NSUInteger)weekday;
- (NSUInteger)minimumDaysInFirstWeek;
- (void)setMinimumDaysInFirstWeek:(NSUInteger)days;
- (void)setLocale:(NSLocale *)locale;
- (void)setTimeZone:(NSTimeZone *)zone;
- (CFDateRef)_copyGregorianStartDate;
- (void)_setGregorianStartDate:(NSDate *)date;
- (CFLocaleRef)_copyLocale;
- (CFTimeZoneRef)_copyTimeZone;
- (CFRange)_maximumRangeOfUnit:(NSCalendarUnit)unit;
- (CFRange)_minimumRangeOfUnit:(NSCalendarUnit)unit;
- (CFRange)_rangeOfUnit:(NSCalendarUnit)smaller
                 inUnit:(NSCalendarUnit)bigger
                  forAT:(CFAbsoluteTime)time;
- (CFIndex)_ordinalityOfUnit:(NSCalendarUnit)smaller
                      inUnit:(NSCalendarUnit)bigger
                       forAT:(CFAbsoluteTime)time;
- (BOOL)_rangeOfUnit:(NSCalendarUnit)unit
           startTime:(CFAbsoluteTime *)start
            interval:(CFTimeInterval *)interval
               forAT:(CFAbsoluteTime)time;
- (BOOL)_composeAbsoluteTime:(CFAbsoluteTime *)
                        time:(const unsigned char *)components
                            :(va_list)values;
- (BOOL)_decomposeAbsoluteTime:(CFAbsoluteTime)
                          time:(const unsigned char *)components
                              :(va_list)values;
- (BOOL)_addComponents:(CFAbsoluteTime *)
                  time:(CFOptionFlags)options
                      :(const unsigned char *)components
                      :(va_list)values;
- (BOOL)_diffComponents:(CFAbsoluteTime)
                  start:(CFAbsoluteTime)result
                       :(CFOptionFlags)options
                       :(const unsigned char *)components
                       :(va_list)values;
@end

@interface NSTimer : NSObject
- (void)invalidate;
- (BOOL)isValid;
- (NSTimeInterval)timeInterval;
- (NSTimeInterval)tolerance;
- (void)setTolerance:(NSTimeInterval)tolerance;
- (CFAbsoluteTime)_cffireTime;
@end

@interface NSMachPort : NSObject
- (void)invalidate;
- (BOOL)isValid;
- (uint32_t)machPort;
@end

@interface NSURL : NSObject
- (NSURL *)absoluteURL;
- (NSURL *)baseURL;
- (NSString *)relativeString;
- (NSString *)scheme;
- (NSString *)host;
- (NSNumber *)port;
- (NSString *)user;
- (NSString *)password;
- (NSString *)query;
- (NSString *)fragment;
- (BOOL)isFileReferenceURL;
- (CFURLRef)_cfurl;
@end

@interface NSNull : NSObject
+ (NSNull *)null;
@end

@interface NSException : NSObject {
  @package
    NSString *_name;
    NSString *_reason;
    NSDictionary *_userInfo;
}
+ (NSException *)exceptionWithName:(NSString *)name
                            reason:(NSString *)reason
                          userInfo:(NSDictionary *)userInfo;
+ (void)raise:(NSString *)name format:(NSString *)format, ...;
+ (void)raise:(NSString *)name format:(NSString *)format arguments:(va_list)arguments;
- (id)initWithName:(NSString *)name reason:(NSString *)reason userInfo:(NSDictionary *)userInfo;
- (NSString *)name;
- (NSString *)reason;
- (NSDictionary *)userInfo;
- (void)raise;
@end

/* The class of the objects of a type that has no class of its own. */
__attribute__((visibility("hidden")))
@interface __NSCFType : NSObject
@end

/* The classes of the collections and data that CoreFoundation's own functions make. */
__attribute__((visibility("hidden")))
@interface __NSCFArray : NSMutableArray
@end

__attribute__((visibility("hidden")))
@interface __NSCFDictionary : NSMutableDictionary
@end

__attribute__((visibility("hidden")))
@interface __NSCFSet : NSMutableSet
@end

__attribute__((visibility("hidden")))
@interface __NSCFData : NSMutableData
@end

/* NSError is its superclass when there is a Foundation (ADR-500). */
__attribute__((visibility("hidden")))
@interface __NSCFError : NSObject
@end

@interface NSStream : NSObject
- (void)open;
- (void)close;
- (id)propertyForKey:(NSString *)key;
- (BOOL)setProperty:(id)property forKey:(NSString *)key;
- (CFStreamStatus)streamStatus;
- (NSError *)streamError;
- (CFStreamError)_cfStreamError;
@end

@interface NSInputStream : NSStream
- (BOOL)getBuffer:(uint8_t **)buffer length:(NSUInteger *)length;
- (BOOL)hasBytesAvailable;
- (NSInteger)read:(uint8_t *)buffer maxLength:(NSUInteger)length;
@end

@interface NSOutputStream : NSStream
- (BOOL)hasSpaceAvailable;
- (NSInteger)write:(const uint8_t *)buffer maxLength:(NSUInteger)length;
@end

#endif /* CFBridgedClasses_h */
