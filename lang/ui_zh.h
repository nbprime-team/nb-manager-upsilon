/*
 * lang/ui_zh.h -- Chinese interface strings (default build).
 *
 * Every piece of visible text lives in a lang/ui_XX.h header so the same code produces a
 * Chinese and an English build (fm.elf / fmen.elf).  Strings must stay inside 320 px:
 * ASCII 8 px per cell, CJK 16 px per cell, so a Chinese line may be up to ~19 characters
 * and an English line up to ~39.
 */
#ifndef UI_LANG_H
#define UI_LANG_H

/* list view */
#define UI_EMPTY_DIR "（空目录）"
#define UI_STATUS_DIR "<目录>"

/* help page */
#define UI_HELP_TITLE "帮助"
static const char *const UI_HELP_LINES[] = {
    " 上/下        移动选择",
    " 左/右        切换到左栏/右栏",
    " 回车 / v     打开文件或进入目录",
    " Esc/u        返回上一级",
    " c 复制到对侧   o 移动到对侧",
    " s 对侧打开本目录   r 刷新",
    " Del/x 删除   y 重命名   m 新建目录",
    " i 信息   help / h 本页   On 退出",
    " 触屏：点选，拖动滚动",
    " 长按一行弹出操作菜单",
    " 查看器：拖动/滚动条  esc 返回",
    " 对话框：回车=是  esc=否",
};

/* info page */
#define UI_INFO_TITLE "文件信息"
#define UI_INFO_NONE "（无）"
#define UI_INFO_NAME "名称："
#define UI_INFO_PATH "路径："
#define UI_INFO_SIZE "大小："
#define UI_INFO_TIME "时间："
#define UI_INFO_ATTR "属性："
#define UI_INFO_TYPE "类型："
#define UI_INFO_DIR "目录"
#define UI_INFO_FILE "文件"

/* viewer / dialogs */
#define UI_VIEW_EMPTY "(空文件或读取失败)"
#define UI_VIEW_FAIL "(读取失败)"
#define UI_CONFIRM_HINT "回车/y = 是    esc/n = 否"
#define UI_MENU_OPEN "打开"
#define UI_MENU_COPY "复制到对侧"
#define UI_MENU_MOVE "移动到对侧"
#define UI_MENU_RENAME "重命名"
#define UI_MENU_DELETE "删除"
#define UI_MENU_INFO "信息"
#define UI_MENU_CANCEL "取消"
#define UI_MENU_HEADER "菜单"
#define UI_MENU_SYNC "对侧同步路径"
#define UI_MENU_NIGHT "夜间模式"
#define UI_MENU_ABOUT "关于"
#define UI_ABOUT_TEAM "nbManager (c) nbprime team."
#define UI_ABOUT_BUILD "build "
#define UI_CANNOT_ENTER "无法进入"
#define UI_DELETE_Q_PRE "删除 '"
#define UI_DELETE_Q_POST "'？"
#define UI_DELETING "正在删除，请稍候"
#define UI_DELETE_FAIL "删除失败"
#define UI_MKDIR_PROMPT "新建目录名"
#define UI_MKDIR_FAIL "创建失败"
#define UI_RENAME_PROMPT "重命名为"
#define UI_RENAME_FAIL "重命名失败"
#define UI_COPY_SAME "两栏是同一目录"
#define UI_TARGET_INSIDE "目标在源目录之内"
#define UI_COPY_Q_PRE "复制 '"
#define UI_MOVE_Q_PRE "移动 '"
#define UI_XFER_Q_POST "' 到对侧？"
#define UI_XFER_TO "→ "
#define UI_OVERWRITE_Q_PRE "'"
#define UI_OVERWRITE_Q_POST "' 已存在，覆盖？"
#define UI_COPYING "正在复制，请稍候"
#define UI_COPIED "已复制："
#define UI_COPY_FAIL "复制失败"
#define UI_MOVING "正在移动，请稍候"
#define UI_MOVED "已移动："
#define UI_MOVE_FAIL "移动失败"
#define UI_QUIT_Q "退出文件管理器？"

#endif
