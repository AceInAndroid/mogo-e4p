// 模拟失败挂载的盘号清理。/ Stub the failed mount's drive mapping cleanup.
#pragma once
#include "wear_levelling.h"
void ff_diskio_clear_pdrv_wl(wl_handle_t handle);
