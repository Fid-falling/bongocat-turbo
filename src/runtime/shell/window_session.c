/*
 * 会话体检（见 window_session.h）。
 *
 * 单独成文件是为了守住 shell/window.c 的 500 行上限，也让"哪些环境被支持"这条规则
 * 只有一个出处。
 */
#include "window_session.h"

#include "bongo_cat/log.h"

#include <SDL3/SDL.h>

BongoCatResult bongo_cat_window_check_session(BongoCatError *error) {
#if defined(__linux__)
    /*
     * 判定用环境变量而不是 SDL 的视频驱动名: 没有 DISPLAY/WAYLAND_DISPLAY 时 SDL 仍可能
     * 选中 wayland 驱动（连到残留的 socket），窗口"建出来了"但用户屏幕上什么都没有。
     * 真实的桌面会话一定会设置其中之一，所以按环境变量判断既简单又不会误伤。
     */
    const char *x11 = SDL_getenv("DISPLAY");
    const char *wayland = SDL_getenv("WAYLAND_DISPLAY");
    const bool has_x11 = x11 && x11[0];
    const bool has_wayland = wayland && wayland[0];
    int display_count = 0;
    SDL_GetDisplays(&display_count);
    const char *driver = SDL_GetCurrentVideoDriver();
    SDL_LogInfo(BONGO_CAT_LOG_LIFECYCLE,
        "[video] 当前驱动=%s, 显示器数=%d, DISPLAY=%s, WAYLAND_DISPLAY=%s",
        driver ? driver : "(null)", display_count,
        has_x11 ? x11 : "(unset)", has_wayland ? wayland : "(unset)");
    if (!has_x11 && !has_wayland) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_PLATFORM,
            "BongoCat needs a graphical desktop session (X11 or Wayland/XWayland), "
            "but neither DISPLAY nor WAYLAND_DISPLAY is set. "
            "Run it inside a desktop session; for headless testing use xvfb-run.");
        return BONGO_CAT_ERROR_PLATFORM;
    }
#else
    (void)error;
#endif
    return BONGO_CAT_OK;
}
