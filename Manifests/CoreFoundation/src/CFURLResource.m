/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The resource properties of a CFURL: CFURLCopyResourcePropertyForKey() and
 * the functions around it. CFURL.h documents them; the pinned base answers
 * them from Swift, and macOS from a private framework.
 *
 * One getattrlist() reads everything the kernel knows of a file, and one more
 * everything of its volume. The URL keeps both answers, so a second property
 * costs no system call, until the caller clears the cache: what CFURL.h says
 * of CFURL, which unlike NSURL never drops a value by itself.
 *
 * A property this system has no source for, such as the type identifier that
 * Launch Services gives, is not available: the call succeeds with NULL.
 */

#include "CoreFoundation_Prefix.h"

#include "CFInternal.h"
#include "CFRuntime_Internal.h"
#include <CoreFoundation/CFURLPriv.h>
#include <CoreFoundation/CoreFoundation.h>

#include <dispatch/dispatch.h>
#include <errno.h>
#include <os/lock.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/vnode.h>
#include <sys/xattr.h>
#include <unistd.h>
#include <uuid/uuid.h>

/* The keys CFURL.h declares since macOS 11 that the base does not define. */
CONST_STRING_DECL(kCFURLFileContentIdentifierKey, "NSURLFileContentIdentifierKey")
CONST_STRING_DECL(kCFURLMayShareFileContentKey, "NSURLMayShareFileContentKey")
CONST_STRING_DECL(kCFURLMayHaveExtendedAttributesKey, "NSURLMayHaveExtendedAttributesKey")
CONST_STRING_DECL(kCFURLIsPurgeableKey, "NSURLIsPurgeableKey")
CONST_STRING_DECL(kCFURLIsSparseKey, "NSURLIsSparseKey")

/* Finder information: a 16 byte structure that starts with the type and the
 * creator of a file, then flags, all big-endian; folders have the flags at the
 * same place. */
enum {
    kFinderInfoLength = 32,
    kFinderFlagsOffset = 8,
    kFinderLabelMask = 0x000e,
    kFinderLabelShift = 1,
    kFinderHiddenExtension = 0x0010,
    kFinderIsPackage = 0x2000,
    kFinderIsAlias = 0x8000,
};

#define BACKUP_EXCLUSION_XATTR "com.apple.metadata:com_apple_backup_excludeItem"
#define TAGS_XATTR "com.apple.metadata:_kMDItemUserTags"

typedef struct {
    attribute_set_t returned;
    CFStringRef name; /* retained */
    CFStringRef path; /* canonical, retained */
    fsid_t fsid;
    fsobj_type_t type;
    struct timespec created, modified, changed, accessed, added;
    uint8_t finderInfo[kFinderInfoLength];
    uint32_t flags;
    uint32_t generation;
    uint32_t documentID;
    uint32_t access;
    uint64_t fileID;
    uint32_t linkCount;
    uint32_t mountStatus;
    uint32_t blockSize;
    off_t totalSize, totalAllocated, dataSize, dataAllocated;
    uint64_t cloneID;
    uint64_t extendedFlags;
} FileAttributes;

typedef struct {
    attribute_set_t returned;
    CFStringRef name;       /* retained */
    CFStringRef mountPoint; /* retained */
    CFStringRef format;     /* retained */
    struct timespec created;
    off_t size, available;
    uint32_t objects;
    int64_t maximumFileSize;
    uint32_t mountFlags;
    vol_capabilities_attr_t capabilities;
    uuid_t uuid;
} VolumeAttributes;

typedef struct {
    CFRuntimeBase base;
    os_unfair_lock lock;
    Boolean hasFile, hasVolume;
    FileAttributes file;
    VolumeAttributes volume;
    CFMutableDictionaryRef attributes; /* values read from extended attributes */
    CFMutableDictionaryRef temporary;  /* the caller's own values */
} ResourceInfo;

typedef enum {
    kFromFile,
    kFromVolume,
    kFromExtendedAttribute,
    kUnavailable,
} Source;

typedef CFTypeRef (*Copy)(CFURLRef url, const ResourceInfo *info, uintptr_t argument);
/* Returns 0 or an errno value. */
typedef int (*Set)(CFURLRef url, const char *path, ResourceInfo *info, CFTypeRef value,
                   uintptr_t argument);

typedef struct {
    const CFStringRef *key;
    Source source;
    Copy copy;
    Set set;
    uintptr_t argument;
} Property;

#pragma mark - What a URL keeps

static void dropFile(ResourceInfo *info)
{
    if (!info->hasFile)
        return;
    if (info->file.name)
        CFRelease(info->file.name);
    if (info->file.path)
        CFRelease(info->file.path);
    memset(&info->file, 0, sizeof info->file);
    info->hasFile = false;
}

static void dropVolume(ResourceInfo *info)
{
    if (!info->hasVolume)
        return;
    if (info->volume.name)
        CFRelease(info->volume.name);
    if (info->volume.mountPoint)
        CFRelease(info->volume.mountPoint);
    if (info->volume.format)
        CFRelease(info->volume.format);
    memset(&info->volume, 0, sizeof info->volume);
    info->hasVolume = false;
}

static void dropDictionary(CFMutableDictionaryRef *dictionary)
{
    if (*dictionary)
        CFRelease(*dictionary);
    *dictionary = NULL;
}

static void finalizeInfo(CFTypeRef cf)
{
    ResourceInfo *info = (ResourceInfo *)cf;
    dropFile(info);
    dropVolume(info);
    dropDictionary(&info->attributes);
    dropDictionary(&info->temporary);
}

static const CFRuntimeClass infoClass = {
    .className = "CFURLResourceInfo",
    .finalize = finalizeInfo,
};

/* The information kept with `url`, made at the first call. Another thread may
 * make one at the same time; the URL keeps the first. */
static ResourceInfo *infoOf(CFURLRef url)
{
    ResourceInfo *info = __CFURLResourceInfoPtr(url);
    if (info)
        return info;
    static CFTypeID type;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
      type = _CFRuntimeRegisterClass(&infoClass);
    });
    info = (ResourceInfo *)_CFRuntimeCreateInstance(
        kCFAllocatorSystemDefault, type, sizeof(ResourceInfo) - sizeof(CFRuntimeBase), NULL);
    if (!info)
        return NULL;
    info->lock = OS_UNFAIR_LOCK_INIT;
    __CFURLSetResourceInfoPtr(url, info);
    CFRelease(info);
    return __CFURLResourceInfoPtr(url);
}

#pragma mark - Reading

typedef struct {
    const uint8_t *next, *end;
} Cursor;

static void take(Cursor *cursor, void *to, size_t length)
{
    if ((size_t)(cursor->end - cursor->next) < length) {
        memset(to, 0, length);
        cursor->next = cursor->end;
        return;
    }
    memcpy(to, cursor->next, length);
    /* The kernel packs every attribute at a multiple of four bytes. */
    size_t step = (length + 3) & ~(size_t)3;
    size_t left = (size_t)(cursor->end - cursor->next);
    cursor->next += step < left ? step : left;
}

static CFStringRef takeString(Cursor *cursor)
{
    const uint8_t *at = cursor->next;
    attrreference_t where;
    take(cursor, &where, sizeof where);
    if (where.attr_length == 0 || where.attr_dataoffset < (int32_t)sizeof where)
        return NULL;
    if ((size_t)(cursor->end - at) < (size_t)where.attr_dataoffset + where.attr_length)
        return NULL;
    const char *text = (const char *)at + where.attr_dataoffset;
    size_t length = strnlen(text, where.attr_length);
    return length ? CFStringCreateWithBytes(kCFAllocatorSystemDefault, (const UInt8 *)text,
                                            (CFIndex)length, kCFStringEncodingUTF8, false)
                  : NULL;
}

/* The end of what the kernel wrote; the caller's buffer may be longer. */
static Cursor answer(const void *buffer, size_t capacity, attribute_set_t *returned)
{
    uint32_t length;
    memcpy(&length, buffer, sizeof length);
    if (length > capacity)
        length = (uint32_t)capacity;
    Cursor cursor = {(const uint8_t *)buffer + sizeof length, (const uint8_t *)buffer + length};
    take(&cursor, returned, sizeof *returned);
    return cursor;
}

/* Room for the fixed part, a name and a path. */
#define ANSWER_LENGTH (1024 + 3 * (NAME_MAX + 1) + MAXPATHLEN)

static int readFile(const char *path, FileAttributes *file)
{
    struct attrlist wanted = {
        .bitmapcount = ATTR_BIT_MAP_COUNT,
        .commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_NAME | ATTR_CMN_FSID | ATTR_CMN_OBJTYPE |
                      ATTR_CMN_CRTIME | ATTR_CMN_MODTIME | ATTR_CMN_CHGTIME | ATTR_CMN_ACCTIME |
                      ATTR_CMN_FNDRINFO | ATTR_CMN_FLAGS | ATTR_CMN_GEN_COUNT |
                      ATTR_CMN_DOCUMENT_ID | ATTR_CMN_USERACCESS | ATTR_CMN_FILEID |
                      ATTR_CMN_FULLPATH | ATTR_CMN_ADDEDTIME,
        .dirattr = ATTR_DIR_LINKCOUNT | ATTR_DIR_MOUNTSTATUS | ATTR_DIR_IOBLOCKSIZE,
        .fileattr = ATTR_FILE_LINKCOUNT | ATTR_FILE_TOTALSIZE | ATTR_FILE_ALLOCSIZE |
                    ATTR_FILE_IOBLOCKSIZE | ATTR_FILE_DATALENGTH | ATTR_FILE_DATAALLOCSIZE,
        .forkattr = ATTR_CMNEXT_CLONEID | ATTR_CMNEXT_EXT_FLAGS,
    };
    uint32_t buffer[ANSWER_LENGTH / sizeof(uint32_t)];
    if (getattrlist(path, &wanted, buffer, sizeof buffer,
                    FSOPT_NOFOLLOW | FSOPT_PACK_INVAL_ATTRS | FSOPT_ATTR_CMN_EXTENDED) != 0)
        return errno;
    memset(file, 0, sizeof *file);
    Cursor at = answer(buffer, sizeof buffer, &file->returned);
    file->name = takeString(&at);
    take(&at, &file->fsid, sizeof file->fsid);
    take(&at, &file->type, sizeof file->type);
    take(&at, &file->created, sizeof file->created);
    take(&at, &file->modified, sizeof file->modified);
    take(&at, &file->changed, sizeof file->changed);
    take(&at, &file->accessed, sizeof file->accessed);
    take(&at, file->finderInfo, sizeof file->finderInfo);
    take(&at, &file->flags, sizeof file->flags);
    take(&at, &file->generation, sizeof file->generation);
    take(&at, &file->documentID, sizeof file->documentID);
    take(&at, &file->access, sizeof file->access);
    take(&at, &file->fileID, sizeof file->fileID);
    file->path = takeString(&at);
    take(&at, &file->added, sizeof file->added);
    take(&at, &file->linkCount, sizeof file->linkCount);
    if (file->type == VDIR) {
        take(&at, &file->mountStatus, sizeof file->mountStatus);
        take(&at, &file->blockSize, sizeof file->blockSize);
    }
    else {
        take(&at, &file->totalSize, sizeof file->totalSize);
        take(&at, &file->totalAllocated, sizeof file->totalAllocated);
        take(&at, &file->blockSize, sizeof file->blockSize);
        take(&at, &file->dataSize, sizeof file->dataSize);
        take(&at, &file->dataAllocated, sizeof file->dataAllocated);
    }
    take(&at, &file->cloneID, sizeof file->cloneID);
    take(&at, &file->extendedFlags, sizeof file->extendedFlags);
    return 0;
}

static CFStringRef pathString(const char *path)
{
    return CFStringCreateWithFileSystemRepresentation(kCFAllocatorSystemDefault, path);
}

static int readVolume(const char *path, const FileAttributes *file, VolumeAttributes *volume)
{
    char directory[MAXPATHLEN];
    if (file->type == VLNK) {
        /* statfs() follows a link: ask the directory that holds it. */
        size_t length = strlcpy(directory, path, sizeof directory);
        while (length > 1 && directory[length - 1] == '/')
            length--;
        while (length > 0 && directory[length - 1] != '/')
            length--;
        if (length == 0)
            directory[length++] = '.';
        directory[length] = '\0';
        path = directory;
    }
    struct statfs mount;
    if (statfs(path, &mount) != 0)
        return errno;
    struct attrlist wanted = {
        .bitmapcount = ATTR_BIT_MAP_COUNT,
        .commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_CRTIME,
        .volattr = ATTR_VOL_INFO | ATTR_VOL_SIZE | ATTR_VOL_SPACEAVAIL | ATTR_VOL_OBJCOUNT |
                   ATTR_VOL_NAME | ATTR_VOL_CAPABILITIES | ATTR_VOL_UUID,
    };
    uint32_t buffer[ANSWER_LENGTH / sizeof(uint32_t)];
    if (getattrlist(mount.f_mntonname, &wanted, buffer, sizeof buffer, FSOPT_PACK_INVAL_ATTRS) != 0)
        return errno;
    memset(volume, 0, sizeof *volume);
    Cursor at = answer(buffer, sizeof buffer, &volume->returned);
    take(&at, &volume->created, sizeof volume->created);
    take(&at, &volume->size, sizeof volume->size);
    take(&at, &volume->available, sizeof volume->available);
    take(&at, &volume->objects, sizeof volume->objects);
    volume->name = takeString(&at);
    take(&at, &volume->capabilities, sizeof volume->capabilities);
    take(&at, volume->uuid, sizeof volume->uuid);
    volume->mountFlags = mount.f_flags;
    volume->mountPoint = pathString(mount.f_mntonname);
    volume->format = pathString(mount.f_fstypename);
    long bits = pathconf(mount.f_mntonname, _PC_FILESIZEBITS);
    if (bits > 1 && bits <= 64)
        volume->maximumFileSize = (int64_t)((1ULL << (bits - 1)) - 1);
    return 0;
}

/* The property list in an extended attribute, or NULL. */
static CFPropertyListRef copyAttributeList(const char *path, const char *name)
{
    ssize_t length = getxattr(path, name, NULL, 0, 0, XATTR_NOFOLLOW);
    if (length <= 0)
        return NULL;
    CFMutableDataRef data = CFDataCreateMutable(kCFAllocatorSystemDefault, 0);
    if (!data)
        return NULL;
    CFDataSetLength(data, length);
    CFPropertyListRef list = NULL;
    /* An attribute that grew since does not fit and is an error, not a cut. */
    length = getxattr(path, name, CFDataGetMutableBytePtr(data), (size_t)length, 0, XATTR_NOFOLLOW);
    if (length > 0) {
        CFDataSetLength(data, length);
        list = CFPropertyListCreateWithData(kCFAllocatorSystemDefault, data,
                                            kCFPropertyListImmutable, NULL, NULL);
    }
    CFRelease(data);
    return list;
}

static int setAttributeList(const char *path, const char *name, CFPropertyListRef list)
{
    if (!list) {
        if (removexattr(path, name, XATTR_NOFOLLOW) == 0 || errno == ENOATTR)
            return 0;
        return errno;
    }
    CFDataRef data = CFPropertyListCreateData(kCFAllocatorSystemDefault, list,
                                              kCFPropertyListBinaryFormat_v1_0, 0, NULL);
    if (!data)
        return EINVAL;
    int error = setxattr(path, name, CFDataGetBytePtr(data), (size_t)CFDataGetLength(data), 0,
                         XATTR_NOFOLLOW) == 0
                    ? 0
                    : errno;
    CFRelease(data);
    return error;
}

#pragma mark - Values

static CFTypeRef boolean(Boolean value)
{
    return CFRetain(value ? kCFBooleanTrue : kCFBooleanFalse);
}

static CFTypeRef number(int64_t value)
{
    return CFNumberCreate(kCFAllocatorSystemDefault, kCFNumberSInt64Type, &value);
}

static CFTypeRef date(struct timespec time)
{
    CFAbsoluteTime seconds = (CFAbsoluteTime)time.tv_sec - kCFAbsoluteTimeIntervalSince1970;
    return CFDateCreate(kCFAllocatorSystemDefault, seconds + 1.0e-9 * (CFAbsoluteTime)time.tv_nsec);
}

static CFTypeRef retained(CFTypeRef value)
{
    return value ? CFRetain(value) : NULL;
}

static Boolean has(const FileAttributes *file, attrgroup_t common)
{
    return (file->returned.commonattr & common) != 0;
}

static uint16_t finderFlags(const FileAttributes *file)
{
    return (uint16_t)(file->finderInfo[kFinderFlagsOffset] << 8 |
                      file->finderInfo[kFinderFlagsOffset + 1]);
}

static CFTypeRef copyName(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return retained(info->file.name);
}

static CFTypeRef copyLocalizedName(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    CFStringRef name = info->file.name;
    if (!name || !(finderFlags(&info->file) & kFinderHiddenExtension))
        return retained(name);
    CFRange dot;
    if (!CFStringFindWithOptions(name, CFSTR("."), CFRangeMake(0, CFStringGetLength(name)),
                                 kCFCompareBackwards, &dot) ||
        dot.location == 0)
        return CFRetain(name);
    return CFStringCreateWithSubstring(kCFAllocatorSystemDefault, name,
                                       CFRangeMake(0, dot.location));
}

static CFTypeRef copyIsType(CFURLRef url, const ResourceInfo *info, uintptr_t type)
{
    return boolean(info->file.type == type);
}

static CFTypeRef copyIsAlias(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return boolean(info->file.type == VLNK ||
                   (info->file.type == VREG && finderFlags(&info->file) & kFinderIsAlias));
}

static Boolean nameEndsWith(CFStringRef name, CFStringRef extension)
{
    CFIndex length = CFStringGetLength(name), tail = CFStringGetLength(extension);
    return length > tail &&
           CFStringCompareWithOptions(name, extension, CFRangeMake(length - tail, tail),
                                      kCFCompareCaseInsensitive) == kCFCompareEqualTo;
}

static CFTypeRef copyIsApplication(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    const FileAttributes *file = &info->file;
    return boolean(file->type == VDIR && file->name && nameEndsWith(file->name, CFSTR(".app")));
}

/* A directory the system shows as one item. The types that programs declare
 * need Launch Services; these are the system's own. */
static CFTypeRef copyIsPackage(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    const FileAttributes *file = &info->file;
    if (file->type != VDIR)
        return boolean(false);
    if (finderFlags(file) & kFinderIsPackage)
        return boolean(true);
    const CFStringRef extensions[] = {
        CFSTR(".app"),  CFSTR(".appex"),  CFSTR(".bundle"),          CFSTR(".component"),
        CFSTR(".dext"), CFSTR(".kext"),   CFSTR(".mdimporter"),      CFSTR(".mpkg"),
        CFSTR(".pkg"),  CFSTR(".plugin"), CFSTR(".prefPane"),        CFSTR(".qlgenerator"),
        CFSTR(".rtfd"), CFSTR(".saver"),  CFSTR(".systemextension"), CFSTR(".xpc"),
    };
    for (size_t i = 0; file->name && i < sizeof extensions / sizeof *extensions; i++)
        if (nameEndsWith(file->name, extensions[i]))
            return boolean(true);
    return boolean(false);
}

static CFTypeRef copyIsVolume(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return boolean(info->file.type == VDIR &&
                   (info->file.mountStatus & DIR_MNTSTATUS_MNTPOINT) != 0);
}

static CFTypeRef copyIsTrigger(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return boolean((info->file.mountStatus & DIR_MNTSTATUS_TRIGGER) != 0);
}

static CFTypeRef copyFlag(CFURLRef url, const ResourceInfo *info, uintptr_t flag)
{
    return boolean((info->file.flags & flag) != 0);
}

static CFTypeRef copyIsHidden(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    CFStringRef name = info->file.name;
    return boolean(
        (info->file.flags & UF_HIDDEN) != 0 ||
        (name && CFStringGetLength(name) > 1 && CFStringGetCharacterAtIndex(name, 0) == '.'));
}

static CFTypeRef copyHasHiddenExtension(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return boolean((finderFlags(&info->file) & kFinderHiddenExtension) != 0);
}

static CFIndex label(const ResourceInfo *info)
{
    return (finderFlags(&info->file) & kFinderLabelMask) >> kFinderLabelShift;
}

static CFTypeRef copyLabelNumber(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return number(label(info));
}

static CFTypeRef copyLabelName(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    const CFStringRef names[] = {
        CFSTR("None"), CFSTR("Gray"),   CFSTR("Green"), CFSTR("Purple"),
        CFSTR("Blue"), CFSTR("Yellow"), CFSTR("Red"),   CFSTR("Orange"),
    };
    return CFRetain(names[label(info)]);
}

/* The dates, by the attribute that says whether the file system has one. */
static CFTypeRef copyDate(CFURLRef url, const ResourceInfo *info, uintptr_t attribute)
{
    const FileAttributes *file = &info->file;
    if (!has(file, (attrgroup_t)attribute))
        return NULL;
    switch (attribute) {
    case ATTR_CMN_CRTIME:
        return date(file->created);
    case ATTR_CMN_MODTIME:
        return date(file->modified);
    case ATTR_CMN_CHGTIME:
        return date(file->changed);
    case ATTR_CMN_ACCTIME:
        return date(file->accessed);
    /* Zero is a file system that does not keep it. */
    default:
        return file->added.tv_sec ? date(file->added) : NULL;
    }
}

static CFTypeRef copyLinkCount(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return number(info->file.linkCount);
}

static CFTypeRef copyBlockSize(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return info->file.blockSize ? number(info->file.blockSize) : NULL;
}

static CFTypeRef copyAccess(CFURLRef url, const ResourceInfo *info, uintptr_t right)
{
    return boolean((info->file.access & right) != 0);
}

/* The sizes, which directories do not have. */
static CFTypeRef copySize(CFURLRef url, const ResourceInfo *info, uintptr_t attribute)
{
    const FileAttributes *file = &info->file;
    if (!(file->returned.fileattr & attribute))
        return NULL;
    switch (attribute) {
    case ATTR_FILE_TOTALSIZE:
        return number(file->totalSize);
    case ATTR_FILE_ALLOCSIZE:
        return number(file->totalAllocated);
    case ATTR_FILE_DATALENGTH:
        return number(file->dataSize);
    default:
        return number(file->dataAllocated);
    }
}

static CFTypeRef copyResourceType(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    switch (info->file.type) {
    case VREG:
        return CFRetain(kCFURLFileResourceTypeRegular);
    case VDIR:
        return CFRetain(kCFURLFileResourceTypeDirectory);
    case VLNK:
        return CFRetain(kCFURLFileResourceTypeSymbolicLink);
    case VSOCK:
        return CFRetain(kCFURLFileResourceTypeSocket);
    case VFIFO:
        return CFRetain(kCFURLFileResourceTypeNamedPipe);
    case VBLK:
        return CFRetain(kCFURLFileResourceTypeBlockSpecial);
    case VCHR:
        return CFRetain(kCFURLFileResourceTypeCharacterSpecial);
    default:
        return CFRetain(kCFURLFileResourceTypeUnknown);
    }
}

static CFTypeRef bytes(const void *from, size_t length)
{
    return CFDataCreate(kCFAllocatorSystemDefault, from, (CFIndex)length);
}

/* The identifiers a program can only compare. */
static CFTypeRef copyFileIdentifier(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    struct {
        fsid_t volume;
        uint64_t file;
    } identifier = {info->file.fsid, info->file.fileID};
    return bytes(&identifier, sizeof identifier);
}

static CFTypeRef copyVolumeIdentifier(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return bytes(&info->file.fsid, sizeof info->file.fsid);
}

static CFTypeRef copyGeneration(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    const FileAttributes *file = &info->file;
    if (!has(file, ATTR_CMN_GEN_COUNT) || file->generation == 0)
        return NULL;
    struct {
        uint64_t file, generation;
    } identifier = {file->fileID, file->generation};
    return bytes(&identifier, sizeof identifier);
}

static CFTypeRef copyDocumentID(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    const FileAttributes *file = &info->file;
    return has(file, ATTR_CMN_DOCUMENT_ID) && file->documentID ? number(file->documentID) : NULL;
}

static CFTypeRef copyContentID(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    const FileAttributes *file = &info->file;
    return (file->returned.forkattr & ATTR_CMNEXT_CLONEID) && file->cloneID
               ? number((int64_t)file->cloneID)
               : NULL;
}

static CFTypeRef copyExtendedFlag(CFURLRef url, const ResourceInfo *info, uintptr_t flag)
{
    const FileAttributes *file = &info->file;
    if (!(file->returned.forkattr & ATTR_CMNEXT_EXT_FLAGS))
        return NULL;
    return boolean((file->extendedFlags & flag) != 0);
}

/* A file system that does not say may have them: false would be a promise. */
static CFTypeRef copyMayHaveAttributes(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    const FileAttributes *file = &info->file;
    return boolean(!(file->returned.forkattr & ATTR_CMNEXT_EXT_FLAGS) ||
                   !(file->extendedFlags & EF_NO_XATTRS));
}

static CFTypeRef copyCanonicalPath(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return retained(info->file.path);
}

static CFTypeRef copyPath(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    CFURLRef absolute = CFURLCopyAbsoluteURL(url);
    if (!absolute)
        return NULL;
    CFStringRef path = CFURLCopyFileSystemPath(absolute, kCFURLPOSIXPathStyle);
    CFRelease(absolute);
    return path;
}

static CFTypeRef copyParent(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    if (info->file.path && CFEqual(info->file.path, CFSTR("/")))
        return NULL;
    CFURLRef absolute = CFURLCopyAbsoluteURL(url);
    if (!absolute)
        return NULL;
    CFURLRef parent = CFURLCreateCopyDeletingLastPathComponent(kCFAllocatorSystemDefault, absolute);
    CFRelease(absolute);
    return parent;
}

/* Files in the cloud: nothing on this system syncs any. */
static CFTypeRef copyFalse(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return boolean(false);
}

#pragma mark - Values of the volume

static CFTypeRef copyVolumeURL(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    if (!info->volume.mountPoint)
        return NULL;
    return CFURLCreateWithFileSystemPath(kCFAllocatorSystemDefault, info->volume.mountPoint,
                                         kCFURLPOSIXPathStyle, true);
}

/* A volume without a name of its own has that of its mount point. */
static CFTypeRef copyVolumeName(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    if (info->volume.name)
        return CFRetain(info->volume.name);
    CFURLRef mount = copyVolumeURL(url, info, 0);
    if (!mount)
        return NULL;
    CFStringRef name = CFURLCopyLastPathComponent(mount);
    CFRelease(mount);
    return name;
}

static CFTypeRef copyVolumeFormat(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    static const struct {
        const char *type;
        const char *name;
    } formats[] = {
        {"apfs", "APFS"},          {"exfat", "ExFAT"}, {"hfs", "Mac OS Extended"},
        {"msdos", "MS-DOS (FAT)"}, {"nfs", "NFS"},     {"smbfs", "SMB"},
    };
    CFStringRef type = info->volume.format;
    if (!type)
        return NULL;
    for (size_t i = 0; i < sizeof formats / sizeof *formats; i++) {
        CFStringRef known = pathString(formats[i].type);
        Boolean same = known && CFEqual(known, type);
        if (known)
            CFRelease(known);
        if (same)
            return pathString(formats[i].name);
    }
    return CFRetain(type);
}

static CFTypeRef copyVolumeDate(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    const VolumeAttributes *volume = &info->volume;
    return (volume->returned.commonattr & ATTR_CMN_CRTIME) && volume->created.tv_sec
               ? date(volume->created)
               : NULL;
}

static CFTypeRef copyVolumeNumber(CFURLRef url, const ResourceInfo *info, uintptr_t attribute)
{
    const VolumeAttributes *volume = &info->volume;
    if (!(volume->returned.volattr & attribute))
        return NULL;
    switch (attribute) {
    case ATTR_VOL_SIZE:
        return number(volume->size);
    case ATTR_VOL_SPACEAVAIL:
        return number(volume->available);
    default:
        return number(volume->objects);
    }
}

static CFTypeRef copyMaximumFileSize(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    return info->volume.maximumFileSize ? number(info->volume.maximumFileSize) : NULL;
}

static CFTypeRef copyVolumeUUID(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    const VolumeAttributes *volume = &info->volume;
    if (!(volume->returned.volattr & ATTR_VOL_UUID) || uuid_is_null(volume->uuid))
        return NULL;
    uuid_string_t text;
    uuid_unparse_upper(volume->uuid, text);
    return CFStringCreateWithCString(kCFAllocatorSystemDefault, text, kCFStringEncodingASCII);
}

static CFTypeRef copyMountFlag(CFURLRef url, const ResourceInfo *info, uintptr_t flag)
{
    return boolean((info->volume.mountFlags & flag) != 0);
}

static CFTypeRef copyNoMountFlag(CFURLRef url, const ResourceInfo *info, uintptr_t flag)
{
    return boolean((info->volume.mountFlags & flag) == 0);
}

/* A capability a file system declares; one it does not know is absent. */
static Boolean can(const ResourceInfo *info, int word, uint32_t capability)
{
    const vol_capabilities_attr_t *c = &info->volume.capabilities;
    return (info->volume.returned.volattr & ATTR_VOL_CAPABILITIES) &&
           (c->capabilities[word] & c->valid[word] & capability) != 0;
}

static CFTypeRef copyFormat(CFURLRef url, const ResourceInfo *info, uintptr_t capability)
{
    return boolean(can(info, VOL_CAPABILITIES_FORMAT, (uint32_t)capability));
}

/* The capabilities that are declared as something missing. */
static CFTypeRef copyNoFormat(CFURLRef url, const ResourceInfo *info, uintptr_t capability)
{
    return boolean(!can(info, VOL_CAPABILITIES_FORMAT, (uint32_t)capability));
}

static CFTypeRef copyInterface(CFURLRef url, const ResourceInfo *info, uintptr_t capability)
{
    return boolean(can(info, VOL_CAPABILITIES_INTERFACES, (uint32_t)capability));
}

#pragma mark - Values in extended attributes

static CFTypeRef copyExcludedFromBackup(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    char path[MAXPATHLEN];
    if (!CFURLGetFileSystemRepresentation(url, true, (UInt8 *)path, sizeof path))
        return NULL;
    CFPropertyListRef list = copyAttributeList(path, BACKUP_EXCLUSION_XATTR);
    if (list)
        CFRelease(list);
    return boolean(list != NULL);
}

/* A tag is stored as its name, with a colour number on a second line. */
static CFTypeRef copyTags(CFURLRef url, const ResourceInfo *info, uintptr_t argument)
{
    char path[MAXPATHLEN];
    if (!CFURLGetFileSystemRepresentation(url, true, (UInt8 *)path, sizeof path))
        return NULL;
    CFPropertyListRef list = copyAttributeList(path, TAGS_XATTR);
    if (!list)
        return NULL;
    CFMutableArrayRef names = NULL;
    if (CFGetTypeID(list) == CFArrayGetTypeID() && CFArrayGetCount(list) > 0)
        names = CFArrayCreateMutable(kCFAllocatorSystemDefault, 0, &kCFTypeArrayCallBacks);
    for (CFIndex i = 0; names && i < CFArrayGetCount(list); i++) {
        CFStringRef tag = CFArrayGetValueAtIndex(list, i);
        if (CFGetTypeID(tag) != CFStringGetTypeID())
            continue;
        CFRange line = CFStringFind(tag, CFSTR("\n"), 0);
        CFIndex length = line.location == kCFNotFound ? CFStringGetLength(tag) : line.location;
        CFStringRef name =
            CFStringCreateWithSubstring(kCFAllocatorSystemDefault, tag, CFRangeMake(0, length));
        CFArrayAppendValue(names, name);
        CFRelease(name);
    }
    CFRelease(list);
    return names;
}

#pragma mark - Writing

static Boolean isTrue(CFTypeRef value)
{
    return CFGetTypeID(value) == CFBooleanGetTypeID() && CFBooleanGetValue(value);
}

static int setName(CFURLRef url, const char *path, ResourceInfo *info, CFTypeRef value,
                   uintptr_t argument)
{
    if (CFGetTypeID(value) != CFStringGetTypeID())
        return EINVAL;
    char name[MAXPATHLEN], to[MAXPATHLEN];
    if (!CFStringGetFileSystemRepresentation(value, name, sizeof name))
        return ENAMETOOLONG;
    if (name[0] == '\0' || strchr(name, '/'))
        return EINVAL;
    size_t length = strlcpy(to, path, sizeof to);
    while (length > 1 && to[length - 1] == '/')
        length--;
    while (length > 0 && to[length - 1] != '/')
        length--;
    to[length] = '\0';
    if (strlcat(to, name, sizeof to) >= sizeof to)
        return ENAMETOOLONG;
    /* A name another file has is an error; a change of case only is the same
     * file on a volume that ignores case. */
    struct stat old, new;
    if (lstat(path, &old) != 0)
        return errno;
    if (lstat(to, &new) == 0 && (old.st_dev != new.st_dev || old.st_ino != new.st_ino))
        return EEXIST;
    if (renamex_np(path, to, RENAME_EXCL) == 0)
        return 0;
    if (errno != ENOTSUP && errno != EINVAL && errno != EEXIST)
        return errno;
    return rename(path, to) == 0 ? 0 : errno;
}

static int setFlag(CFURLRef url, const char *path, ResourceInfo *info, CFTypeRef value,
                   uintptr_t flag)
{
    struct stat status;
    if (lstat(path, &status) != 0)
        return errno;
    uint32_t flags =
        isTrue(value) ? status.st_flags | (uint32_t)flag : status.st_flags & ~(uint32_t)flag;
    if (flags == status.st_flags)
        return 0;
    return lchflags(path, flags) == 0 ? 0 : errno;
}

static int setDate(CFURLRef url, const char *path, ResourceInfo *info, CFTypeRef value,
                   uintptr_t attribute)
{
    if (CFGetTypeID(value) != CFDateGetTypeID())
        return EINVAL;
    CFAbsoluteTime seconds = CFDateGetAbsoluteTime(value) + kCFAbsoluteTimeIntervalSince1970;
    CFAbsoluteTime whole = floor(seconds);
    struct timespec time = {(time_t)whole, (long)((seconds - whole) * 1.0e9)};
    struct attrlist changed = {
        .bitmapcount = ATTR_BIT_MAP_COUNT,
        .commonattr = (attrgroup_t)attribute,
    };
    return setattrlist(path, &changed, &time, sizeof time, FSOPT_NOFOLLOW) == 0 ? 0 : errno;
}

/* Writes `bits` into the flags of the Finder information that `mask` names. */
static int setFinderFlags(const char *path, uint16_t mask, uint16_t bits)
{
    FileAttributes file;
    int error = readFile(path, &file);
    if (error)
        return error;
    if (file.name)
        CFRelease(file.name);
    if (file.path)
        CFRelease(file.path);
    uint16_t flags = (uint16_t)((finderFlags(&file) & ~mask) | bits);
    if (flags == finderFlags(&file))
        return 0;
    file.finderInfo[kFinderFlagsOffset] = (uint8_t)(flags >> 8);
    file.finderInfo[kFinderFlagsOffset + 1] = (uint8_t)flags;
    struct attrlist changed = {
        .bitmapcount = ATTR_BIT_MAP_COUNT,
        .commonattr = ATTR_CMN_FNDRINFO,
    };
    return setattrlist(path, &changed, file.finderInfo, sizeof file.finderInfo, FSOPT_NOFOLLOW) == 0
               ? 0
               : errno;
}

static int setFinderFlag(CFURLRef url, const char *path, ResourceInfo *info, CFTypeRef value,
                         uintptr_t flag)
{
    return setFinderFlags(path, (uint16_t)flag, isTrue(value) ? (uint16_t)flag : 0);
}

/* Only a directory can be a package; CFURL.h ignores the rest. */
static int setIsPackage(CFURLRef url, const char *path, ResourceInfo *info, CFTypeRef value,
                        uintptr_t flag)
{
    struct stat status;
    if (lstat(path, &status) != 0)
        return errno;
    return S_ISDIR(status.st_mode) ? setFinderFlag(url, path, info, value, flag) : 0;
}

static int setLabel(CFURLRef url, const char *path, ResourceInfo *info, CFTypeRef value,
                    uintptr_t argument)
{
    int64_t wanted;
    if (CFGetTypeID(value) != CFNumberGetTypeID() ||
        !CFNumberGetValue(value, kCFNumberSInt64Type, &wanted) || wanted < 0 ||
        wanted > kFinderLabelMask >> kFinderLabelShift)
        return EINVAL;
    return setFinderFlags(path, kFinderLabelMask, (uint16_t)(wanted << kFinderLabelShift));
}

static int setExcludedFromBackup(CFURLRef url, const char *path, ResourceInfo *info,
                                 CFTypeRef value, uintptr_t argument)
{
    return setAttributeList(path, BACKUP_EXCLUSION_XATTR,
                            isTrue(value) ? CFSTR("com.apple.backupd") : NULL);
}

static int setTags(CFURLRef url, const char *path, ResourceInfo *info, CFTypeRef value,
                   uintptr_t argument)
{
    if (CFEqual(value, kCFNull))
        return setAttributeList(path, TAGS_XATTR, NULL);
    if (CFGetTypeID(value) != CFArrayGetTypeID())
        return EINVAL;
    return setAttributeList(path, TAGS_XATTR, CFArrayGetCount(value) ? value : NULL);
}

static int setVolumeName(CFURLRef url, const char *path, ResourceInfo *info, CFTypeRef value,
                         uintptr_t argument)
{
    if (CFGetTypeID(value) != CFStringGetTypeID())
        return EINVAL;
    struct statfs mount;
    if (statfs(path, &mount) != 0)
        return errno;
    struct {
        attrreference_t where;
        char name[3 * (NAME_MAX + 1)];
    } buffer;
    if (!CFStringGetFileSystemRepresentation(value, buffer.name, sizeof buffer.name))
        return ENAMETOOLONG;
    buffer.where.attr_dataoffset = sizeof buffer.where;
    buffer.where.attr_length = (uint32_t)strlen(buffer.name) + 1;
    struct attrlist changed = {
        .bitmapcount = ATTR_BIT_MAP_COUNT,
        .volattr = ATTR_VOL_INFO | ATTR_VOL_NAME,
    };
    size_t length = sizeof buffer.where + buffer.where.attr_length;
    return setattrlist(mount.f_mntonname, &changed, &buffer, length, 0) == 0 ? 0 : errno;
}

#pragma mark - The properties

static const Property properties[] = {
    {&kCFURLNameKey, kFromFile, copyName, setName, 0},
    {&kCFURLLocalizedNameKey, kFromFile, copyLocalizedName, NULL, 0},
    {&kCFURLIsRegularFileKey, kFromFile, copyIsType, NULL, VREG},
    {&kCFURLIsDirectoryKey, kFromFile, copyIsType, NULL, VDIR},
    {&kCFURLIsSymbolicLinkKey, kFromFile, copyIsType, NULL, VLNK},
    {&kCFURLIsVolumeKey, kFromFile, copyIsVolume, NULL, 0},
    {&kCFURLIsPackageKey, kFromFile, copyIsPackage, setIsPackage, kFinderIsPackage},
    {&kCFURLIsApplicationKey, kFromFile, copyIsApplication, NULL, 0},
    {&kCFURLIsSystemImmutableKey, kFromFile, copyFlag, setFlag, SF_IMMUTABLE},
    {&kCFURLIsUserImmutableKey, kFromFile, copyFlag, setFlag, UF_IMMUTABLE},
    {&kCFURLIsHiddenKey, kFromFile, copyIsHidden, setFlag, UF_HIDDEN},
    {&kCFURLHasHiddenExtensionKey, kFromFile, copyHasHiddenExtension, setFinderFlag,
     kFinderHiddenExtension},
    {&kCFURLCreationDateKey, kFromFile, copyDate, setDate, ATTR_CMN_CRTIME},
    {&kCFURLContentAccessDateKey, kFromFile, copyDate, setDate, ATTR_CMN_ACCTIME},
    {&kCFURLContentModificationDateKey, kFromFile, copyDate, setDate, ATTR_CMN_MODTIME},
    {&kCFURLAttributeModificationDateKey, kFromFile, copyDate, NULL, ATTR_CMN_CHGTIME},
    {&kCFURLAddedToDirectoryDateKey, kFromFile, copyDate, NULL, ATTR_CMN_ADDEDTIME},
    {&kCFURLLinkCountKey, kFromFile, copyLinkCount, NULL, 0},
    {&kCFURLParentDirectoryURLKey, kFromFile, copyParent, NULL, 0},
    {&kCFURLLabelNumberKey, kFromFile, copyLabelNumber, setLabel, 0},
    {&kCFURLLocalizedLabelKey, kFromFile, copyLabelName, NULL, 0},
    {&kCFURLFileResourceIdentifierKey, kFromFile, copyFileIdentifier, NULL, 0},
    {&kCFURLVolumeIdentifierKey, kFromFile, copyVolumeIdentifier, NULL, 0},
    {&kCFURLPreferredIOBlockSizeKey, kFromFile, copyBlockSize, NULL, 0},
    {&kCFURLIsReadableKey, kFromFile, copyAccess, NULL, R_OK},
    {&kCFURLIsWritableKey, kFromFile, copyAccess, NULL, W_OK},
    {&kCFURLIsExecutableKey, kFromFile, copyAccess, NULL, X_OK},
    {&kCFURLPathKey, kFromFile, copyPath, NULL, 0},
    {&kCFURLCanonicalPathKey, kFromFile, copyCanonicalPath, NULL, 0},
    {&kCFURLIsMountTriggerKey, kFromFile, copyIsTrigger, NULL, 0},
    {&kCFURLGenerationIdentifierKey, kFromFile, copyGeneration, NULL, 0},
    {&kCFURLDocumentIdentifierKey, kFromFile, copyDocumentID, NULL, 0},
    {&kCFURLFileContentIdentifierKey, kFromFile, copyContentID, NULL, 0},
    {&kCFURLMayShareFileContentKey, kFromFile, copyExtendedFlag, NULL, EF_MAY_SHARE_BLOCKS},
    {&kCFURLMayHaveExtendedAttributesKey, kFromFile, copyMayHaveAttributes, NULL, 0},
    {&kCFURLIsPurgeableKey, kFromFile, copyExtendedFlag, NULL, EF_IS_PURGEABLE},
    {&kCFURLIsSparseKey, kFromFile, copyExtendedFlag, NULL, EF_IS_SPARSE},
    {&kCFURLFileResourceTypeKey, kFromFile, copyResourceType, NULL, 0},
    {&kCFURLFileSizeKey, kFromFile, copySize, NULL, ATTR_FILE_DATALENGTH},
    {&kCFURLFileAllocatedSizeKey, kFromFile, copySize, NULL, ATTR_FILE_DATAALLOCSIZE},
    {&kCFURLTotalFileSizeKey, kFromFile, copySize, NULL, ATTR_FILE_TOTALSIZE},
    {&kCFURLTotalFileAllocatedSizeKey, kFromFile, copySize, NULL, ATTR_FILE_ALLOCSIZE},
    {&kCFURLIsAliasFileKey, kFromFile, copyIsAlias, NULL, 0},
    {&kCFURLIsUbiquitousItemKey, kFromFile, copyFalse, NULL, 0},

    {&kCFURLIsExcludedFromBackupKey, kFromExtendedAttribute, copyExcludedFromBackup,
     setExcludedFromBackup, 0},
    {&kCFURLTagNamesKey, kFromExtendedAttribute, copyTags, setTags, 0},

    {&kCFURLVolumeURLKey, kFromVolume, copyVolumeURL, NULL, 0},
    {&kCFURLVolumeNameKey, kFromVolume, copyVolumeName, setVolumeName, 0},
    {&kCFURLVolumeLocalizedNameKey, kFromVolume, copyVolumeName, NULL, 0},
    {&kCFURLVolumeLocalizedFormatDescriptionKey, kFromVolume, copyVolumeFormat, NULL, 0},
    {&kCFURLVolumeTotalCapacityKey, kFromVolume, copyVolumeNumber, NULL, ATTR_VOL_SIZE},
    {&kCFURLVolumeAvailableCapacityKey, kFromVolume, copyVolumeNumber, NULL, ATTR_VOL_SPACEAVAIL},
    /* Nothing on this system is purged to make room. */
    {&kCFURLVolumeAvailableCapacityForImportantUsageKey, kFromVolume, copyVolumeNumber, NULL,
     ATTR_VOL_SPACEAVAIL},
    {&kCFURLVolumeAvailableCapacityForOpportunisticUsageKey, kFromVolume, copyVolumeNumber, NULL,
     ATTR_VOL_SPACEAVAIL},
    {&kCFURLVolumeResourceCountKey, kFromVolume, copyVolumeNumber, NULL, ATTR_VOL_OBJCOUNT},
    {&kCFURLVolumeMaximumFileSizeKey, kFromVolume, copyMaximumFileSize, NULL, 0},
    {&kCFURLVolumeCreationDateKey, kFromVolume, copyVolumeDate, NULL, 0},
    {&kCFURLVolumeUUIDStringKey, kFromVolume, copyVolumeUUID, NULL, 0},
    {&kCFURLVolumeIsLocalKey, kFromVolume, copyMountFlag, NULL, MNT_LOCAL},
    {&kCFURLVolumeIsReadOnlyKey, kFromVolume, copyMountFlag, NULL, MNT_RDONLY},
    {&kCFURLVolumeIsAutomountedKey, kFromVolume, copyMountFlag, NULL, MNT_AUTOMOUNTED},
    {&kCFURLVolumeIsBrowsableKey, kFromVolume, copyNoMountFlag, NULL, MNT_DONTBROWSE},
    {&kCFURLVolumeIsRootFileSystemKey, kFromVolume, copyMountFlag, NULL, MNT_ROOTFS},
    {&kCFURLVolumeIsEncryptedKey, kFromVolume, copyMountFlag, NULL, MNT_CPROTECT},
    {&kCFURLVolumeIsEjectableKey, kFromVolume, copyMountFlag, NULL, MNT_REMOVABLE},
    {&kCFURLVolumeIsRemovableKey, kFromVolume, copyMountFlag, NULL, MNT_REMOVABLE},
    {&kCFURLVolumeSupportsFileProtectionKey, kFromVolume, copyMountFlag, NULL, MNT_CPROTECT},
    {&kCFURLVolumeSupportsPersistentIDsKey, kFromVolume, copyFormat, NULL,
     VOL_CAP_FMT_PERSISTENTOBJECTIDS},
    {&kCFURLVolumeSupportsSymbolicLinksKey, kFromVolume, copyFormat, NULL,
     VOL_CAP_FMT_SYMBOLICLINKS},
    {&kCFURLVolumeSupportsHardLinksKey, kFromVolume, copyFormat, NULL, VOL_CAP_FMT_HARDLINKS},
    {&kCFURLVolumeSupportsJournalingKey, kFromVolume, copyFormat, NULL, VOL_CAP_FMT_JOURNAL},
    {&kCFURLVolumeIsJournalingKey, kFromVolume, copyFormat, NULL, VOL_CAP_FMT_JOURNAL_ACTIVE},
    {&kCFURLVolumeSupportsSparseFilesKey, kFromVolume, copyFormat, NULL, VOL_CAP_FMT_SPARSE_FILES},
    {&kCFURLVolumeSupportsZeroRunsKey, kFromVolume, copyFormat, NULL, VOL_CAP_FMT_ZERO_RUNS},
    {&kCFURLVolumeSupportsCaseSensitiveNamesKey, kFromVolume, copyFormat, NULL,
     VOL_CAP_FMT_CASE_SENSITIVE},
    {&kCFURLVolumeSupportsCasePreservedNamesKey, kFromVolume, copyFormat, NULL,
     VOL_CAP_FMT_CASE_PRESERVING},
    {&kCFURLVolumeSupportsCompressionKey, kFromVolume, copyFormat, NULL,
     VOL_CAP_FMT_DECMPFS_COMPRESSION},
    {&kCFURLVolumeSupportsRootDirectoryDatesKey, kFromVolume, copyNoFormat, NULL,
     VOL_CAP_FMT_NO_ROOT_TIMES},
    {&kCFURLVolumeSupportsVolumeSizesKey, kFromVolume, copyNoFormat, NULL,
     VOL_CAP_FMT_NO_VOLUME_SIZES},
    {&kCFURLVolumeSupportsImmutableFilesKey, kFromVolume, copyNoFormat, NULL,
     VOL_CAP_FMT_NO_IMMUTABLE_FILES},
    {&kCFURLVolumeSupportsAccessPermissionsKey, kFromVolume, copyNoFormat, NULL,
     VOL_CAP_FMT_NO_PERMISSIONS},
    {&kCFURLVolumeSupportsRenamingKey, kFromVolume, copyInterface, NULL, VOL_CAP_INT_VOL_RENAME},
    {&kCFURLVolumeSupportsAdvisoryFileLockingKey, kFromVolume, copyInterface, NULL,
     VOL_CAP_INT_ADVLOCK},
    {&kCFURLVolumeSupportsExtendedSecurityKey, kFromVolume, copyInterface, NULL,
     VOL_CAP_INT_EXTENDED_SECURITY},
    {&kCFURLVolumeSupportsFileCloningKey, kFromVolume, copyInterface, NULL, VOL_CAP_INT_CLONE},
    {&kCFURLVolumeSupportsSwapRenamingKey, kFromVolume, copyInterface, NULL,
     VOL_CAP_INT_RENAME_SWAP},
    {&kCFURLVolumeSupportsExclusiveRenamingKey, kFromVolume, copyInterface, NULL,
     VOL_CAP_INT_RENAME_EXCL},
};

static const Property unavailable = {.source = kUnavailable};

/* What `key` names; a key this file does not list is not available. */
static const Property *propertyFor(CFStringRef key)
{
    static CFMutableDictionaryRef byKey;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
      byKey = CFDictionaryCreateMutable(kCFAllocatorSystemDefault, 0,
                                        &kCFTypeDictionaryKeyCallBacks, NULL);
      for (size_t i = 0; i < sizeof properties / sizeof *properties; i++)
          CFDictionarySetValue(byKey, *properties[i].key, &properties[i]);
    });
    const Property *property = CFDictionaryGetValue(byKey, key);
    return property ? property : &unavailable;
}

#pragma mark - Errors

static CFIndex cocoaCode(int error, Boolean writing)
{
    switch (error) {
    case ENOENT:
    case ENOTDIR:
        return writing ? kCFURLNoSuchResourceError : kCFURLReadNoSuchResourceError;
    case EACCES:
    case EPERM:
        return writing ? kCFURLWriteNoPermissionError : kCFURLReadNoPermissionError;
    case ENAMETOOLONG:
    case EILSEQ:
        return writing ? kCFURLWriteInvalidResourceNameError : kCFURLReadInvalidResourceNameError;
    case EROFS:
        return kCFURLWriteVolumeReadOnlyError;
    case EDQUOT:
    case ENOSPC:
        return kCFURLWriteOutOfSpaceError;
    default:
        return writing ? kCFURLWriteUnknownError : kCFURLReadUnknownError;
    }
}

/* `error` is an errno value, or 0 for a URL that is not a file's. */
static CFErrorRef createError(CFURLRef url, int error, Boolean writing, CFArrayRef unset)
{
    const void *keys[3] = {kCFErrorURLKey}, *values[3] = {url};
    CFIndex count = 1;
    CFErrorRef cause = NULL;
    if (error) {
        cause = CFErrorCreate(kCFAllocatorSystemDefault, kCFErrorDomainPOSIX, error, NULL);
        keys[count] = kCFErrorUnderlyingErrorKey;
        values[count++] = cause;
    }
    if (unset) {
        keys[count] = kCFURLKeysOfUnsetValuesKey;
        values[count++] = unset;
    }
    CFIndex code = error     ? cocoaCode(error, writing)
                   : writing ? kCFURLWriteUnsupportedSchemeError
                             : kCFURLReadUnsupportedSchemeError;
    CFErrorRef result = CFErrorCreateWithUserInfoKeysAndValues(
        kCFAllocatorSystemDefault, kCFErrorDomainCocoa, code, keys, values, count);
    if (cause)
        CFRelease(cause);
    return result;
}

static Boolean fail(CFErrorRef *to, CFURLRef url, int error, Boolean writing)
{
    if (to)
        *to = createError(url, error, writing, NULL);
    return false;
}

/* The file system path of `url`. False, with the error, when it has none. */
static Boolean pathOf(CFURLRef url, char *path, size_t length, CFErrorRef *error, Boolean writing)
{
    if (!_CFURLIsFileURL(url))
        return fail(error, url, 0, writing);
    if (!CFURLGetFileSystemRepresentation(url, true, (UInt8 *)path, (CFIndex)length))
        return fail(error, url, ENAMETOOLONG, writing);
    return true;
}

#pragma mark - The functions of CFURL.h

/* Under the lock: `*value` is the property's value, or NULL when it is not
 * available. Returns an errno value. */
static int copyValue(CFURLRef url, const char *path, ResourceInfo *info, CFStringRef key,
                     CFTypeRef *value)
{
    *value = NULL;
    const Property *property = propertyFor(key);
    /* A path that names nothing is an error for every property. */
    if (!info->hasFile) {
        int error = readFile(path, &info->file);
        if (error)
            return error;
        info->hasFile = true;
    }
    switch (property->source) {
    case kUnavailable:
        return 0;
    case kFromFile:
        break;
    case kFromVolume:
        if (!info->hasVolume) {
            int error = readVolume(path, &info->file, &info->volume);
            if (error)
                return error;
            info->hasVolume = true;
        }
        break;
    case kFromExtendedAttribute: {
        CFTypeRef kept = info->attributes ? CFDictionaryGetValue(info->attributes, key) : NULL;
        if (!kept) {
            kept = property->copy(url, info, property->argument);
            if (!info->attributes)
                info->attributes = CFDictionaryCreateMutable(kCFAllocatorSystemDefault, 0,
                                                             &kCFTypeDictionaryKeyCallBacks,
                                                             &kCFTypeDictionaryValueCallBacks);
            CFDictionarySetValue(info->attributes, key, kept ? kept : kCFNull);
            *value = kept;
        }
        else if (!CFEqual(kept, kCFNull)) {
            *value = CFRetain(kept);
        }
        return 0;
    }
    }
    *value = property->copy(url, info, property->argument);
    return 0;
}

static CFTypeRef copyTemporary(const ResourceInfo *info, CFStringRef key)
{
    return info->temporary ? retained(CFDictionaryGetValue(info->temporary, key)) : NULL;
}

Boolean CFURLCopyResourcePropertyForKey(CFURLRef url, CFStringRef key,
                                        void *propertyValueTypeRefPtr, CFErrorRef *error)
{
    CFTypeRef value = NULL;
    ResourceInfo *info = infoOf(url);
    if (!info)
        return fail(error, url, ENOMEM, false);
    os_unfair_lock_lock(&info->lock);
    value = copyTemporary(info, key);
    os_unfair_lock_unlock(&info->lock);
    if (!value) {
        char path[MAXPATHLEN];
        if (!pathOf(url, path, sizeof path, error, false))
            return false;
        os_unfair_lock_lock(&info->lock);
        int failure = copyValue(url, path, info, key, &value);
        os_unfair_lock_unlock(&info->lock);
        if (failure)
            return fail(error, url, failure, false);
    }
    if (propertyValueTypeRefPtr)
        *(CFTypeRef *)propertyValueTypeRefPtr = value;
    else if (value)
        CFRelease(value);
    return true;
}

CFDictionaryRef CFURLCopyResourcePropertiesForKeys(CFURLRef url, CFArrayRef keys, CFErrorRef *error)
{
    CFIndex count = CFArrayGetCount(keys);
    CFMutableDictionaryRef values =
        CFDictionaryCreateMutable(kCFAllocatorSystemDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                  &kCFTypeDictionaryValueCallBacks);
    for (CFIndex i = 0; i < count; i++) {
        CFStringRef key = CFArrayGetValueAtIndex(keys, i);
        CFTypeRef value;
        if (!CFURLCopyResourcePropertyForKey(url, key, &value, error)) {
            CFRelease(values);
            return NULL;
        }
        if (!value)
            continue;
        CFDictionarySetValue(values, key, value);
        CFRelease(value);
    }
    return values;
}

/* Returns an errno value. What was read before the change is not kept. */
static int setValue(CFURLRef url, const char *path, CFStringRef key, CFTypeRef value)
{
    const Property *property = propertyFor(key);
    if (!property->set)
        return 0;
    ResourceInfo *info = infoOf(url);
    if (!info)
        return ENOMEM;
    os_unfair_lock_lock(&info->lock);
    int error = property->set(url, path, info, value ? value : kCFNull, property->argument);
    dropFile(info);
    dropDictionary(&info->attributes);
    if (property->source == kFromVolume)
        dropVolume(info);
    os_unfair_lock_unlock(&info->lock);
    return error;
}

Boolean CFURLSetResourcePropertyForKey(CFURLRef url, CFStringRef key, CFTypeRef propertyValue,
                                       CFErrorRef *error)
{
    char path[MAXPATHLEN];
    if (!pathOf(url, path, sizeof path, error, true))
        return false;
    int failure = setValue(url, path, key, propertyValue);
    return failure ? fail(error, url, failure, true) : true;
}

/* The name goes last: after it the path names nothing. */
Boolean CFURLSetResourcePropertiesForKeys(CFURLRef url, CFDictionaryRef keyedPropertyValues,
                                          CFErrorRef *error)
{
    char path[MAXPATHLEN];
    if (!pathOf(url, path, sizeof path, error, true))
        return false;
    CFIndex count = CFDictionaryGetCount(keyedPropertyValues);
    if (count == 0)
        return true;
    const void **keys =
        CFAllocatorAllocate(kCFAllocatorSystemDefault, count * (CFIndex)sizeof(void *), 0);
    if (!keys)
        return fail(error, url, ENOMEM, true);
    CFDictionaryGetKeysAndValues(keyedPropertyValues, keys, NULL);
    for (CFIndex i = 0; i < count - 1; i++) {
        if (!CFEqual(keys[i], kCFURLNameKey))
            continue;
        const void *name = keys[i];
        keys[i] = keys[count - 1];
        keys[count - 1] = name;
        break;
    }
    int failure = 0;
    CFIndex done = 0;
    while (done < count) {
        failure =
            setValue(url, path, keys[done], CFDictionaryGetValue(keyedPropertyValues, keys[done]));
        if (failure)
            break;
        done++;
    }
    if (failure && error) {
        CFArrayRef unset = CFArrayCreate(kCFAllocatorSystemDefault, keys + done, count - done,
                                         &kCFTypeArrayCallBacks);
        *error = createError(url, failure, true, unset);
        CFRelease(unset);
    }
    CFAllocatorDeallocate(kCFAllocatorSystemDefault, keys);
    return failure == 0;
}

void CFURLClearResourcePropertyCacheForKey(CFURLRef url, CFStringRef key)
{
    ResourceInfo *info = __CFURLResourceInfoPtr(url);
    if (!info)
        return;
    os_unfair_lock_lock(&info->lock);
    if (info->temporary && CFDictionaryContainsKey(info->temporary, key)) {
        CFDictionaryRemoveValue(info->temporary, key);
    }
    else {
        switch (propertyFor(key)->source) {
        case kFromVolume:
            dropVolume(info);
            break;
        case kFromExtendedAttribute:
            dropDictionary(&info->attributes);
            break;
        default:
            dropFile(info);
            break;
        }
    }
    os_unfair_lock_unlock(&info->lock);
}

void CFURLClearResourcePropertyCache(CFURLRef url)
{
    ResourceInfo *info = __CFURLResourceInfoPtr(url);
    if (!info)
        return;
    os_unfair_lock_lock(&info->lock);
    dropFile(info);
    dropVolume(info);
    dropDictionary(&info->attributes);
    dropDictionary(&info->temporary);
    os_unfair_lock_unlock(&info->lock);
}

void CFURLSetTemporaryResourcePropertyForKey(CFURLRef url, CFStringRef key, CFTypeRef propertyValue)
{
    ResourceInfo *info = infoOf(url);
    if (!info || !propertyValue)
        return;
    os_unfair_lock_lock(&info->lock);
    if (!info->temporary)
        info->temporary =
            CFDictionaryCreateMutable(kCFAllocatorSystemDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                      &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(info->temporary, key, propertyValue);
    os_unfair_lock_unlock(&info->lock);
}

Boolean CFURLResourceIsReachable(CFURLRef url, CFErrorRef *error)
{
    char path[MAXPATHLEN];
    if (!pathOf(url, path, sizeof path, error, false))
        return false;
    struct stat status;
    return lstat(path, &status) == 0 ? true : fail(error, url, errno, false);
}
