/*
 * 应用装配入口: 按固定顺序把各子系统拉起来, 顺序本身就是契约。
 *   paths-ready -> configuration-ready -> assets-ready -> window-ready
 *   -> platform-ready -> model-ready -> (第一帧真的呈现) running
 * 每一步的前置条件:
 *   - configuration-ready 之前必须已经读完配置 (settings/session), 之后的代码才允许
 *     依赖设置值; "自动提权"检查就是靠这一点才能被设置项关掉 (否则开机自启会弹 UAC)。
 *   - assets-ready 之前不能建窗口、不能建 i18n: 两者都要 asset_root / locale_root。
 *   - window-ready 之前不能碰 platform 层 (platform_init 需要 SDL_Window)。
 *   - model-ready 之前 live2d 必须已创建, 模型目录必须已扫描。
 * 失败语义: 返回 false 时只填 error, 不做任何释放 —— 调用方 (app_entry.c) 负责
 * startup_failure + app_shutdown, 而 shutdown 是按指针是否为 NULL 逐个释放的,
 * 所以这里**不要**提前 free 任何已建好的东西。
 * 副进程 (--secondary-pet=, 多宠) 跳过托盘/设置/更新, 并且初始强制不可见。
 */
#include "runtime.h"
#include "bongo_cat/log.h"
#include "storage_paths.h"
#include "bongo_cat/audio.h"
#include "bongo_cat/file.h"
#include "bongo_cat/sound.h"
#include "bongo_cat/i18n.h"
#include "bongo_cat/path.h"
#include "bongo_cat/selfcheck.h"
#include "model_cover_paths.h"
#include "bongo_cat/overlay.h"
#include "bongo_cat/preferences.h"
#include "bongo_cat/tray.h"
#include "preferences_live2d_setup.h"
#include "ui_backend.h"
#include <SDL3/SDL_opengl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void scan_models(BongoCatApp *app) {
    bongo_cat_app_rescan_models(app);
}
/*
 * 启动占位画面: 在模型加载完成之前, 先把模型封面画进桌宠窗口并把窗口显示出来。
 *
 * 为什么值得: 一个 8K 图集的模型要 3~5 秒才加载完 (大头是 SDK 建渲染器), 这段时间窗口一直
 * 是隐藏的 —— 用户看到的就是"双击了但什么都没发生"。封面图上一轮已经生成过
 * (<adapter>/resources/cover.png, 正是设置页卡片上那张), 拿它顶住画面只要一次纹理上传,
 * 于是"猫"几乎立刻出现在桌面上; 之后 Live2D 接管时 overlay 会整体重建, 占位图自动消失。
 *
 * 三处刻意不做:
 *   - 没有封面 (第一次用这个模型) 或上传失败: 什么也不做, 保持"首帧就绪才显示"的老行为;
 *   - 冒烟/自动化: 那些路径会截帧做断言, 早出现一帧占位图会让它们看到"错的画面";
 *   - 副宠: 它的窗口默认隐藏, 由主进程的可见性下发决定。
 */
static void show_startup_placeholder(BongoCatApp *app) {
    if (!app || !app->overlay || !app->live2d || !app->window) return;
    if (app->smoke || app->automated || app->secondary_pet) return;
    const char *id = app->session.active_model_id[0]
        ? app->session.active_model_id : "standard";
    const BongoCatModelEntry *entry = bongo_cat_models_find(&app->models, id);
    if (!entry) entry = bongo_cat_models_find(&app->models, "standard");
    if (!entry || !entry->adapter_directory[0]) return;
    char cover[BONGO_CAT_PATH_CAP];
    if (!bongo_cat_path_join(cover, sizeof(cover), entry->adapter_directory,
            BONGO_CAT_MODEL_COVER_FILE)) return;
    if (!bongo_cat_path_is_file(cover)) return;
    if (!bongo_cat_overlay_effect(app->overlay, cover)) return;
    const uint64_t started = SDL_GetTicksNS();
    bongo_cat_app_render_now(app);
    SDL_LogInfo(BONGO_CAT_LOG_LIFECYCLE,
        "[render] 启动占位: 先用封面显示桌宠 (模型 %s 还在加载), 用时 %.1fms: %s",
        entry->id, (double)(SDL_GetTicksNS() - started) / 1e6, cover);
}
/* 选一个能用的模型: session 里记的 id 可能已经不存在 (用户删过模型/换了机器), 于是
   依次退回 standard -> keyboard -> gamepad, 再退到列表第一个; 最后才尝试重建内置
   模型。整段的存在就是为了让"存档指向的模型没了"不变成启动失败, 而不是为了兜底
   所有错误 —— 一个都加载不起来时才填 error 返回 false。 */
static bool load_selected_model(BongoCatApp *app, BongoCatError *error) {
    const char *candidates[] = {app->session.active_model_id, "standard", "keyboard", "gamepad"};
    for (size_t i = 0; i < 4; ++i) {
        bool duplicate = false;
        for (size_t j = 0; j < i; ++j)
            if (strcmp(candidates[i], candidates[j]) == 0) duplicate = true;
        if (!duplicate && bongo_cat_models_find(&app->models, candidates[i]) &&
            bongo_cat_app_select_model(app, candidates[i])) {
            if (i) SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "Selected model was unavailable; loaded fallback model %s", candidates[i]);
            return true;
        }
    }
    for (size_t i = 0; i < app->models.count; ++i)
        if (bongo_cat_app_select_model(app, app->models.entries[i].id)) return true;
    /* Stored built-ins may themselves be damaged. Retry the packaged assets
       before treating a model failure as a startup failure. */
    if (bongo_cat_model_catalog_add_bundled(app, true)) {
        for (size_t i = 1; i < 4; ++i)
            if (bongo_cat_app_select_model(app, candidates[i])) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Recovered startup using bundled model %s", candidates[i]);
                return true;
            }
    }
    bongo_cat_error_set(error, BONGO_CAT_ERROR_CUBISM,
        "No usable Live2D model could be loaded");
    return false;
}
/*
 * 初始化分两段: app_entry.c 负责进程级的事 (单实例、参数), 这里负责应用装配。
 * 先 memset 再填默认值, 之后每个指针都可能是 NULL, 这是 shutdown 幂等释放的前提。
 * 顺序上 startup_prepare 必须最先 (它解析参数 + 算存储路径 + 装日志), 否则后面的
 * config_store_load 既没有路径也没有日志。
 */
bool bongo_cat_app_initialize(BongoCatApp *app, int argc, char **argv,
    BongoCatError *error) {
    memset(app, 0, sizeof(*app));
    if (argc > 0 && argv && argv[0])
        snprintf(app->executable_path, sizeof(app->executable_path),
            "%s", argv[0]);
    app->smoke_language = -1;
    app->smoke_theme = -1;
    app->smoke_preference_page = -1;
    app->applied_max_fps = -1;
    app->applied_vsync = -1;
    /* -1 = 命令行没有覆盖渲染后端, 按 settings.json 走 */
    app->renderer_override = -1;
    bongo_cat_settings_defaults(&app->settings);
    bongo_cat_session_defaults(&app->session);
    bongo_cat_input_init(&app->input);
    bongo_cat_shortcut_init(&app->shortcut_state);
    bongo_cat_models_init(&app->models);
    if (!bongo_cat_startup_prepare(app, argc, argv, error)) return false;
    bongo_cat_config_store_load(app);
    /* The settings cache_path is only known after the config store loads, so
       re-apply it here. A CLI override was already handled during path prep. */
    {
        BongoCatError cache_error = {0};
        if (bongo_cat_storage_paths_apply_cache(app, &cache_error) == false &&
            app->cache_root_override[0])
            return false;
        if (cache_error.message[0])
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", cache_error.message);
    }
/* 副进程的模型与初始位置都由主进程通过命令行给: 这里覆盖 session, 并且清掉
   "多宠"以外的附加模型, 免得子进程再去读主进程的收藏列表。 */
    if (app->secondary_pet) {
        snprintf(app->session.active_model_id,
            sizeof(app->session.active_model_id), "%s",
            app->secondary_model_id);
        bongo_cat_session_clear_additional_models(&app->session);
        if (!app->session_store_valid && app->secondary_origin_known) {
            app->session.window.position_known = true;
            app->session.window.x = app->secondary_origin_x;
            app->session.window.y = app->secondary_origin_y;
        }
        /* The control file reveals the child on its first update. Starting
           hidden prevents a stale child session from flashing on screen. */
        app->session.window.visible = false;
    } else if (!app->settings.model.multiple_pets)
        bongo_cat_session_clear_additional_models(&app->session);
/* --ci-* 覆盖只影响这一次运行, 不写回配置 (config_store 在 smoke 下完全不落盘)。 */
    if (app->smoke_language >= 0)
        app->settings.app.language = (BongoCatLanguage)app->smoke_language;
    if (app->smoke_theme >= 0) app->settings.app.theme = (BongoCatTheme)app->smoke_theme;
    if (app->smoke_pass_through) app->settings.window.pass_through = true;
    if (app->smoke_model[0])
        snprintf(app->session.active_model_id, sizeof(app->session.active_model_id),
            "%s", app->smoke_model);
    if (!app->secondary_pet && !app->autostart_launch)
        app->session.window.visible = true;
    /* Keep a normally visible session hidden until the renderer has produced
       its first complete frame. The native window is still configured and
       sized below, but no platform gets a chance to expose an empty back
       buffer during model/driver startup. */
/* startup_visibility_pending 与 app_loop.c 里的 reveal_startup 配对: 窗口已经按最终
   尺寸配置好了, 但在第一帧真的端出来之前不让平台显示它, 免得露出空的后台缓冲。 */
    app->startup_visibility_pending = app->session.window.visible;
    bongo_cat_startup_stage(app, "configuration-ready");
    /*
     * "以管理员身份运行"开启、且当前不是管理员时以管理员身份重启自己
     * (ShellExecuteExW 的 runas), 旧进程退出。放在这里是因为要先读配置。
     * 副宠/冒烟不主动提权 (它们是被主进程/自动化拉起来的)。用户取消 UAC 或
     * 提权失败时返回 false, 照常运行。
     */
    if (!app->secondary_pet && !app->smoke &&
        app->settings.app.run_as_admin &&
        bongo_cat_platform_relaunch_elevated_if_needed())
        return true;
    /*
     * 自启升级收口: 走到这里说明本条进程已经是管理员(提权重启要么发生在上面的分支、
     * 要么本来就以管理员启动)。当"开机自启 + 管理员"同时开着时, 把自启从普通快捷
     * 方式升格为 Task Scheduler 最高权限任务 —— 这样下次开机由调度器直接拉起, 不再
     * 弹 UAC; 本会话是管理员, 部署全程静默。
     */
    if (!app->secondary_pet && !app->smoke && app->settings.app.autostart &&
        app->settings.app.run_as_admin && bongo_cat_platform_is_elevated())
        bongo_cat_platform_autostart_enforce_elevated();
    if (bongo_cat_app_locate_assets(app, error) != BONGO_CAT_OK) return false;
    bongo_cat_startup_stage(app, "assets-ready");
    BongoCatError optional = {0};
    app->i18n = bongo_cat_i18n_create(app->locale_root, app->settings.app.language, &optional);
    if (!app->i18n) SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", optional.message);
    if (bongo_cat_window_create(app, error) != BONGO_CAT_OK) return false;
    bongo_cat_startup_stage(app, "window-ready");
    if (bongo_cat_platform_init(&app->platform, app->window, &app->input, error) != BONGO_CAT_OK) return false;
    bongo_cat_window_apply(app);
    /* 桌宠窗口的缩放诊断: 高 DPI 下逻辑与像素尺寸会分叉, 用户回传时先看这一行 */
    bongo_cat_ui_log_scale("宠物窗口", app->window);
    bongo_cat_startup_stage(app, "platform-ready");
    app->live2d = bongo_cat_live2d_create(app->asset_root, error);
    if (!app->live2d) return false;
    /*
     * 手柄子系统的首次初始化要枚举 HID 设备, 实测在 Windows 上 440ms 以上。它过去是"第一次
     * 切到手柄模型"时才做的, 于是那一次切换的收尾会整段卡住 —— 用户看到的是"换模型换到一半
     * 画面冻住"。之前的做法是无条件在启动阶段预热: 启动时窗口还没显示, 这段用户看不到, 但
     * **所有**用户每次启动都要替它付钱。
     *
     * 现在只给"用过手柄模型"的人预热 (session.gamepad_used, 切到过手柄模型就置位): 绝大多数
     * 人只用键鼠/标准模型, 这笔开销对他们纯粹是拖慢启动。从没用过的人真的切到手柄模型时,
     * 那一次切换会付一次初始化 —— 那是一次有进度动画的显式操作, 代价与理解成本对得上; 之后
     * 再启动就自动预热了。失败仍只降级 (手柄不可用时键鼠照常), 详见 gamepad.c 的说明。
     */
    if (app->session.gamepad_used) bongo_cat_gamepads_prewarm(app);
    else SDL_LogInfo(BONGO_CAT_LOG_LIFECYCLE,
        "[input] 没预热手柄子系统 (这个配置从没用过手柄模型), 启动更快");
    optional = (BongoCatError){0}; app->overlay = bongo_cat_overlay_create(&optional);
    if (!app->overlay) SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
        "Overlay disabled: %s", optional.message);
    optional = (BongoCatError){0}; app->audio = bongo_cat_audio_create(&optional);
    if (!app->audio) SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "%s", optional.message);
    else {
        /* 先把保存的音量交给播放器, 第一条音效就不会是满音量。默认 100 时这一步
           与老版本完全等价 (引擎默认也是满音量)。 */
        bongo_cat_audio_set_volume(app->audio,
            (float)bongo_cat_settings_sound_volume(&app->settings) / 100.0f);
        bongo_cat_audio_set_enabled(app->audio, true);
    }
/* 扫描 + 选模型是 model-ready 的全部前提: 走到这里才算"有画面可画"; 这一步失败
   就整个启动失败, 因为它没有可降级的替代路径。 */
    scan_models(app);
    show_startup_placeholder(app);
    if (!load_selected_model(app, error)) return false;
    /*
     * 模型已就绪: 撤掉启动占位图 (盖在叠加层 effect 通道上的封面)。否则那张静态封面会一直
     * 画在模型上面, 表现是"宠物不动了"。这一步与旋转功能无关, 是独立的真实修复。
     */
    bongo_cat_overlay_effect(app->overlay, NULL);
    app->dirty = true;
    bongo_cat_startup_stage(app, "model-ready");
    /* --ci-sound-test: 模型已就绪, 用真实播放路径把音效策略走一遍 (无参数时零开销) */
    bongo_cat_sound_self_test(app);
/* CI 专用: --ci-import= 会走一次真实导入 (顺带验证导入器), 失败立刻按 CI 失败退出;
   --ci-remove-imported 紧接着把它删掉, 用来验证"导入 -> 删除"这条路径。 */
    if (app->smoke_import_path[0]) {
        BongoCatError import_error = {0};
        if (bongo_cat_app_import_model(app, app->smoke_import_path, &import_error) != BONGO_CAT_OK) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", import_error.message);
            bongo_cat_startup_ci_failure(app, &import_error);
        } else if (app->smoke_remove_imported) {
            char imported[BONGO_CAT_PATH_CAP];
            snprintf(imported, sizeof(imported), "%s", app->session.active_model_id);
            if (bongo_cat_app_remove_model(app, imported, &import_error) != BONGO_CAT_OK)
                bongo_cat_startup_ci_failure(app, &import_error);
        }
    }
/* running 之后创建的托盘/设置/更新都是可选件, 任何一个起不来都只降级不失败。
   副进程不创建它们 (它没有独立入口, 全部操作由主进程经控制文件下发)。
   最后一个兜底: 既没有托盘又不可见, 用户就没有任何入口了, 强制显示。 */
    app->running = true;
    optional = (BongoCatError){0}; app->tray = app->secondary_pet ? NULL :
        bongo_cat_tray_create(app, &optional);
    if (!app->secondary_pet && !app->tray && app->settings.app.tray_visible)
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", optional.message);
    app->preferences = app->secondary_pet ? NULL :
        bongo_cat_preferences_create(app);
    if (!app->secondary_pet && !app->preferences)
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
        "Preferences are unavailable because their state could not be allocated");
    app->update = app->secondary_pet ? NULL : bongo_cat_update_create(app);
    if (!app->secondary_pet && !app->update)
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
            "The update checker could not be initialized");
    bongo_cat_update_start_automatic(app->update);
    /*
     * 缺 Cubism Core 的一次性引导: 自动打开设置窗口 + 弹一次告知 + 把用户送到官方下载页。
     * 位置在设置对象建好之后、主循环之前 —— 这一步需要设置窗口才能把"导入入口在哪"讲清楚,
     * 又必须早于用户看到空白的猫(否则他先看到的是"模型不显示"而不是原因)。
     * 已有 Core / 缺的是组件 / 用户勾过"不再提示" / 无人值守运行 都不做任何事, 判据见
     * preferences_live2d_setup.c。
     */
    bongo_cat_preferences_live2d_core_onboarding(app);
    if (!app->secondary_pet && !app->tray && !app->session.window.visible) {
        bongo_cat_window_set_visible(app, true);
    }
    bongo_cat_live2d_audit_run(app);
    if (app->selfcheck_cli) {
        /*
         * --selfcheck: 跑一次自检、把报告写到 <存储根>/logs/、打印路径，然后把这次启动
         * 标记成"已完成"让主循环立刻退出。退出码 = 有没有失败项，方便脚本判断。
         */
        BongoCatSelfCheckReport *report = SDL_malloc(sizeof(*report));
        char path[BONGO_CAT_PATH_CAP] = {0};
        if (!report) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                "[selfcheck] 内存不足, 无法生成报告");
            app->exit_code = 1;
            app->running = false;
        } else {
            bongo_cat_selfcheck_run(app, report);
            if (bongo_cat_selfcheck_default_path(path, sizeof(path))) {
                BongoCatError save_error = {0};
                if (!bongo_cat_selfcheck_save(report, path, &save_error)) {
                    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                        "[selfcheck] 报告保存失败: %s",
                        save_error.message[0] ? save_error.message : "unknown");
                    path[0] = '\0';
                }
            }
            SDL_LogInfo(BONGO_CAT_LOG_LIFECYCLE,
                "[selfcheck] %u 项通过 / %u 项警告 / %u 项失败%s%s",
                report->pass, report->warn, report->fail,
                path[0] ? "；报告: " : "；报告保存失败",
                path[0] ? path : "");
            app->exit_code = report->fail ? 1 : 0;
            app->running = false;
            SDL_free(report);
        }
    }
    if (app->smoke_context_menu) bongo_cat_window_show_context_menu(app);
    /*
     * 测试钩子: BONGO_CAT_TEST_TRAY_RENDERER=1 时真实点一次托盘里的"渲染后端"那一项。
     * 为什么需要它: 真实点击托盘图标没法脚本化, 而这条路径 (写配置 -> 重启确认框 ->
     * 按选择决定是否重启) 必须能端到端验证。刻意**不**放在 --ci-* 里 —— 那些参数会把
     * 运行标记成无人值守, 而无人值守下确认框是被抑制的, 正好测不到弹框那一段。
     */
    if (SDL_getenv("BONGO_CAT_TEST_TRAY_RENDERER"))
        bongo_cat_tray_renderer_action(app->tray);
    /*
     * 测试钩子: BONGO_CAT_TEST_PREFS_WINDOW=1 时启动就打开设置窗口。存在的理由与上面
     * 那个托盘钩子相同, 但方向相反: --ci-preferences 也能打开设置窗口, 可它同时把这次
     * 运行标成无人值守, 于是"点分段控件 -> 确认框 -> 重启"这一段永远测不到。
     * 本钩子只负责把窗口打开 (真实点击仍由外部合成输入完成), 不改任何运行语义。
     */
    if (SDL_getenv("BONGO_CAT_TEST_PREFS_WINDOW"))
        bongo_cat_preferences_show(app->preferences);
    if (app->smoke_shortcuts && !bongo_cat_app_shortcuts_self_test(app)) {
        BongoCatError shortcut_error = {0};
        bongo_cat_error_set(&shortcut_error, BONGO_CAT_ERROR_PLATFORM, "Shortcut action self-test failed");
        bongo_cat_startup_ci_failure(app, &shortcut_error);
    }
    if (app->smoke_menu) {
        bool menu = bongo_cat_window_menu_self_test(app);
        bool geometry = bongo_cat_window_geometry_self_test(app);
        bool display = bongo_cat_window_display_self_test(app);
        bool wheel = bongo_cat_window_wheel_self_test(app);
        bool tray = bongo_cat_tray_self_test(app->tray);
        bool wait = bongo_cat_window_wait_timeout_self_test();
        /* 用 WARN 而不是 SDL_Log: Release 构建的日志过滤器只放行 WARN+ 与自定义
           INFO 分类, 默认 INFO 不会落盘 —— 而这行正是 --ci-menu 唯一的通过证据。 */
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
            "Menu self-test: menu=%d geometry=%d display=%d wheel=%d tray=%d wait=%d",
            menu, geometry, display, wheel, tray, wait);
        if (!menu || !geometry || !display || !wheel || !tray || !wait) {
            BongoCatError menu_error = {0};
            bongo_cat_error_set(&menu_error, BONGO_CAT_ERROR_PLATFORM,
                "Context menu action self-test failed (menu=%d geometry=%d display=%d wheel=%d tray=%d wait=%d)",
                menu, geometry, display, wheel, tray, wait);
            bongo_cat_startup_ci_failure(app, &menu_error);
        }
    }
    if (app->smoke_preferences) bongo_cat_preferences_show(app->preferences);
/* last_frame_ns 必须在进主循环之前设好, 否则第一帧会被判定为"早就该出了"。
   startup_raise_due_ns 是首次置前的时间点: 留 250ms 让第一帧先画出来, 免得把
   还没画过的窗口提到最前面。 */
    app->last_frame_ns = SDL_GetTicksNS();
    app->dirty = true;
    app->startup_raise_due_ns = !app->secondary_pet && !app->smoke &&
        !app->autostart_launch && app->session.window.visible ?
        app->last_frame_ns + 250000000ull : 0;
    if (app->smoke_deadline_ns) app->smoke_deadline_ns += app->last_frame_ns;
    /*
     * --ci-keys= 的注入点: 作为 KEY_DOWN 事件推进输入队列, 主循环第一轮 drain 时
     * 与真实按键走同一条路径 (shortcuts -> apply_input -> overlay)。放在初始化的
     * 最后, 是因为这里模型/输入/渲染都已就绪, 而主循环还没开始 —— 队列里的注入
     * 事件一定赶在第一批真实输入之前被消费, 时序完全确定。
     */
    for (unsigned i = 0; i < app->smoke_keys_count; ++i) {
        BongoCatInputEvent key = {.kind = BONGO_CAT_INPUT_KEY_DOWN};
        snprintf(key.name, sizeof(key.name), "%s", app->smoke_keys[i]);
        bongo_cat_input_push(&app->input, &key);
    }
    if (!app->session.window.visible) bongo_cat_startup_ready(app);
    /* 看门狗在装配完成之后才开始计时: 上面这些步骤 (模型加载/Core 装载) 的耗时不该
       算进"首帧没出来"的 8 秒里。 */
    bongo_cat_first_frame_watchdog_arm(app);
    return true;
}
