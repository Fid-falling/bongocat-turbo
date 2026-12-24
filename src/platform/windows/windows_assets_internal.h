#ifndef BONGO_CAT_WINDOWS_ASSETS_INTERNAL_H
#define BONGO_CAT_WINDOWS_ASSETS_INTERNAL_H

#include "bongo_cat/common.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * 内嵌资源包的读取侧 (src/platform/windows/windows_assets.c) 与"按需释放"那几个
 * 入口 (windows_assets_release.c) 之间的共享声明。
 * 拆文件是因为 check-lines 的 500 行策略上限: 加了 Cubism Core 的释放之后
 * windows_assets.c 超了。
 */

#define COMPONENT_DIRECTORY "cores"
#define COMPONENT_LIBRARY_CORE "Live2DCubismCore.dll"

/* 条目游标: 条目表是变长的 (每项 16 字节头 + 变长路径), 只能顺序走。 */
typedef struct PackCursor {
    const unsigned char *data;
    size_t size;
    size_t offset;
} PackCursor;

typedef struct PackEntry {
    char name[BONGO_CAT_PATH_CAP];
    uint16_t flags;
    uint32_t payload_size;
    size_t payload_offset;
} PackEntry;

uint16_t bongo_cat_wa_read16(const unsigned char *data);
uint32_t bongo_cat_wa_read32(const unsigned char *data);
uint64_t bongo_cat_wa_read64(const unsigned char *data);
bool bongo_cat_wa_pack_begin(const unsigned char *data, size_t size,
    PackCursor *cursor);
bool bongo_cat_wa_pack_next(PackCursor *cursor, PackEntry *entry);
const unsigned char *bongo_cat_wa_embedded_pack(size_t *size);
unsigned char *bongo_cat_wa_component_bytes(const unsigned char *data,
    size_t size, const PackEntry *entry, uint32_t *output_size,
    BongoCatError *error);
bool bongo_cat_wa_write_file(const char *path, const unsigned char *data,
    size_t size, BongoCatError *error);
bool bongo_cat_wa_content_matches(const char *path,
    const unsigned char *expected, size_t size);
bool bongo_cat_wa_component_entry_path(char *output, size_t capacity);

#endif
