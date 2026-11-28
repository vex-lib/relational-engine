#ifndef RE_IO_FILE_DIALOG_H
#define RE_IO_FILE_DIALOG_H

/**
 * io/dialog/re_file_dialog.h -- cross-platform OS file picker owned by re.
 * Aggregates macOS (out-of-process osascript), Windows (COM File Dialog),
 * and Linux (zenity/kdialog) behind one async-first API running on re's
 * dedicated IoThread so Thread 0 never blocks while choosing a file.
 */

#include "vex.h"

enum {
    RE_FILE_DIALOG_PATH_CAP   = 1024u,
    RE_FILE_DIALOG_TITLE_CAP  = 256u,
    RE_FILE_DIALOG_NAME_CAP   = 256u,
    RE_FILE_DIALOG_FILTER_CAP = 256u
};

;;CLASSNAME("ReFileDialogMode")

typedef enum ReFileDialogMode {
    RE_FILE_DIALOG_OPEN   = 0,
    RE_FILE_DIALOG_SAVE   = 1,
    RE_FILE_DIALOG_FOLDER = 2
} ReFileDialogMode;

typedef fn (*ReFileDialogDoneFn)(bool accepted, string path, any userdata);

bool ReFileDialog_open(string title, string filterExt, utf8 *outPath, bytes cap);
bool ReFileDialog_save(string title, string defaultName, string filterExt,
                       utf8 *outPath, bytes cap);
bool ReFileDialog_folder(string title, utf8 *outPath, bytes cap);

bool ReFileDialog_openAsync(string title, string filterExt,
                            ReFileDialogDoneFn onDone, any userdata);
bool ReFileDialog_saveAsync(string title, string defaultName, string filterExt,
                            ReFileDialogDoneFn onDone, any userdata);
bool ReFileDialog_folderAsync(string title, ReFileDialogDoneFn onDone, any userdata);

fn ReFileDialog_setHeadlessMockPath(string path);
string ReFileDialog_headlessMockPath();

bool ReFileDialog_platformRun(ReFileDialogMode mode, string title,
                              string defaultName, string filterExt,
                              utf8 *outPath, bytes cap);

#endif
