/* 开机续读准入与一次性等待策略。/ Boot resume admission and one-shot waiting policy. */
#include "app_boot_resume.h"
#include "app_content_open.h"
#include "board_sd.h"

#include <string.h>
#include <sys/stat.h>

#define BOOT_RESUME_WINDOW_MS 3000

static bool open_reader(const char *path) {
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode) && app_book_request_resume(path);
}

void app_boot_resume_cancel(app_boot_resume_t *resume) {
    resume->pending = false;
}

bool app_boot_resume_prepare(app_boot_resume_t *resume, const char *path) {
    *resume = (app_boot_resume_t){0};
    if (!path || !path[0]) return false;
    size_t length = 0;
    while (length < sizeof(resume->path) && path[length]) ++length;
    if (length == sizeof(resume->path)) return false;
    if (!strncmp(path, "/sdcard/", 8)) {
        board_sd_info_t info = {0};
        esp_err_t err = board_sd_get_info(&info);
        if (err == ESP_ERR_NOT_FINISHED) {
            memcpy(resume->path, path, length + 1);
            resume->pending = true;
            return false;
        }
        if (err != ESP_OK || !info.mounted) return false;
    }
    return open_reader(path);
}

void app_boot_resume_start(app_boot_resume_t *resume, int64_t now_ms) {
    if (resume->pending) resume->deadline_ms = now_ms + BOOT_RESUME_WINDOW_MS;
}

bool app_boot_resume_poll(app_boot_resume_t *resume, int64_t now_ms, bool interrupted) {
    if (!resume->pending) return false;
    if (interrupted || now_ms >= resume->deadline_ms) {
        app_boot_resume_cancel(resume);
        return false;
    }
    board_sd_info_t info = {0};
    esp_err_t err = board_sd_get_info(&info);
    if (err == ESP_ERR_NOT_FINISHED) return false;
    // stat/开书前先消费；失败、重插或重挂都不重试。/ Consume before stat/open; failure, insertion or remount cannot retry.
    app_boot_resume_cancel(resume);
    return err == ESP_OK && info.mounted && open_reader(resume->path);
}
