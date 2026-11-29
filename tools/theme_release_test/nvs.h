#pragma once
// 用内存表示持久水位，模拟提交失败。/ Model a durable floor and failed commits in memory.
#include <stdint.h>
typedef int nvs_handle_t;
typedef int esp_err_t;
enum { ESP_OK, ESP_ERR_NVS_NOT_FOUND, NVS_READWRITE };
int nvs_open(const char*, int, nvs_handle_t*);
int nvs_get_u64(nvs_handle_t, const char*, uint64_t*);
int nvs_set_u64(nvs_handle_t, const char*, uint64_t);
int nvs_commit(nvs_handle_t);
void nvs_close(nvs_handle_t);
