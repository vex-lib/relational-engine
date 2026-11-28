#ifndef RE_IO_FILE_DIALOG_INTERNAL_H
#define RE_IO_FILE_DIALOG_INTERNAL_H

#include "io/dialog/re_file_dialog.h"

/**
 * Queued async file dialog request executed on re's dedicated IoThread.
 *
 * ReFileDialogMode mode      - open, save, or folder selection
 * utf8 title[]               - dialog prompt text
 * utf8 defaultName[]         - default filename for save mode
 * utf8 filterExt[]           - comma/semicolon extension filter list
 * ReFileDialogDoneFn onDone  - completion callback fired on IO thread
 * any userdata               - caller context forwarded to onDone
 */
typedef struct ReFileDialogTask {
    ReFileDialogMode mode;
    utf8 title[RE_FILE_DIALOG_TITLE_CAP];
    utf8 defaultName[RE_FILE_DIALOG_NAME_CAP];
    utf8 filterExt[RE_FILE_DIALOG_FILTER_CAP];
    ReFileDialogDoneFn onDone;
    any userdata;
} ReFileDialogTask;

#endif
