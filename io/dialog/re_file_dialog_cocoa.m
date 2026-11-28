#import <AppKit/AppKit.h>

#include "vex.h"
#include "io/dialog/re_file_dialog.h"

#include <string.h>

;;PLATFORM_EXCLUSIVE("macOS")
;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: ReFileDialogCocoa (re/io/dialog/re_file_dialog_cocoa.m)
 * ============================================================================
 * Native macOS Open/Save/Folder file chooser backend owned by re/io/dialog.
 * Runs out-of-process via /usr/bin/osascript (NSTask + NSPipe) on re's
 * background IoThread so Thread 0 never pauses and Apple's XPC panel helpers
 * terminate immediately when dismissed. Returns false immediately when NSApp
 * is nil so headless CI runs never spawn UI panels.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * MODULE: ReFileDialogCocoa (io/dialog/re_file_dialog_cocoa.m)
 * ============================================================================
 * Out-of-process macOS file/folder chooser implementation.
 *
 * --FUNCTIONS----------------------------
 * public   ReFileDialog_platformRun    executes open/save/folder picker
 * private  cocoaCopyBoundedPath        strips trailing newlines safely
 * private  cocoaAppendEscaped          escapes quotes/backslashes for script
 * private  cocoaAppendFilterTypes      formats extension list for osascript
 * private  cocoaRunOsascript           spawns /usr/bin/osascript and reads path
 * ============================================================================
 */

#if defined(VEX_PLATFORM_APPLE)

static bool cocoaCopyBoundedPath(utf8 *outPath, bytes cap, string src)
{
    if (!outPath || cap == 0u)
        return false;

    memset(outPath, 0, cap);
    if (!src || src[0] == '\0')
        return false;

    bytes len = strlen(src);
    while (len > 0u && (src[len - 1u] == '\n' || src[len - 1u] == '\r'))
        len--;

    if (len == 0u || len >= cap)
        return false;

    memcpy(outPath, src, len);
    outPath[len] = 0;
    return true;
}

static fn cocoaAppendEscaped(NSMutableString *dst, string src)
{
    if (!dst || !src)
        return;

    bytes len = strlen(src);
    for (bytes i = 0u; i < len; i++) {
        utf8 ch = src[i];
        if (ch == '"' || ch == '\\')
            [dst appendFormat:@"\\%c", ch];
        else if (ch >= 32 && ch <= 126)
            [dst appendFormat:@"%c", ch];
    }
}

static fn cocoaAppendFilterTypes(NSMutableString *script, string filterExt)
{
    if (!script || !filterExt || filterExt[0] == '\0')
        return;

    NSMutableArray *exts = [NSMutableArray array];
    bytes len = strlen(filterExt);
    bytes start = 0u;
    while (start < len) {
        bytes end = start;
        while (end < len && filterExt[end] != ',' && filterExt[end] != ';')
            end++;

        while (start < end && (filterExt[start] == ' ' || filterExt[start] == '*' || filterExt[start] == '.'))
            start++;

        while (end > start && filterExt[end - 1u] == ' ')
            end--;

        if (end > start && (end - start) < 32u) {
            utf8 extBuf[32];
            memset(extBuf, 0, sizeof(extBuf));
            memcpy(extBuf, filterExt + start, end - start);
            NSString *extStr = [NSString stringWithUTF8String:extBuf];
            if (extStr && extStr.length > 0)
                [exts addObject:extStr];
        }
        start = end + 1u;
    }

    if (exts.count == 0u)
        return;

    [script appendString:@" of type {"];
    for (NSUInteger i = 0u; i < exts.count; i++) {
        if (i > 0u)
            [script appendString:@", "];
        [script appendString:@"\""];
        cocoaAppendEscaped(script, [[exts objectAtIndex:i] UTF8String]);
        [script appendString:@"\""];
    }
    [script appendString:@"}"];
}

static bool cocoaRunOsascript(NSString *script, utf8 *outPath, bytes cap)
{
    if (!script || !outPath || cap == 0u)
        return false;

    NSTask *task = [[NSTask alloc] init];
    NSPipe *outPipe = [NSPipe pipe];
    NSPipe *errPipe = [NSPipe pipe];
    if (!task || !outPipe || !errPipe) {
#if !__has_feature(objc_arc)
        [task release];
#endif
        return false;
    }

    [task setExecutableURL:[NSURL fileURLWithPath:@"/usr/bin/osascript"]];
    [task setArguments:@[@"-e", script]];
    [task setStandardOutput:outPipe];
    [task setStandardError:errPipe];

    NSError *launchErr = nil;
    BOOL launched = [task launchAndReturnError:&launchErr];
    if (!launched || launchErr) {
#if !__has_feature(objc_arc)
        [task release];
#endif
        return false;
    }

    NSData *data = [[outPipe fileHandleForReading] readDataToEndOfFile];
    [task waitUntilExit];
    i32 status = (i32) [task terminationStatus];
#if !__has_feature(objc_arc)
    [task release];
#endif

    if (status != 0 || !data || data.length == 0u)
        return false;

    NSString *result = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (!result)
        return false;

    bool ok = cocoaCopyBoundedPath(outPath, cap, [result UTF8String]);
#if !__has_feature(objc_arc)
    [result release];
#endif
    return ok;
}

bool ReFileDialog_platformRun(ReFileDialogMode mode, string title,
                              string defaultName, string filterExt,
                              utf8 *outPath, bytes cap)
{
    if (!outPath || cap == 0u)
        return false;

    outPath[0] = 0;
    if (!NSApp)
        return false;

    bool picked = false;
    @autoreleasepool {
        NSMutableString *script = nil;
        if (mode == RE_FILE_DIALOG_SAVE) {
            script = [NSMutableString stringWithString:@"POSIX path of (choose file name"];
        } else if (mode == RE_FILE_DIALOG_FOLDER) {
            script = [NSMutableString stringWithString:@"POSIX path of (choose folder"];
        } else {
            script = [NSMutableString stringWithString:@"POSIX path of (choose file"];
        }

        if (title && title[0] != '\0') {
            [script appendString:@" with prompt \""];
            cocoaAppendEscaped(script, title);
            [script appendString:@"\""];
        }

        if (mode == RE_FILE_DIALOG_SAVE && defaultName && defaultName[0] != '\0') {
            [script appendString:@" default name \""];
            cocoaAppendEscaped(script, defaultName);
            [script appendString:@"\""];
        }

        if (mode == RE_FILE_DIALOG_OPEN)
            cocoaAppendFilterTypes(script, filterExt);

        [script appendString:@")"];
        picked = cocoaRunOsascript(script, outPath, cap);
    }

    return picked;
}

#endif
