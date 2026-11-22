/*
 * 自检第 7 组: 输入。
 *
 * 只读状态, **不做深度测试**: 真实的按键注入会污染用户正在用的输入队列, 还要求窗口
 * 有焦点; 自检只要能回答"接收器线程还在跑吗"就够了 —— 它不在跑时按键不会有任何反应,
 * 而那正是用户会误报成"桌宠坏了"的情形。
 */
#include "selfcheck_internal.h"

#include "bongo_cat/app.h"
#include "bongo_cat/platform.h"

#include <stdio.h>

#ifdef _WIN32
#include "windows_input.h"
#endif

void bongo_cat_selfcheck_input(BongoCatSelfCheckBuilder *builder,
    struct BongoCatApp *app) {
    bongo_cat_selfcheck_section(builder, "输入");
    if (!app) {
        bongo_cat_selfcheck_add(builder, BONGO_CAT_SELFCHECK_FAIL, "输入接收器",
            "应用状态未就绪，无法确认输入接收器");
        return;
    }
#ifdef _WIN32
    if (bongo_cat_platform_input_receiver_active(&app->platform))
        bongo_cat_selfcheck_add(builder, BONGO_CAT_SELFCHECK_PASS, "输入接收器",
            "Raw Input 接收线程正在运行（键盘/鼠标输入会送到模型）");
    else
        bongo_cat_selfcheck_add(builder, BONGO_CAT_SELFCHECK_FAIL, "输入接收器",
            "Raw Input 接收线程未运行：键盘/鼠标输入不会生效（常见原因是"
            "接收器启动失败或已被其它实例占用，详见日志 [input] 行）");
#else
    /* Linux 走 XInput2/evdev 的全局拾取，没有 Windows 那种"Raw Input 接收线程"，
       所以这条检查在 Linux 上不适用 —— 判"通过"并说明原因，避免用户把警告当故障。 */
    bongo_cat_selfcheck_add(builder, BONGO_CAT_SELFCHECK_PASS, "输入接收器",
        "Linux 使用 XInput2 全局拾取（无独立接收线程，该检查不适用）");
#endif
}
