/*
 * Live2D 清单补声明：把"散落的表情/动作文件"登记进 model3.json 的 FileReferences。
 *
 * 为什么需要它: VTube Studio 的模型包把表情放在 EXPs/ 目录、把动作放成散落的
 * *.motion3.json 文件, 而 model3.json 的 FileReferences 里**一个都不声明** ——
 * VTS 自己会扫目录, 但 Cubism SDK 只认清单。于是这类模型导入后:
 *   - 轮盘里的「表情」「动作」两圈是空的（行为目录由清单拍平而来）;
 *   - 设置里没有任何"行为"可以绑快捷键, 按键自然没反应。
 *
 * 做法: 导入到我们自己的适配器副本之后, 如果清单里没有（或为空）Expressions / Motions,
 * 就扫描模型目录里的 *.exp3.json（含 EXPs/ 子目录）与 *.motion3.json, 按文件名/文件内
 * Name 作为标签补进清单。只改我们的副本, 不碰用户原始目录。
 */
#include "model_import_behavior_declare.h"

#include "bongo_cat/json.h"
#include "bongo_cat/path.h"

#include <SDL3/SDL.h>
#include <yyjson.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DECLARE_MAX_DEPTH 3
#define DECLARE_MAX_DIRS 64
#define DECLARE_MAX_FILES 256

typedef struct DeclareScan {
    char root[BONGO_CAT_PATH_CAP];
    char directories[DECLARE_MAX_DIRS][BONGO_CAT_PATH_CAP];
    int depths[DECLARE_MAX_DIRS];
    int count;
    int cursor;
    int current_depth;
    /* 收集到的相对路径（相对 root），用 '/' 分隔 —— 清单里必须是这种写法 */
    char expressions[DECLARE_MAX_FILES][BONGO_CAT_PATH_CAP];
    int expression_count;
    char motions[DECLARE_MAX_FILES][BONGO_CAT_PATH_CAP];
    int motion_count;
} DeclareScan;

static bool ends_with_ci(const char *value, const char *suffix) {
    const size_t length = strlen(value);
    const size_t suffix_length = strlen(suffix);
    if (length < suffix_length) return false;
    return SDL_strcasecmp(value + length - suffix_length, suffix) == 0;
}

/* 把绝对路径转成相对 root 的、用 '/' 分隔的清单路径。 */
static bool relative_slash(const char *root, const char *path, char *output,
    size_t capacity) {
    const size_t root_length = strlen(root);
    if (strncmp(root, path, root_length) != 0) return false;
    const char *rest = path + root_length;
    while (*rest == '/' || *rest == '\\') ++rest;
    if (!*rest || strlen(rest) >= capacity) return false;
    for (size_t i = 0;; ++i) {
        const char c = rest[i];
        output[i] = c == '\\' ? '/' : c;
        if (!c) break;
    }
    return true;
}

static BongoCatPathVisit visit(void *userdata, const char *directory,
    const char *name) {
    DeclareScan *scan = userdata;
    if (!directory || !name || !name[0] || name[0] == '.') return BONGO_CAT_PATH_CONTINUE;
    char path[BONGO_CAT_PATH_CAP];
    if (!bongo_cat_path_join(path, sizeof(path), directory, name))
        return BONGO_CAT_PATH_CONTINUE;
    if (bongo_cat_path_is_dir(path)) {
        if (scan->current_depth + 1 <= DECLARE_MAX_DEPTH &&
            scan->count < DECLARE_MAX_DIRS) {
            const int index = scan->count++;
            snprintf(scan->directories[index], sizeof(scan->directories[index]),
                "%s", path);
            scan->depths[index] = scan->current_depth + 1;
        }
        return BONGO_CAT_PATH_CONTINUE;
    }
    char relative[BONGO_CAT_PATH_CAP];
    if (!relative_slash(scan->root, path, relative, sizeof(relative)))
        return BONGO_CAT_PATH_CONTINUE;
    if (ends_with_ci(name, ".exp3.json")) {
        if (scan->expression_count < DECLARE_MAX_FILES)
            snprintf(scan->expressions[scan->expression_count++],
                sizeof(scan->expressions[0]), "%s", relative);
    } else if (ends_with_ci(name, ".motion3.json")) {
        if (scan->motion_count < DECLARE_MAX_FILES)
            snprintf(scan->motions[scan->motion_count++],
                sizeof(scan->motions[0]), "%s", relative);
    }
    return BONGO_CAT_PATH_CONTINUE;
}

/* 从 ".exp3.json" 文件里读 Name（有的作者不写，就用文件名） */
static void expression_label(const char *absolute, char *label, size_t capacity) {
    const char *name = bongo_cat_path_name(absolute);
    char stem[BONGO_CAT_PATH_CAP];
    snprintf(stem, sizeof(stem), "%s", name ? name : "");
    char *dot = strstr(stem, ".exp3.json");
    if (dot) *dot = '\0';
    snprintf(label, capacity, "%s", stem);
    yyjson_doc *document = bongo_cat_json_read_file(absolute, 0, NULL);
    if (!document) return;
    yyjson_val *value = yyjson_obj_get(yyjson_doc_get_root(document), "Name");
    const char *inner = value && yyjson_is_str(value) ? yyjson_get_str(value) : NULL;
    if (inner && inner[0]) snprintf(label, capacity, "%s", inner);
    yyjson_doc_free(document);
}

bool bongo_cat_import_declare_loose_behaviors(const char *model_directory,
    const char *manifest_name, BongoCatError *error) {
    (void)error;
    if (!model_directory || !manifest_name || !manifest_name[0]) return false;
    char manifest[BONGO_CAT_PATH_CAP];
    if (!bongo_cat_path_join(manifest, sizeof(manifest), model_directory,
            manifest_name) || !bongo_cat_path_is_file(manifest)) return false;

    yyjson_doc *document = bongo_cat_json_read_file(manifest, 0, NULL);
    if (!document) return false;
    yyjson_val *root = yyjson_doc_get_root(document);
    yyjson_val *references = yyjson_obj_get(root, "FileReferences");
    const bool has_expressions = references &&
        yyjson_arr_size(yyjson_obj_get(references, "Expressions")) > 0;
    const bool has_motions = references &&
        yyjson_obj_size(yyjson_obj_get(references, "Motions")) > 0;
    if (has_expressions && has_motions) {
        yyjson_doc_free(document);
        return true;   /* 清单已经声明好了，原样保留 */
    }

    /* 扫描目录里的散落文件 */
    DeclareScan scan;
    memset(&scan, 0, sizeof(scan));
    snprintf(scan.root, sizeof(scan.root), "%s", model_directory);
    snprintf(scan.directories[0], sizeof(scan.directories[0]), "%s",
        model_directory);
    scan.count = 1;
    while (scan.cursor < scan.count) {
        const int index = scan.cursor++;
        scan.current_depth = scan.depths[index];
        bongo_cat_path_enumerate(scan.directories[index], visit, &scan);
    }

    if ((!has_expressions && !scan.expression_count) &&
        (!has_motions && !scan.motion_count)) {
        yyjson_doc_free(document);
        return true;   /* 这模型本来就没有可声明的，保持原样 */
    }

    /* 用可变文档重建：读入 → 就地补字段 → 写回 */
    yyjson_mut_doc *mutable_doc = yyjson_mut_doc_new(NULL);
    if (!mutable_doc) {
        yyjson_doc_free(document);
        return false;
    }
    yyjson_mut_doc_set_root(mutable_doc, yyjson_val_mut_copy(mutable_doc, root));
    yyjson_mut_val *mutable_root = yyjson_mut_doc_get_root(mutable_doc);
    yyjson_mut_val *mutable_refs = yyjson_mut_obj_get(mutable_root, "FileReferences");
    if (!mutable_refs) {
        mutable_refs = yyjson_mut_obj_add_obj(mutable_doc, mutable_root,
            "FileReferences");
    }
    int declared_expressions = 0, declared_motions = 0;

    if (!has_expressions && mutable_refs && scan.expression_count) {
        yyjson_mut_val *array = yyjson_mut_obj_add_arr(mutable_doc, mutable_refs,
            "Expressions");
        for (int i = 0; i < scan.expression_count; ++i) {
            char absolute[BONGO_CAT_PATH_CAP], label[128];
            if (!bongo_cat_path_join(absolute, sizeof(absolute), model_directory,
                    scan.expressions[i])) continue;
            expression_label(absolute, label, sizeof(label));
            yyjson_mut_val *item = yyjson_mut_arr_add_obj(mutable_doc, array);
            yyjson_mut_obj_add_strcpy(mutable_doc, item, "Name", label);
            yyjson_mut_obj_add_strcpy(mutable_doc, item, "File",
                scan.expressions[i]);
            ++declared_expressions;
        }
    }
    if (!has_motions && mutable_refs && scan.motion_count) {
        yyjson_mut_val *groups = yyjson_mut_obj_add_obj(mutable_doc, mutable_refs,
            "Motions");
        for (int i = 0; i < scan.motion_count; ++i) {
            /* 每个散落动作各自成组，组名取文件名 —— 轮盘里就显示成"循环动画 1" */
            const char *name = bongo_cat_path_name(scan.motions[i]);
            char group[128];
            snprintf(group, sizeof(group), "%s", name ? name : "Motion");
            char *dot = strstr(group, ".motion3.json");
            if (dot) *dot = '\0';
            yyjson_mut_val *items = yyjson_mut_obj_get(groups, group);
            if (!items) items = yyjson_mut_obj_add_arr(mutable_doc, groups, group);
            yyjson_mut_val *item = yyjson_mut_arr_add_obj(mutable_doc, items);
            yyjson_mut_obj_add_strcpy(mutable_doc, item, "File", scan.motions[i]);
            ++declared_motions;
        }
    }

    bool written = false;
    if (declared_expressions || declared_motions) {
        yyjson_write_err write_error;
        /* 必须写成 UTF-8 原文, 不能转义成 \uXXXX: Cubism SDK 自带的 JSON 解析器对
           Unicode 转义的支持不完整, 名字被转义后解析出来的字符串是坏的, 加载表达式时
           会直接崩在组件里 (实测 0xC0000005 @ bongo_live2d.dll)。 */
        written = bongo_cat_json_write_file(manifest, mutable_doc,
            YYJSON_WRITE_PRETTY, &write_error);
        if (written)
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "[import] 清单补声明: %s（表情 %d 条, 动作 %d 个）",
                manifest, declared_expressions, declared_motions);
        else
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "[import] 清单补声明写回失败: %s (code=%u)", manifest,
                (unsigned)write_error.code);
    }
    yyjson_mut_doc_free(mutable_doc);
    yyjson_doc_free(document);
    return written || (!declared_expressions && !declared_motions);
}
