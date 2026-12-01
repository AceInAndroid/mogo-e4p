/* 中文：用 POSIX 线程运行同一份听书工作任务。/ English: Run the same narration workers on POSIX threads. */
#pragma once
#include <pthread.h>
typedef pthread_mutex_t portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER
#define portENTER_CRITICAL(m) pthread_mutex_lock(m)
#define portEXIT_CRITICAL(m) pthread_mutex_unlock(m)
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
