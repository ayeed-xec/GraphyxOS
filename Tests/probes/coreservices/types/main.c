// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The types that macOS itself declares: what they conform to, their tags and descriptions, and
// which type a tag gives. It asks by public calls, starting from names and tags of Apple's public
// documentation, and follows the answers. A type that some installed application declares is never
// named: which applications a person has is not our business.

#include "../coreservices.h"

static const char *const first_names[] = {
    "public.item",
    "public.content",
    "public.composite-content",
    "public.message",
    "public.contact",
    "public.archive",
    "public.disk-image",
    "public.data",
    "public.directory",
    "com.apple.resolvable",
    "public.symlink",
    "public.executable",
    "com.apple.mount-point",
    "com.apple.alias-file",
    "com.apple.alias-record",
    "com.apple.bookmark",
    "public.url",
    "public.file-url",
    "public.url-name",
    "public.text",
    "public.plain-text",
    "public.utf8-plain-text",
    "public.utf16-external-plain-text",
    "public.utf16-plain-text",
    "public.delimited-values-text",
    "public.comma-separated-values-text",
    "public.tab-separated-values-text",
    "public.utf8-tab-separated-values-text",
    "public.rtf",
    "com.apple.rtfd",
    "com.apple.flat-rtfd",
    "public.html",
    "public.xhtml",
    "public.xml",
    "public.css",
    "public.yaml",
    "public.source-code",
    "public.script",
    "public.shell-script",
    "public.assembly-source",
    "public.c-source",
    "public.c-header",
    "public.objective-c-source",
    "public.c-plus-plus-source",
    "public.objective-c-plus-plus-source",
    "public.c-plus-plus-header",
    "public.swift-source",
    "com.sun.java-source",
    "com.apple.applescript.text",
    "com.apple.applescript.script",
    "com.apple.applescript.script-bundle",
    "com.netscape.javascript-source",
    "public.python-script",
    "public.ruby-script",
    "public.perl-script",
    "public.php-script",
    "public.json",
    "com.apple.property-list",
    "com.apple.xml-property-list",
    "com.apple.binary-property-list",
    "com.adobe.pdf",
    "com.apple.webarchive",
    "public.image",
    "public.jpeg",
    "public.jpeg-2000",
    "public.tiff",
    "com.apple.pict",
    "com.compuserve.gif",
    "public.png",
    "com.apple.quicktime-image",
    "com.apple.icns",
    "com.microsoft.bmp",
    "com.microsoft.ico",
    "public.camera-raw-image",
    "public.svg-image",
    "com.apple.live-photo",
    "public.heif",
    "public.heic",
    "org.webmproject.webp",
    "public.audiovisual-content",
    "public.movie",
    "public.video",
    "public.audio",
    "com.apple.quicktime-movie",
    "public.mpeg",
    "public.mpeg-2-video",
    "public.mpeg-2-transport-stream",
    "public.mp3",
    "public.mpeg-4",
    "public.mpeg-4-audio",
    "com.apple.protected-mpeg-4-audio",
    "com.apple.protected-mpeg-4-video",
    "public.avi",
    "public.aiff-audio",
    "com.microsoft.waveform-audio",
    "public.midi-audio",
    "public.playlist",
    "public.m3u-playlist",
    "public.folder",
    "public.volume",
    "com.apple.package",
    "com.apple.bundle",
    "com.apple.plugin",
    "com.apple.metadata-importer",
    "com.apple.quicklook-generator",
    "com.apple.xpc-service",
    "com.apple.framework",
    "com.apple.application",
    "com.apple.application-bundle",
    "com.apple.application-file",
    "public.unix-executable",
    "com.microsoft.windows-executable",
    "com.sun.java-class",
    "com.sun.java-archive",
    "com.apple.systempreference.prefpane",
    "org.gnu.gnu-zip-archive",
    "public.bzip2-archive",
    "public.zip-archive",
    "public.tar-archive",
    "com.apple.archive",
    "public.spreadsheet",
    "public.presentation",
    "public.database",
    "public.vcard",
    "public.to-do-item",
    "public.calendar-event",
    "public.email-message",
    "com.apple.internet-location",
    "com.apple.ink.inktext",
    "public.font",
    "public.bookmark",
    "public.3d-content",
    "com.rsa.pkcs-12",
    "public.x509-certificate",
    "org.idpf.epub-container",
    "public.log",
    "com.apple.disk-image",
    "com.apple.installer-package-archive",
};

static const char *const extensions[] = {
    "",
    "txt",
    "text",
    "TXT",
    "Jpg",
    "rtf",
    "rtfd",
    "html",
    "htm",
    "shtml",
    "xhtml",
    "xml",
    "xsl",
    "xsd",
    "dtd",
    "css",
    "json",
    "yaml",
    "yml",
    "toml",
    "csv",
    "tsv",
    "log",
    "md",
    "tex",
    "strings",
    "plist",
    "c",
    "h",
    "m",
    "mm",
    "cc",
    "cpp",
    "cxx",
    "hpp",
    "hh",
    "s",
    "asm",
    "swift",
    "java",
    "class",
    "jar",
    "js",
    "mjs",
    "ts",
    "jsx",
    "py",
    "pyc",
    "rb",
    "pl",
    "pm",
    "php",
    "sh",
    "bash",
    "zsh",
    "csh",
    "tcsh",
    "ksh",
    "command",
    "tool",
    "scpt",
    "scptd",
    "applescript",
    "go",
    "rs",
    "lua",
    "sql",
    "r",
    "f",
    "f90",
    "y",
    "l",
    "lex",
    "metal",
    "cl",
    "diff",
    "patch",
    "make",
    "o",
    "a",
    "dylib",
    "so",
    "exe",
    "dll",
    "msi",
    "app",
    "framework",
    "bundle",
    "plugin",
    "kext",
    "xpc",
    "appex",
    "prefPane",
    "qlgenerator",
    "mdimporter",
    "saver",
    "service",
    "pkg",
    "mpkg",
    "dmg",
    "iso",
    "img",
    "sparseimage",
    "sparsebundle",
    "cdr",
    "zip",
    "gz",
    "tgz",
    "bz2",
    "tbz",
    "xz",
    "txz",
    "zst",
    "lzma",
    "Z",
    "tar",
    "cpgz",
    "cpio",
    "xar",
    "7z",
    "rar",
    "aar",
    "pdf",
    "ps",
    "eps",
    "ai",
    "psd",
    "jpg",
    "jpeg",
    "jpe",
    "jp2",
    "jxl",
    "png",
    "gif",
    "tif",
    "tiff",
    "bmp",
    "ico",
    "icns",
    "svg",
    "webp",
    "heic",
    "heif",
    "heics",
    "avif",
    "pict",
    "tga",
    "sgi",
    "pbm",
    "pgm",
    "ppm",
    "xbm",
    "exr",
    "hdr",
    "dds",
    "ktx",
    "astc",
    "dng",
    "cr2",
    "cr3",
    "crw",
    "nef",
    "arw",
    "orf",
    "raf",
    "rw2",
    "pef",
    "srw",
    "mov",
    "qt",
    "mp4",
    "m4v",
    "m4p",
    "m4a",
    "m4b",
    "m4r",
    "mp3",
    "mp2",
    "mpg",
    "mpeg",
    "m2v",
    "m2ts",
    "mts",
    "vob",
    "avi",
    "wmv",
    "wma",
    "asf",
    "mkv",
    "webm",
    "flv",
    "3gp",
    "3g2",
    "aac",
    "ac3",
    "eac3",
    "aif",
    "aiff",
    "aifc",
    "au",
    "snd",
    "wav",
    "bwf",
    "caf",
    "flac",
    "ogg",
    "opus",
    "amr",
    "mid",
    "midi",
    "m3u",
    "m3u8",
    "pls",
    "srt",
    "vtt",
    "itt",
    "ttf",
    "otf",
    "ttc",
    "dfont",
    "woff",
    "woff2",
    "pfb",
    "suit",
    "doc",
    "docx",
    "dot",
    "xls",
    "xlsx",
    "ppt",
    "pptx",
    "odt",
    "ods",
    "odp",
    "pages",
    "numbers",
    "key",
    "epub",
    "ibooks",
    "webarchive",
    "url",
    "webloc",
    "inetloc",
    "fileloc",
    "eml",
    "emlx",
    "mbox",
    "vcf",
    "ics",
    "abbu",
    "cer",
    "crt",
    "der",
    "pem",
    "p12",
    "pfx",
    "p7b",
    "p7m",
    "p7s",
    "crl",
    "mobileconfig",
    "keychain",
    "db",
    "sqlite",
    "usdz",
    "usd",
    "usda",
    "usdc",
    "obj",
    "stl",
    "ply",
    "abc",
    "dae",
    "scn",
    "gpx",
    "kml",
    "icc",
    "icm",
    "colorsync",
    "terminal",
    "workflow",
    "action",
    "definition",
    "shortcut",
    "savedSearch",
    "textClipping",
    "pictClipping",
    "dSYM",
    "xcodeproj",
    "xcworkspace",
    "playground",
    "storyboard",
    "xib",
    "nib",
    "lproj",
    "entitlements",
    "modulemap",
    "crash",
    "ips",
    "spin",
    "diag",
    "trace",
    "torrent",
    "graphyx-not-there",
};

static const char *const mime_types[] = {
    "text/plain",
    "TEXT/Plain",
    "text/html",
    "text/css",
    "text/csv",
    "text/tab-separated-values",
    "text/markdown",
    "text/rtf",
    "text/xml",
    "text/calendar",
    "text/vcard",
    "text/javascript",
    "text/vtt",
    "application/javascript",
    "application/json",
    "application/xml",
    "application/xhtml+xml",
    "application/rtf",
    "application/pdf",
    "application/postscript",
    "application/zip",
    "application/gzip",
    "application/x-gzip",
    "application/x-bzip2",
    "application/x-tar",
    "application/x-7z-compressed",
    "application/java-archive",
    "application/epub+zip",
    "application/msword",
    "application/vnd.ms-excel",
    "application/vnd.ms-powerpoint",
    "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
    "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
    "application/vnd.openxmlformats-officedocument.presentationml.presentation",
    "application/octet-stream",
    "application/pkix-cert",
    "application/x-pkcs12",
    "application/x-plist",
    "application/x-sh",
    "application/x-shockwave-flash",
    "application/vnd.apple.mpegurl",
    "image/jpeg",
    "image/jpg",
    "image/jp2",
    "image/jxl",
    "image/png",
    "image/gif",
    "image/tiff",
    "image/bmp",
    "image/svg+xml",
    "image/webp",
    "image/heic",
    "image/heif",
    "image/avif",
    "image/x-icon",
    "image/vnd.microsoft.icon",
    "image/vnd.adobe.photoshop",
    "audio/mpeg",
    "audio/mp4",
    "audio/aac",
    "audio/wav",
    "audio/x-wav",
    "audio/aiff",
    "audio/x-aiff",
    "audio/flac",
    "audio/ogg",
    "audio/midi",
    "audio/webm",
    "video/mp4",
    "video/mpeg",
    "video/quicktime",
    "video/webm",
    "video/x-msvideo",
    "video/3gpp",
    "video/mp2t",
    "font/ttf",
    "font/otf",
    "font/woff",
    "font/woff2",
    "message/rfc822",
    "model/vnd.usdz+zip",
    "graphyx/not-there",
};

static const char *const os_types[] = {
    "TEXT", "utxt", "ut16", "utf8", "RTF ", "RTFD", "PDF ", "PICT", "TIFF", "JPEG", "GIFf",
    "PNGf", "icns", "MooV", "AIFF", "AIFC", "WAVE", "MPG3", "Mp3 ", "mpg4", "M4A ", "APPL",
    "fold", "disk", "alis", "furl", "url ", "urln", "HTML", "EPSF", "BMPf", "8BPS", "ZIP ",
    "Gzip", "TARF", "osas", "W8BN", "XLS8", "SLD8", "????", "qqqq",
};

// What is still to be asked about, without repeats.
static CFMutableArrayRef names;
static CFMutableSetRef known;

static void remember(CFStringRef name)
{
    if (CFSetContainsValue(known, name) || UTTypeIsDynamic(name))
        return;
    CFSetAddValue(known, name);
    CFArrayAppendValue(names, name);
}

static bool of_the_system(CFStringRef name)
{
    UInt8 path[2048] = "";
    CFURLRef const url = UTTypeCopyDeclaringBundleURL(name);
    if (url == NULL)
        return false;
    const bool found = CFURLGetFileSystemRepresentation(url, true, path, sizeof(path)) &&
                       strncmp((const char *)path, "/System/", 8) == 0;
    CFRelease(url);
    return found;
}

// The name of a type, or what is said in its place.
static const char *shown(CFStringRef name, char out[TEXT_SIZE])
{
    if (name == NULL)
        return "null";
    if (!UTTypeIsDynamic(name) && !of_the_system(name))
        return "other";
    return text_of(name, out);
}

static void value_of(const char *type, const char *key, CFTypeRef value)
{
    char text[TEXT_SIZE];
    if (CFGetTypeID(value) == CFStringGetTypeID()) {
        probe_note("tag", "type=%s key=%s value=%s", type, key, text_of(value, text));
    }
    else if (CFGetTypeID(value) == CFArrayGetTypeID()) {
        for (CFIndex i = 0; i < CFArrayGetCount(value); i++) {
            CFTypeRef const one = CFArrayGetValueAtIndex(value, i);
            if (CFGetTypeID(one) == CFStringGetTypeID())
                probe_note("tag", "type=%s key=%s n=%ld value=%s", type, key, (long)i,
                           text_of(one, text));
        }
    }
}

static void conforms(const char *type, CFTypeRef value)
{
    char text[TEXT_SIZE];
    const bool many = CFGetTypeID(value) == CFArrayGetTypeID();
    const CFIndex count = many ? CFArrayGetCount(value) : 1;
    for (CFIndex i = 0; i < count; i++) {
        CFTypeRef const one = many ? CFArrayGetValueAtIndex(value, i) : value;
        if (CFGetTypeID(one) != CFStringGetTypeID())
            continue;
        probe_note("conforms", "type=%s n=%ld to=%s", type, (long)i, shown(one, text));
        remember(one);
    }
}

static void declaration(CFStringRef name)
{
    char type[TEXT_SIZE];
    char text[TEXT_SIZE];

    if (!of_the_system(name)) {
        // The name is printed only when this file holds it.
        for (size_t i = 0; i < sizeof(first_names) / sizeof(first_names[0]); i++)
            if (strcmp(text_of(name, type), first_names[i]) == 0)
                probe_note("type", "name=%s system=0 declared=%d", type, UTTypeIsDeclared(name));
        return;
    }
    text_of(name, type);
    // Not UTTypeCopyDescription: it answers in the person's language.
    CFDictionaryRef const all = UTTypeCopyDeclaration(name);
    CFTypeRef const description =
        all != NULL ? CFDictionaryGetValue(all, kUTTypeDescriptionKey) : NULL;
    const bool plain = description != NULL && CFGetTypeID(description) == CFStringGetTypeID();
    probe_note("type", "name=%s system=1 declared=%d description=%s", type, UTTypeIsDeclared(name),
               plain ? text_of(description, text) : "none");

    static const CFStringRef *const classes[] = {&kUTTagClassFilenameExtension,
                                                 &kUTTagClassMIMEType, &kUTTagClassOSType,
                                                 &kUTTagClassNSPboardType};
    for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
        char class_name[TEXT_SIZE];
        CFStringRef const tag = UTTypeCopyPreferredTagWithClass(name, *classes[i]);
        if (tag == NULL)
            continue;
        probe_note("preferred-tag", "type=%s class=%s value=%s", type,
                   text_of(*classes[i], class_name), text_of(tag, text));
        CFRelease(tag);
    }

    if (all == NULL)
        return;
    CFTypeRef const parents = CFDictionaryGetValue(all, kUTTypeConformsToKey);
    if (parents != NULL)
        conforms(type, parents);
    CFTypeRef const tags = CFDictionaryGetValue(all, kUTTypeTagSpecificationKey);
    if (tags != NULL && CFGetTypeID(tags) == CFDictionaryGetTypeID()) {
        for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
            char class_name[TEXT_SIZE];
            CFTypeRef const value = CFDictionaryGetValue(tags, *classes[i]);
            if (value != NULL)
                value_of(type, text_of(*classes[i], class_name), value);
        }
    }
    CFRelease(all);
}

static void look_up(CFStringRef class, const char *kind, const char *tag, CFStringRef within)
{
    char text[TEXT_SIZE];
    char limit[TEXT_SIZE];
    CFStringRef const wanted = CFStringCreateWithCString(NULL, tag, kCFStringEncodingUTF8);
    CFStringRef const best = UTTypeCreatePreferredIdentifierForTag(class, wanted, within);
    CFArrayRef const all = UTTypeCreateAllIdentifiersForTag(class, wanted, within);
    CFIndex others = 0;

    probe_note("for-tag", "class=%s tag=%s within=%s type=%s", kind, tag[0] != '\0' ? tag : "empty",
               within != NULL ? text_of(within, limit) : "none", shown(best, text));
    for (CFIndex i = 0; all != NULL && i < CFArrayGetCount(all); i++) {
        CFStringRef const one = CFArrayGetValueAtIndex(all, i);
        const char *const name = shown(one, text);
        if (strcmp(name, "other") == 0) {
            others++;
            continue;
        }
        probe_note("all-for-tag", "class=%s tag=%s within=%s type=%s", kind,
                   tag[0] != '\0' ? tag : "empty", within != NULL ? limit : "none", name);
        remember(one);
    }
    if (others > 0)
        probe_note("all-for-tag", "class=%s tag=%s others=some", kind, tag);
    if (all != NULL)
        CFRelease(all);
    if (best != NULL)
        CFRelease(best);
    CFRelease(wanted);
}

static void tags(void)
{
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++)
        look_up(kUTTagClassFilenameExtension, "extension", extensions[i], NULL);
    for (size_t i = 0; i < sizeof(mime_types) / sizeof(mime_types[0]); i++)
        look_up(kUTTagClassMIMEType, "mime", mime_types[i], NULL);
    for (size_t i = 0; i < sizeof(os_types) / sizeof(os_types[0]); i++)
        look_up(kUTTagClassOSType, "ostype", os_types[i], NULL);
    look_up(kUTTagClassFilenameExtension, "extension", "ts", CFSTR("public.movie"));
    look_up(kUTTagClassFilenameExtension, "extension", "ts", CFSTR("public.text"));
    look_up(kUTTagClassFilenameExtension, "extension", "txt", CFSTR("public.image"));
    look_up(kUTTagClassFilenameExtension, "extension", "app", CFSTR("public.directory"));
}

// Names for tags that no type has: what they look like, and what the calls say about them.
static void dynamic(void)
{
    static const char *const unknown[] = {
        "q",  "qq",  "qqq", "qqqq", "qqqqq",     "QQQ",
        "q1", "q-q", "q.q", "q q",  "\xc3\xa9q", "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq"};
    static const CFStringRef *const classes[] = {&kUTTagClassFilenameExtension,
                                                 &kUTTagClassMIMEType, &kUTTagClassOSType,
                                                 &kUTTagClassNSPboardType};
    static const CFStringRef *const limits[] = {&kUTTypeData, &kUTTypeText, &kUTTypeDirectory};

    for (size_t i = 0; i < sizeof(unknown) / sizeof(unknown[0]); i++) {
        CFStringRef const tag = CFStringCreateWithCString(NULL, unknown[i], kCFStringEncodingUTF8);
        for (size_t c = 0; c < sizeof(classes) / sizeof(classes[0]); c++) {
            char text[TEXT_SIZE];
            char kind[TEXT_SIZE];
            char again[TEXT_SIZE];
            CFStringRef const name = UTTypeCreatePreferredIdentifierForTag(*classes[c], tag, NULL);
            if (name == NULL) {
                probe_note("dynamic", "class=%s tag=%s type=null", text_of(*classes[c], kind),
                           unknown[i]);
                continue;
            }
            CFStringRef const back = UTTypeCopyPreferredTagWithClass(name, *classes[c]);
            probe_note(
                "dynamic", "class=%s tag=%s type=%s dynamic=%d declared=%d item=%d data=%d back=%s",
                text_of(*classes[c], kind), unknown[i], shown(name, text), UTTypeIsDynamic(name),
                UTTypeIsDeclared(name), UTTypeConformsTo(name, kUTTypeItem),
                UTTypeConformsTo(name, kUTTypeData), text_of(back, again));
            if (back != NULL)
                CFRelease(back);
            CFRelease(name);
        }
        CFRelease(tag);
    }
    for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); i++)
        look_up(kUTTagClassFilenameExtension, "extension", "qqq", *limits[i]);
}

static void comparisons(void)
{
    static const struct {
        const char *one, *other;
    } pairs[] = {{"public.jpeg", "public.image"},
                 {"public.image", "public.jpeg"},
                 {"public.jpeg", "public.jpeg"},
                 {"public.jpeg", "PUBLIC.JPEG"},
                 {"public.html", "public.data"},
                 {"com.apple.application-bundle", "public.data"},
                 {"com.apple.rtfd", "public.directory"},
                 {"org.graphyx.not-there", "public.data"},
                 {"org.graphyx.not-there", "org.graphyx.not-there"},
                 {"", ""},
                 {"", "public.data"}};
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        CFStringRef const one =
            CFStringCreateWithCString(NULL, pairs[i].one, kCFStringEncodingUTF8);
        CFStringRef const other =
            CFStringCreateWithCString(NULL, pairs[i].other, kCFStringEncodingUTF8);
        probe_note("compare", "one=%s other=%s conforms=%d equal=%d", pairs[i].one, pairs[i].other,
                   UTTypeConformsTo(one, other), UTTypeEqual(one, other));
        CFRelease(one);
        CFRelease(other);
    }
}

static void os_type_strings(void)
{
    static const OSType values[] = {'TEXT', 'abc ', 0, 0x01020304, 0x80ff41a5};
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        char text[TEXT_SIZE];
        char hex[TEXT_SIZE];
        CFStringRef const string = UTCreateStringForOSType(values[i]);
        const char *const utf8 = text_of(string, text);
        probe_note("ostype-string", "value=%#x utf8=%s back=%#x", (unsigned)values[i],
                   hex_of(utf8, strlen(utf8), hex),
                   string != NULL ? (unsigned)UTGetOSTypeFromString(string) : 0);
        if (string != NULL)
            CFRelease(string);
    }
}

static void speed(void)
{
    const int count = 100000;
    int yes = 0;
    const double begin = now_ms();
    for (int i = 0; i < count; i++)
        yes += UTTypeConformsTo(kUTTypeJPEG, kUTTypeData);
    probe_note("time", "call=UTTypeConformsTo count=%d yes=%d ms=%.3f", count, yes,
               now_ms() - begin);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(60);
    names = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    known = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);
    must(names != NULL && known != NULL, "collections");
    for (size_t i = 0; i < sizeof(first_names) / sizeof(first_names[0]); i++) {
        CFStringRef const name =
            CFStringCreateWithCString(NULL, first_names[i], kCFStringEncodingUTF8);
        remember(name);
        CFRelease(name);
    }
    tags();
    // The list grows while the types that others conform to are found.
    for (CFIndex i = 0; i < CFArrayGetCount(names); i++)
        declaration(CFArrayGetValueAtIndex(names, i));
    dynamic();
    comparisons();
    os_type_strings();
    speed();
    CFRelease(known);
    CFRelease(names);
    return 0;
}
