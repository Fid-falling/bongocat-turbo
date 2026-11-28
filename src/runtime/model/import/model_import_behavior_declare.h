#ifndef BONGO_CAT_MODEL_IMPORT_BEHAVIOR_DECLARE_H
#define BONGO_CAT_MODEL_IMPORT_BEHAVIOR_DECLARE_H

#include "bongo_cat/common.h"

#include <stdbool.h>

/*
 * 把散落的表情/动作文件补声明进 Live2D 清单（见 .c 里的说明）。
 *
 * model_directory: 我们自己的模型副本目录（不要指向用户的原始目录）
 * manifest_name:   清单文件名（相对 model_directory）
 * 返回 true 表示"清单可用"（包括无需改动的情形）。
 */
bool bongo_cat_import_declare_loose_behaviors(const char *model_directory,
    const char *manifest_name, BongoCatError *error);

#endif
