/*
 * lang/ui_en.h -- English interface strings (build with: make en).
 * Kept line for line identical to ui_zh.h so both builds behave the same.
 */
#ifndef UI_LANG_H
#define UI_LANG_H

/* list view */
#define UI_EMPTY_DIR "(empty)"
#define UI_STATUS_DIR "<DIR>"

/* help page */
#define UI_HELP_TITLE "help"
static const char *const UI_HELP_LINES[] = {
    " up / down    move selection",
    " left/right   switch to left/right pane",
    " enter / v    open file or enter dir",
    " esc/u        go up one directory",
    " c copy to other pane  o move there",
    " s same dir in other pane  r refresh",
    " del/x delete  y rename  m mkdir",
    " i info  help / h this page  On quit",
    " touch: tap selects, drag scrolls",
    " hold a row for the action menu",
    " viewer: drag or scrollbar, esc back",
    " dialog: enter = yes   esc = no",
};

/* info page */
#define UI_INFO_TITLE "file info"
#define UI_INFO_NONE "(none)"
#define UI_INFO_NAME "name: "
#define UI_INFO_PATH "path: "
#define UI_INFO_SIZE "size: "
#define UI_INFO_TIME "time: "
#define UI_INFO_ATTR "attr: "
#define UI_INFO_TYPE "type: "
#define UI_INFO_DIR "directory"
#define UI_INFO_FILE "file"

/* viewer / dialogs */
#define UI_VIEW_EMPTY "(empty file or read failed)"
#define UI_VIEW_FAIL "(read failed)"
#define UI_CONFIRM_HINT "enter/y = yes    esc/n = no"
#define UI_MENU_OPEN "open"
#define UI_MENU_COPY "copy to other pane"
#define UI_MENU_MOVE "move to other pane"
#define UI_MENU_RENAME "rename"
#define UI_MENU_DELETE "delete"
#define UI_MENU_INFO "info"
#define UI_MENU_CANCEL "cancel"
#define UI_MENU_HEADER "menu"
#define UI_MENU_SYNC "sync other pane"
#define UI_MENU_NIGHT "night mode"
#define UI_MENU_ABOUT "about"
#define UI_ABOUT_TEAM "nbManager (c) nbprime team."
#define UI_ABOUT_BUILD "build "
#define UI_CANNOT_ENTER "cannot enter"
#define UI_DELETE_Q_PRE "delete '"
#define UI_DELETE_Q_POST "'?"
#define UI_DELETING "deleting, please wait"
#define UI_DELETE_FAIL "delete failed"
#define UI_MKDIR_PROMPT "new directory name"
#define UI_MKDIR_FAIL "mkdir failed"
#define UI_RENAME_PROMPT "rename to"
#define UI_RENAME_FAIL "rename failed"
#define UI_COPY_SAME "both panes show the same directory"
#define UI_TARGET_INSIDE "target is inside the source"
#define UI_COPY_Q_PRE "copy '"
#define UI_MOVE_Q_PRE "move '"
#define UI_XFER_Q_POST "' there?"
#define UI_XFER_TO "-> "
#define UI_OVERWRITE_Q_PRE "'"
#define UI_OVERWRITE_Q_POST "' exists, overwrite?"
#define UI_COPYING "copying, please wait"
#define UI_COPIED "copied: "
#define UI_COPY_FAIL "copy failed"
#define UI_MOVING "moving, please wait"
#define UI_MOVED "moved: "
#define UI_MOVE_FAIL "move failed"
#define UI_QUIT_Q "quit the file manager?"

#endif
