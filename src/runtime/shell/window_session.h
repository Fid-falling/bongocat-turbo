#ifndef BONGO_CAT_WINDOW_SESSION_H
#define BONGO_CAT_WINDOW_SESSION_H

#include "bongo_cat/common.h"

/*
 * 建窗前的"会话体检"。
 *
 * 目前只有 Linux 有实际内容：要求存在图形化桌面会话（DISPLAY 或 WAYLAND_DISPLAY），
 * 否则直接报错退出 —— 没有显示时 SDL 仍可能建出窗口，用户却什么都看不到，表现成
 * "双击后毫无反应、进程还在"。其它平台恒返回 OK。
 */
BongoCatResult bongo_cat_window_check_session(BongoCatError *error);

#endif
