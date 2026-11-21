if(WIN32)
  enable_language(RC)
  target_sources(bongo_cat_runtime PRIVATE
    src/platform/windows/windows.c
    src/platform/windows/windows_directory.c
    src/platform/windows/windows_package.c
    src/platform/windows/windows_startup.c
    # 开机自启 (启动文件夹快捷方式 + 最高权限计划任务): 从 windows_startup.c 拆出,
    # 与单实例/唤醒没有共享状态 (见行数策略 cmake/CheckLines.cmake)。
    src/platform/windows/windows_autostart.c
    src/platform/windows/windows_update_handoff.c
    # 自动更新的隐藏助手模式 (--apply-update): 等旧进程退出 -> 替换 exe -> 重启
    src/platform/windows/windows_update_apply.c
    src/platform/windows/windows_borderless.c
    src/platform/windows/windows_capture.c
    src/platform/windows/windows_transparency.c
    src/platform/windows/windows_elevate.c
    src/platform/windows/windows_pointer.c
    src/platform/windows/windows_snapshot.c
    src/platform/windows/windows_snapshot_image.c
    src/platform/windows/windows_snapshot_input.c
    src/platform/windows/windows_dialog.c
    src/platform/windows/windows_input.c
    src/platform/windows/windows_input_receiver.c
    src/platform/windows/windows_input_registration.c
    src/platform/windows/windows_input_devices.c
    src/platform/windows/windows_input_packets.c
    src/platform/windows/windows_input_relative.c
    src/platform/windows/windows_input_detection.c
    src/platform/windows/windows_input_probe.c
    src/platform/windows/windows_popup.c
    src/platform/windows/windows_layered.c
    src/platform/windows/windows_layered_frame.c
    src/platform/windows/windows_layered_state.c
    src/platform/windows/windows_layered_window.c
    src/platform/windows/windows_opacity.c
    src/platform/windows/windows_tray.c
    src/platform/windows/windows_assets.c
    src/platform/windows/windows_capture_probe.c
    # 自检用的三个系统事实 (RtlGetVersion / GetNativeSystemInfo / GetDiskFreeSpaceExW)
    src/platform/windows/windows_selfcheck.c
    # 崩溃兜底: 未处理异常 -> 异常码 + 出错模块名写日志 (不吞异常)
    src/platform/windows/windows_crash.c
    # 用户自备 Cubism Core 的加载/校验(LoadLibraryW + 三符号探测 + PE 架构判定)
    src/platform/windows/windows_live2d_core.c)
  target_include_directories(bongo_cat_runtime PRIVATE
    src/platform/windows)
  target_link_libraries(bongo_cat_runtime PRIVATE
    dwmapi ole32 shell32 user32 uuid windowscodecs advapi32
    winhttp)
elseif(APPLE)
  find_package(CURL REQUIRED)
  enable_language(OBJC)
  target_sources(bongo_cat_runtime PRIVATE
    src/platform/macos/macos.m
    src/platform/macos/macos_preferences.m
    src/platform/macos/macos_input.m
    src/platform/macos/macos_keys.m
    src/platform/macos/macos_tray.m)
  target_link_libraries(bongo_cat_runtime PRIVATE "-framework Cocoa"
    "-framework ApplicationServices" CURL::libcurl)
else()
  find_package(CURL REQUIRED)
  find_package(X11 REQUIRED)
  if(NOT TARGET X11::Xi OR NOT TARGET X11::Xfixes)
    message(FATAL_ERROR
      "Linux native build requires XInput2 and Xfixes development packages")
  endif()
  target_sources(bongo_cat_runtime PRIVATE
    # 提权/拖放放行: 文件内部已按平台分叉, 非 Windows 分支给的是 no-op 桩 (恒 false /
    # 空操作), 所以 Linux 也要编它 —— 否则 is_elevated / allow_file_drop 等符号缺失。
    src/platform/windows/windows_elevate.c
    src/platform/linux/linux.c
    src/platform/linux/linux_evdev.c
    src/platform/linux/linux_evdev_devices.c
    src/platform/linux/linux_evdev_events.c
    src/platform/linux/linux_evdev_keys.c
    src/platform/linux/linux_x11.c)
  target_link_libraries(bongo_cat_runtime PRIVATE
    X11::X11 X11::Xi X11::Xfixes m CURL::libcurl)
  target_link_libraries(bongo_cat_core PRIVATE m)
endif()
