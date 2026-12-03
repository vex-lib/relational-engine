#include "vex.h"
#include "io/dialog/re_file_dialog_internal.h"
#include "io/io_thread.h"
#include "nio/mem.h"
#include "type/re_type.h"

#include <stdio.h>
#include <string.h>

#define TYPE_RE_FILE_DIALOG_TASK Type_make(PROJ_RELATIONAL_ENGINE, FORM_SINGLETON, 4u)

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: ReFileDialog (re/io/dialog/re_file_dialog.c)
 * ============================================================================
 * Cross-platform file dialog router owned by Relational Engine. Dispatches
 * open/save/folder requests asynchronously onto IoThread_default() so Thread 0
 * never blocks while waiting for user selection. Platform backends: macOS in
 * re_file_dialog_cocoa.m, Linux via zenity/kdialog pipe, Windows COM seam.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * MODULE: ReFileDialog (io/dialog/re_file_dialog.c)
 * ============================================================================
 * Sync and async OS file picker entry points plus headless CI mock override.
 *
 * --FUNCTIONS----------------------------
 * public   ReFileDialog_open               sync open file picker
 * public   ReFileDialog_save               sync save file picker
 * public   ReFileDialog_folder             sync folder picker
 * public   ReFileDialog_openAsync          async open picker on IoThread
 * public   ReFileDialog_saveAsync          async save picker on IoThread
 * public   ReFileDialog_folderAsync        async folder picker on IoThread
 * public   ReFileDialog_setHeadlessMockPath sets deterministic test path
 * public   ReFileDialog_headlessMockPath   reads active mock path
 * private  dialogCopyBounded               bounded NUL-terminated copy
 * private  dialogTryMock                   returns mock path when configured
 * private  dialogTaskExec                  IoThread worker callback
 * private  dialogDispatchAsync             allocates and submits async task
 * ============================================================================
 */

static utf8 s_reMockPath[RE_FILE_DIALOG_PATH_CAP];

static fn dialogCopyBounded(utf8 *dst, bytes cap, string src)
{
    if (!dst || cap == 0u)
        return;

    memset(dst, 0, cap);
    if (!src)
        return;

    bytes len = strlen(src);
    if (len >= cap)
        len = cap - 1u;

    memcpy(dst, src, len);
    dst[len] = 0;
}

static bool dialogTryMock(utf8 *outPath, bytes cap)
{
    if (!outPath || cap == 0u)
        return false;

    if (s_reMockPath[0] == '\0')
        return false;

    bytes len = strlen(s_reMockPath);
    if (len >= cap)
        return false;

    memcpy(outPath, s_reMockPath, len);
    outPath[len] = 0;
    return true;
}

;;GETTER
static ReFileDialogMode taskMode(const ReFileDialogTask *t)
{
    return (*t).mode;
}

;;SETTER
static fn taskSetMode(ReFileDialogTask *t, ReFileDialogMode mode)
{
    (*t).mode = mode;
}

;;GETTER
static utf8 *taskTitleMut(ReFileDialogTask *t)
{
    return (*t).title;
}

;;GETTER
static string taskTitle(const ReFileDialogTask *t)
{
    return (string) (*t).title;
}

;;GETTER
static utf8 *taskDefaultNameMut(ReFileDialogTask *t)
{
    return (*t).defaultName;
}

;;GETTER
static string taskDefaultName(const ReFileDialogTask *t)
{
    return (string) (*t).defaultName;
}

;;GETTER
static utf8 *taskFilterExtMut(ReFileDialogTask *t)
{
    return (*t).filterExt;
}

;;GETTER
static string taskFilterExt(const ReFileDialogTask *t)
{
    return (string) (*t).filterExt;
}

;;GETTER
static ReFileDialogDoneFn taskOnDone(const ReFileDialogTask *t)
{
    return (*t).onDone;
}

;;SETTER
static fn taskSetOnDone(ReFileDialogTask *t, ReFileDialogDoneFn onDone, any userdata)
{
    (*t).onDone = onDone;
    (*t).userdata = userdata;
}

;;GETTER
static any taskUserdata(const ReFileDialogTask *t)
{
    return (*t).userdata;
}

#if !defined(VEX_PLATFORM_APPLE)
bool ReFileDialog_platformRun(ReFileDialogMode mode, string title,
                              string defaultName, string filterExt,
                              utf8 *outPath, bytes cap)
{
    (discard) title;
    (discard) defaultName;
    (discard) filterExt;
    if (!outPath || cap == 0u)
        return false;

    outPath[0] = 0;

#if defined(VEX_PLATFORM_LINUX)
    string cmd = "zenity --file-selection 2>/dev/null";
    if (mode == RE_FILE_DIALOG_SAVE)
        cmd = "zenity --file-selection --save --confirm-overwrite 2>/dev/null";
    else if (mode == RE_FILE_DIALOG_FOLDER)
        cmd = "zenity --file-selection --directory 2>/dev/null";

    FILE *pipe = popen(cmd, "r");
    if (!pipe)
        return false;

    utf8 buf[RE_FILE_DIALOG_PATH_CAP];
    memset(buf, 0, sizeof(buf));
    string line = fgets((utf8*) buf, (i32) sizeof(buf), pipe);
    i32 status = pclose(pipe);
    if (status != 0 || !line)
        return false;

    bytes len = strlen(buf);
    while (len > 0u && (buf[len - 1u] == '\n' || buf[len - 1u] == '\n'))
        len--;

    if (len == 0u || len >= cap)
        return false;

    memcpy(outPath, buf, len);
    outPath[len] = 0;
    return true;
#else
    (discard) mode;
    return false;
#endif
}
#endif

bool ReFileDialog_open(string title, string filterExt, utf8 *outPath, bytes cap)
{
    if (!outPath || cap == 0u)
        return false;

    outPath[0] = 0;
    if (dialogTryMock(outPath, cap))
        return true;

    return ReFileDialog_platformRun(RE_FILE_DIALOG_OPEN, title, nullptr,
                                    filterExt, outPath, cap);
}

bool ReFileDialog_save(string title, string defaultName, string filterExt,
                       utf8 *outPath, bytes cap)
{
    if (!outPath || cap == 0u)
        return false;

    outPath[0] = 0;
    if (dialogTryMock(outPath, cap))
        return true;

    return ReFileDialog_platformRun(RE_FILE_DIALOG_SAVE, title, defaultName,
                                    filterExt, outPath, cap);
}

bool ReFileDialog_folder(string title, utf8 *outPath, bytes cap)
{
    if (!outPath || cap == 0u)
        return false;

    outPath[0] = 0;
    if (dialogTryMock(outPath, cap))
        return true;

    return ReFileDialog_platformRun(RE_FILE_DIALOG_FOLDER, title, nullptr,
                                    nullptr, outPath, cap);
}

;;CONSTRUCTOR
static ReFileDialogTask *dialogTaskInit(ReFileDialogMode mode, string title,
                                        string defaultName, string filterExt,
                                        ReFileDialogDoneFn onDone, any userdata)
{
    ReFileDialogTask *task = (ReFileDialogTask*) Memory_alloc(
        TYPE_RE_FILE_DIALOG_TASK, Re_arena(), sizeof(ReFileDialogTask));
    if (!task)
        return nullptr;

    memset(task, 0, sizeof(ReFileDialogTask));
    taskSetMode(task, mode);
    dialogCopyBounded(taskTitleMut(task), RE_FILE_DIALOG_TITLE_CAP, title);
    dialogCopyBounded(taskDefaultNameMut(task), RE_FILE_DIALOG_NAME_CAP, defaultName);
    dialogCopyBounded(taskFilterExtMut(task), RE_FILE_DIALOG_FILTER_CAP, filterExt);
    taskSetOnDone(task, onDone, userdata);
    return task;
}

;;DECONSTRUCT
static fn dialogTaskDestroy(ReFileDialogTask *task)
{
    if (task)
        Memory_freeRaw(task);
}

static fn dialogTaskExec(any arg)
{
    ReFileDialogTask *task = (ReFileDialogTask*) arg;
    if (!task)
        return;

    utf8 outPath[RE_FILE_DIALOG_PATH_CAP];
    memset(outPath, 0, sizeof(outPath));
    bool ok = false;

    ReFileDialogMode mode = taskMode(task);
    if (mode == RE_FILE_DIALOG_SAVE) {
        ok = ReFileDialog_save(taskTitle(task), taskDefaultName(task),
                               taskFilterExt(task), outPath, sizeof(outPath));
    } else if (mode == RE_FILE_DIALOG_FOLDER) {
        ok = ReFileDialog_folder(taskTitle(task), outPath, sizeof(outPath));
    } else {
        ok = ReFileDialog_open(taskTitle(task), taskFilterExt(task),
                               outPath, sizeof(outPath));
    }

    ReFileDialogDoneFn doneFn = taskOnDone(task);
    any ud = taskUserdata(task);
    dialogTaskDestroy(task);

    if (doneFn)
        doneFn(ok, ok ? (string) outPath : "", ud);
}

static bool dialogDispatchAsync(ReFileDialogMode mode, string title,
                                string defaultName, string filterExt,
                                ReFileDialogDoneFn onDone, any userdata)
{
    ReFileDialogTask *task = dialogTaskInit(mode, title, defaultName,
                                            filterExt, onDone, userdata);
    if (!task)
        return false;

    if (!IoThread_submitDefault(dialogTaskExec, task)) {
        dialogTaskDestroy(task);
        return false;
    }

    return true;
}

bool ReFileDialog_openAsync(string title, string filterExt,
                            ReFileDialogDoneFn onDone, any userdata)
{
    return dialogDispatchAsync(RE_FILE_DIALOG_OPEN, title, nullptr,
                               filterExt, onDone, userdata);
}

bool ReFileDialog_saveAsync(string title, string defaultName, string filterExt,
                            ReFileDialogDoneFn onDone, any userdata)
{
    return dialogDispatchAsync(RE_FILE_DIALOG_SAVE, title, defaultName,
                               filterExt, onDone, userdata);
}

bool ReFileDialog_folderAsync(string title, ReFileDialogDoneFn onDone, any userdata)
{
    return dialogDispatchAsync(RE_FILE_DIALOG_FOLDER, title, nullptr,
                               nullptr, onDone, userdata);
}

fn ReFileDialog_setHeadlessMockPath(string path)
{
    dialogCopyBounded(s_reMockPath, RE_FILE_DIALOG_PATH_CAP, path);
}

string ReFileDialog_headlessMockPath()
{
    return (string) s_reMockPath;
}
