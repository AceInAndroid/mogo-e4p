/* 中文：MGN1 的固定线格式和字节锚点。/ English: Fixed MGN1 wire format and byte anchors. */
#pragma once
#include <stdint.h>

#define BOOK_ANNOTATION_MAX_COUNT 512u
#define BOOK_ANNOTATION_MAX_QUOTE 256u
#define BOOK_ANNOTATION_MAX_NOTE 1024u
#define BOOK_ANNOTATION_MAX_FILE (56u * 1024u)
#define BOOK_ANNOTATION_HAS_NOTE 1u

typedef enum {
    BOOK_MARK_UNDERLINE_SOLID,
    BOOK_MARK_UNDERLINE_WAVE,
    BOOK_MARK_HIGHLIGHT_GRAY,
    BOOK_MARK_TTS_ACTIVE,
} book_mark_style_t;

/// 固定 28 字节，小端，后接不含 NUL 的摘录与笔记。/ 28 little-endian bytes followed by NUL-free quote and note.
typedef struct {
    uint32_t id;
    uint16_t chapter;
    uint8_t style, flags;
    uint32_t byte_start, byte_end;
    uint32_t created_s, updated_s;
    uint16_t quote_len, note_len;
} book_annotation_hdr_t;

/// 固定 64 字节，CRC 覆盖 CRC 字段清零后的整个文件。/ 64 bytes, with CRC over the entire file after zeroing the CRC field.
typedef struct {
    char magic[4];
    uint32_t version, file_size, crc32, count;
    uint8_t book_path_hash[32];
    uint32_t last_id;
    uint8_t reserved[8];
} book_annotation_file_hdr_t;

_Static_assert(sizeof(book_annotation_hdr_t) == 28, "MGN1 record size");
_Static_assert(sizeof(book_annotation_file_hdr_t) == 64, "MGN1 file header size");
