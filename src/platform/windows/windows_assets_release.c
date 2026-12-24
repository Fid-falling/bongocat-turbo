/*
 * 内嵌资源里"按需释放"的那几个入口: 渲染组件 (cores/bongo_live2d.dll) 与可选的
 * Cubism Core (cores/windows/x86_64/Live2DCubismCore.dll)。
 *
 * 从 windows_assets.c 拆出来只是为了过 check-lines 的 500 行上限（加了 Core 的
 * 释放之后原文件超了）。这里的逻辑依赖 windows_assets_internal.h 暴露的包读取
 * 辅助函数（bongo_cat_wa_* 前缀）。
 */
#include "windows_assets_internal.h"
#include "bongo_cat/file.h"
#include "bongo_cat/log.h"
#include "bongo_cat/platform.h"
#include "bongo_cat/path.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

#define COMPONENT_LIBRARY "bongo_live2d.dll"

/*
 * 按需把内嵌的渲染组件释放到 <存储根>/cores/(参数 directory 就是那个目录)。
 *
 * 为什么"按需": 组件只有 1 MB, 但它必须落在 <存储根>/cores/ 才会被现有的目录解析看见
 * (见 runtime/cores/renderer_module.c), 而每次启动无条件覆盖既慢又会在组件正被别的实例
 * 加载时失败。所以判定顺序是:
 *   1. 目标文件在、且与内嵌字节逐字节一致 -> 什么都不做(绝大多数启动走这条);
 *   2. 否则先写同目录下的临时文件, 再用 bongo_cat_file_replace 原子改名覆盖
 *      —— 半写的 DLL 比旧 DLL 危险得多(加载它可能直接崩), 所以绝不允许"就地覆盖";
 *   3. 任何一步失败都只报错 + 返回失败, **不**影响启动: 缺组件时 Live2D 走诊断兜底,
 *      这与"用户没导入 Core"是同一种降级, 不能因为它让程序起不来。
 *
 * 目标文件被另一个正在运行的实例加载着时替换会失败(Windows 不允许覆盖已映射的映像),
 * 这也归到第 3 条: 报清楚原因, 然后照常以旧组件或无组件继续。
 */
BongoCatResult bongo_cat_platform_embedded_assets_release_component(
    const char *directory, BongoCatError *error) {
    if (!directory || !directory[0]) return BONGO_CAT_ERROR_ARGUMENT;
    size_t size = 0;
    const unsigned char *data = bongo_cat_wa_embedded_pack(&size);
    if (!data || !size) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Embedded application assets are unavailable");
        return BONGO_CAT_ERROR_IO;
    }
    PackCursor cursor;
    PackEntry entry;
    if (!bongo_cat_wa_pack_begin(data, size, &cursor)) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_FORMAT,
            "Invalid embedded asset pack");
        return BONGO_CAT_ERROR_FORMAT;
    }
    bool found = false;
    char entry_path[BONGO_CAT_PATH_CAP];
    if (!bongo_cat_wa_component_entry_path(entry_path, sizeof(entry_path))) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_ARGUMENT,
            "Cannot compose the embedded renderer component entry name");
        return BONGO_CAT_ERROR_ARGUMENT;
    }
    while (bongo_cat_wa_pack_next(&cursor, &entry)) {
        if (strcmp(entry.name, entry_path) == 0) { found = true; break; }
    }
    /* 诊断构建(没有 Cubism SDK)里包里本来就没有组件条目 —— 这不是错误, 只是没什么可释放。 */
    if (!found) return BONGO_CAT_ERROR_PLATFORM;
    char path[BONGO_CAT_PATH_CAP], temporary[BONGO_CAT_PATH_CAP];
    if (!bongo_cat_path_join(path, sizeof(path), directory, COMPONENT_LIBRARY) ||
        !bongo_cat_path_join(temporary, sizeof(temporary), directory,
            COMPONENT_LIBRARY ".tmp")) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_ARGUMENT,
            "Cannot compose the renderer component path under %s", directory);
        return BONGO_CAT_ERROR_ARGUMENT;
    }
    /* 目标已是最新: 逐字节比对(内嵌字节就在内存里, 流式比一遍即可, 不必先解压)。
       只有压缩条目才需要先解开再比 —— 那时也顺手复用它当写入源。 */
    if (!(entry.flags & 1)) {
        if (bongo_cat_wa_content_matches(path, data + entry.payload_offset, entry.payload_size)) {
            SDL_LogInfo(BONGO_CAT_LOG_LIFECYCLE,
                "[live2d] 内嵌渲染组件已就位(哈希一致, 无需释放): %s", path);
            return BONGO_CAT_OK;
        }
    }
    uint32_t component_size = 0;
    unsigned char *bytes = bongo_cat_wa_component_bytes(data, size, &entry, &component_size, error);
    if (!bytes) return BONGO_CAT_ERROR_FORMAT;
    if ((entry.flags & 1) && bongo_cat_wa_content_matches(path, bytes, component_size)) {
        free(bytes);
        SDL_LogInfo(BONGO_CAT_LOG_LIFECYCLE,
            "[live2d] 内嵌渲染组件已就位(哈希一致, 无需释放): %s", path);
        return BONGO_CAT_OK;
    }
    if (!bongo_cat_path_create_directory(directory)) {
        free(bytes);
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Cannot create the renderer component directory: %s", directory);
        return BONGO_CAT_ERROR_IO;
    }
    bool written = bongo_cat_wa_write_file(temporary, bytes, component_size, error);
    free(bytes);
    if (written) written = bongo_cat_file_replace(temporary, path, true);
    if (!written) {
        bongo_cat_file_remove(temporary);
        if (error && !error->message[0]) bongo_cat_error_set(error,
            BONGO_CAT_ERROR_IO,
            "Cannot replace the renderer component at %s", path);
        return BONGO_CAT_ERROR_IO;
    }
    SDL_LogInfo(BONGO_CAT_LOG_LIFECYCLE,
        "[live2d] 已释放内嵌渲染组件到 %s (%u 字节)", path,
        (unsigned)component_size);
    return BONGO_CAT_OK;
}

/*
 * 把内嵌在 exe 里的 Cubism Core 释放到 directory（即 <存储根>/cores/<平台>/<架构>/）。
 *
 * 只有用 -DBONGO_CAT_EMBED_CUBISM_CORE 编出的"带 Core"包，资源包里才带这个条目
 * （cores/windows/x86_64/Live2DCubismCore.dll）。Core 是 Live2D 的专有二进制，正常
 * 发布包不含它、要用户自己导入；带 Core 包让用户拿到单个 exe 就能直接用。
 * 语义与 release_component 一致：内容一致就不写；否则临时文件 + 原子替换；
 * 失败只降级（Core 缺失时 Live2D 走诊断兜底），绝不让启动失败。
 */
BongoCatResult bongo_cat_platform_embedded_assets_release_core(
    const char *directory, BongoCatError *error) {
    if (!directory || !directory[0]) return BONGO_CAT_ERROR_ARGUMENT;
    size_t size = 0;
    const unsigned char *data = bongo_cat_wa_embedded_pack(&size);
    if (!data || !size) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Embedded application assets are unavailable");
        return BONGO_CAT_ERROR_IO;
    }
    PackCursor cursor;
    PackEntry entry;
    if (!bongo_cat_wa_pack_begin(data, size, &cursor)) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_FORMAT,
            "Invalid embedded asset pack");
        return BONGO_CAT_ERROR_FORMAT;
    }
    char entry_path[BONGO_CAT_PATH_CAP];
    snprintf(entry_path, sizeof(entry_path), "%s/windows/x86_64/%s",
        COMPONENT_DIRECTORY, COMPONENT_LIBRARY_CORE);
    bool found = false;
    while (bongo_cat_wa_pack_next(&cursor, &entry)) {
        if (strcmp(entry.name, entry_path) == 0) { found = true; break; }
    }
    /* 普通包（没开 EMBED_CUBISM_CORE）里本来就没有核心条目：不是错误，没什么可释放。 */
    if (!found) return BONGO_CAT_ERROR_PLATFORM;
    char path[BONGO_CAT_PATH_CAP], temporary[BONGO_CAT_PATH_CAP];
    if (!bongo_cat_path_join(path, sizeof(path), directory,
            COMPONENT_LIBRARY_CORE) ||
        !bongo_cat_path_join(temporary, sizeof(temporary), directory,
            COMPONENT_LIBRARY_CORE ".tmp")) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_ARGUMENT,
            "Cannot compose the embedded Cubism Core path under %s", directory);
        return BONGO_CAT_ERROR_ARGUMENT;
    }
    if (!(entry.flags & 1)) {
        if (bongo_cat_wa_content_matches(path, data + entry.payload_offset,
                entry.payload_size)) {
            SDL_LogInfo(BONGO_CAT_LOG_LIFECYCLE,
                "[live2d] 内嵌 Cubism Core 已就位(哈希一致, 无需释放): %s", path);
            return BONGO_CAT_OK;
        }
    }
    uint32_t core_size = 0;
    unsigned char *bytes = bongo_cat_wa_component_bytes(data, size, &entry, &core_size,
        error);
    if (!bytes) return BONGO_CAT_ERROR_FORMAT;
    if ((entry.flags & 1) && bongo_cat_wa_content_matches(path, bytes, core_size)) {
        free(bytes);
        SDL_LogInfo(BONGO_CAT_LOG_LIFECYCLE,
            "[live2d] 内嵌 Cubism Core 已就位(哈希一致, 无需释放): %s", path);
        return BONGO_CAT_OK;
    }
    if (!bongo_cat_path_create_directory(directory)) {
        free(bytes);
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Cannot create the Cubism Core directory: %s", directory);
        return BONGO_CAT_ERROR_IO;
    }
    bool written = bongo_cat_wa_write_file(temporary, bytes, core_size, error);
    free(bytes);
    if (written) written = bongo_cat_file_replace(temporary, path, true);
    if (!written) {
        bongo_cat_file_remove(temporary);
        if (error && !error->message[0]) bongo_cat_error_set(error,
            BONGO_CAT_ERROR_IO, "Cannot replace the Cubism Core at %s", path);
        return BONGO_CAT_ERROR_IO;
    }
    SDL_LogInfo(BONGO_CAT_LOG_LIFECYCLE,
        "[live2d] 已释放内嵌 Cubism Core 到 %s (%u 字节)", path,
        (unsigned)core_size);
    return BONGO_CAT_OK;
}

