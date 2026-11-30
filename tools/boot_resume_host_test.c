/*
 * 复用硬件替身，执行真实启动选择、续读助手与主循环。
 * Reuse hardware shims while executing the real boot selection, helper and loop.
 */
#include <sys/stat.h>
#define main baseline_loop_main
#define board_sd_get_info baseline_sd_get_info
#define app_book_request_resume baseline_request_resume
#define ble_pt_input_serial baseline_ble_input_serial
#include "app_loop_host_test.c"
#undef ble_pt_input_serial
#undef app_book_request_resume
#undef board_sd_get_info
#undef main

#include "app_setup.h"
#include "book_store.h"

static int ready_step, failed_step, unavailable_step, ble_step, open_calls, stat_calls, sd_calls;
static int reading_fonts, system_fonts, root_mounts, pin_gates, take_calls;
static bool open_ok, file_ok, file_regular, interrupted_boot, recovery_boot, pin_enabled;
static bool flash_ready, saved_resume;
static pico_resume_t checkpoint;
static int setup_state;
static app_desc_t setup_page, recovery_page;
static app_loop_config_t *active_config;
#define app_boot_recovery recovery_page

bool app_font_activate_system(void) { ++system_fonts; return true; }
bool app_font_activate_reading(void) { ++reading_fonts; return true; }
bool app_font_retry_active(void) { return false; }

esp_err_t board_sd_get_info(board_sd_info_t *info) {
    ++sd_calls;
    *info = (board_sd_info_t){.present = true};
    if (failed_step >= 0 && step >= failed_step && step < ready_step) return ESP_ERR_INVALID_STATE;
    if (unavailable_step >= 0 && step >= unavailable_step && step < ready_step) return ESP_OK;
    if (step < ready_step) return ESP_ERR_NOT_FINISHED;
    info->mounted = true;
    return ESP_OK;
}
uint32_t ble_pt_input_serial(void) { return ble_step >= 0 && step >= ble_step ? 1 : 0; }
static int boot_resume_stat(const char *path, struct stat *st) {
    assert(path && path[0]);
    ++stat_calls;
    st->st_mode = file_regular ? S_IFREG : S_IFDIR;
    return file_ok ? 0 : -1;
}
bool app_book_request_resume(const char *path) {
    assert(!strcmp(path, "/sdcard/books/resume.epub") || !strcmp(path, "/flash/books/resume.epub"));
    ++open_calls;
    return open_ok;
}
#define stat(path, st) boot_resume_stat(path, st)
#include "../main/app/app_boot_resume.c"
#undef stat

bool book_store_flash_ready(void) { return flash_ready; }
esp_err_t book_store_roots(book_store_root_t out[BOOK_STORE_ROOT_MAX], int *n) {
    (void)out; *n = 0; ++root_mounts; flash_ready = true; return ESP_OK;
}
bool pico_boot_take_resume(pico_resume_t *resume) {
    // 启动先验证密码，再消费恢复入口。/ Boot must authenticate before consuming the saved target.
    assert(pin_gates == 1);
    ++take_calls;
    *resume = checkpoint;
    bool result = saved_resume; saved_resume = false;
    return result;
}
bool pico_boot_interrupted_book(char *path, size_t capacity) {
    (void)path; (void)capacity; return interrupted_boot;
}
bool pico_boot_recovery(void) { return recovery_boot; }
static bool lock_pin_enabled(void) { return pin_enabled; }
setup_step_t app_setup_step(void) { return (setup_step_t)setup_state; }
const app_desc_t *app_setup_start(app_setup_mode_t mode) { assert(mode == APP_SETUP_RESUME); return &setup_page; }
static void app_lock_boot_gate(void) { ++pin_gates; }

typedef struct { const app_desc_t *first; app_boot_resume_t pending; } boot_result_t;
static boot_result_t select_boot(bool resuming) {
#include "boot_selection.inc"
    return (boot_result_t){first, pending_resume};
}

static void reset_boot(void) {
    reset();
    ready_step = 2; failed_step = unavailable_step = ble_step = -1;
    open_calls = stat_calls = sd_calls = reading_fonts = system_fonts = root_mounts = pin_gates = take_calls = 0;
    open_ok = file_ok = file_regular = saved_resume = true;
    interrupted_boot = recovery_boot = pin_enabled = flash_ready = false;
    setup_state = SETUP_DONE;
    checkpoint = (pico_resume_t){.reader = true};
    strcpy(checkpoint.path, "/sdcard/books/resume.epub");
    setup_page = (app_desc_t){.title = "setup", .render = render};
    recovery_page = (app_desc_t){.title = "recovery", .render = render};
}
static void reader_enter(app_ctx_t *ctx) {
    if (open_calls) {
        assert(open_calls == 1);
        // 原导航先激活系统字体，再进入阅读页。/ Existing navigation activates system font before reader entry.
        assert(system_fonts > 0);
        app_font_activate_reading();
    }
    enter(ctx);
}
static void run_pending(app_boot_resume_t pending, const app_desc_t *first_page) {
    app_loop_config_t cfg = {.first_app = first_page, .pending_resume = pending};
    // 污染调用者原存储，配置和主循环必须各自持有值。/ Poison original storage; config and loop must own their values.
    memset(&pending, 0xa5, sizeof(pending));
    second.on_enter = reader_enter;
    active_config = &cfg;
    if (!setjmp(done)) app_loop_run(&cfg);
    active_config = NULL;
}
static app_boot_resume_t defer(void) {
    app_boot_resume_t pending;
    char path[PICO_BOOT_PATH_MAX] = "/sdcard/books/resume.epub";
    assert(!app_boot_resume_prepare(&pending, path) && pending.pending);
    memset(path, 'x', sizeof(path));
    assert(!strcmp(pending.path, "/sdcard/books/resume.epub"));
    return pending;
}
static void quiet_frames(unsigned count) { for (unsigned i = 0; i < count; ++i) add(0,0,0,0); }

static void boot_selection_cases(void) {
    reset_boot(); ready_step = 0;
    boot_result_t result = select_boot(true);
    assert(result.first == app_at(1) && !result.pending.pending && open_calls == 1 && reading_fonts == 1);
    assert(take_calls == 1 && step == 0);
    reset_boot(); ready_step = 100;
    strcpy(checkpoint.path, "/flash/books/resume.epub");
    result = select_boot(true);
    assert(result.first == app_at(1) && !result.pending.pending && open_calls == 1 && root_mounts == 1 && sd_calls == 0);
    reset_boot(); result = select_boot(true);
    assert(result.first == app_home_page() && result.pending.pending && !open_calls && !stat_calls && step == 0);
    assert(system_fonts == 1 && !reading_fonts);
    reset_boot(); pin_enabled = true; result = select_boot(true);
    assert(pin_gates == 1 && result.pending.pending && !reading_fonts);
    reset_boot(); interrupted_boot = recovery_boot = true; result = select_boot(true);
    assert(result.first == &recovery_page && !result.pending.pending && !open_calls);
    reset_boot(); setup_state = 0; result = select_boot(true);
    assert(result.first == &setup_page && !result.pending.pending);
    reset_boot(); recovery_boot = true; setup_state = 0; result = select_boot(true);
    assert(result.first == app_home_page() && !result.pending.pending);
    reset_boot(); checkpoint.reader = false; checkpoint.tab = 1; result = select_boot(true);
    assert(result.first == app_at(1) && !result.pending.pending && !open_calls);
    reset_boot(); ready_step = 0; file_ok = false; result = select_boot(true);
    assert(result.first == app_home_page() && !result.pending.pending && !open_calls);
    reset_boot(); failed_step = 0; result = select_boot(true);
    assert(result.first == app_home_page() && !result.pending.pending && !stat_calls);
    reset_boot(); saved_resume = false; result = select_boot(false);
    assert(result.first == app_home_page() && !result.pending.pending && !open_calls);
    puts("PASS: production boot selection: direct SD/internal, pending Home, PIN-before-consume, recovery/setup/tab precedence");
}
static void policy_cases(void) {
    reset_boot(); app_boot_resume_t pending = defer(); app_boot_resume_start(&pending, 5000);
    assert(!app_boot_resume_poll(&pending, 7999, false) && pending.pending);
    step = ready_step;
    assert(!app_boot_resume_poll(&pending, 8000, false) && !pending.pending && !open_calls);
    assert(!app_boot_resume_poll(&pending, 8001, false));
    reset_boot(); pending = defer(); app_boot_resume_start(&pending, 5000); step = ready_step;
    assert(app_boot_resume_poll(&pending, 7999, false) && open_calls == 1 && !pending.pending);
    assert(!app_boot_resume_poll(&pending, 7999, false) && open_calls == 1);
    reset_boot(); pending = defer(); app_boot_resume_start(&pending, 0); step = ready_step;
    assert(!app_boot_resume_poll(&pending, 1, true) && !pending.pending && !open_calls);
    assert(!app_boot_resume_poll(&pending, 2, false));
    for (int failure = 0; failure < 5; ++failure) {
        reset_boot(); pending = defer(); app_boot_resume_start(&pending, 0);
        if (failure == 0) failed_step = 0;
        else if (failure == 4) unavailable_step = 0;
        else { step = ready_step; if (failure == 1) file_ok = false; if (failure == 2) file_regular = false; if (failure == 3) open_ok = false; }
        assert(!app_boot_resume_poll(&pending, 10, false) && !pending.pending);
        step = ready_step; file_ok = file_regular = open_ok = true; int attempts = open_calls;
        assert(!app_boot_resume_poll(&pending, 11, false) && open_calls == attempts);
    }
    puts("PASS: production policy: copied path, exact 3-second boundary, one-shot open, timeout/input/media/stat/type/admission failure never retries");
}
static app_redraw_t cancel_navigation_tick(app_ctx_t *ctx) {
    // 返回首页也算导航。/ Returning Home still counts as navigation.
    if (step == ready_step) ctx->request_return = true;
    return APP_REDRAW_NONE;
}
static app_redraw_t erase_config_tick(app_ctx_t *ctx) {
    (void)ctx;
    memset(&active_config->pending_resume, 0xa5, sizeof(active_config->pending_resume));
    return APP_REDRAW_NONE;
}
static void loop_cases(void) {
    reset_boot(); app_boot_resume_t pending = defer(); quiet_frames(8);
    run_pending(pending, app_home_page());
    assert(open_calls == 1 && enters == 2 && reading_fonts == 1 && wake_clean_requests == 1);
    reset_boot(); pending = defer(); time_offset = 10000000; quiet_frames(8);
    run_pending(pending, app_home_page()); assert(open_calls == 1);
    reset_boot(); pending = defer(); first.on_tick = erase_config_tick; quiet_frames(8);
    run_pending(pending, app_home_page()); assert(open_calls == 1);
    reset_boot(); pending = defer(); ready_step = 15; time_step = 250000; quiet_frames(20);
    run_pending(pending, app_home_page()); assert(!open_calls && enters == 1);
    // 同轮按下与挂载就绪，首页接收按下而不自动开书。/ A live press on the readiness turn wins over resume.
    reset_boot(); pending = defer(); quiet_frames(2); add(100,400,1,0); quiet_frames(5);
    run_pending(pending, app_home_page()); assert(!open_calls && touch_calls == 1);
    // 抬手后取消仍有效，迟到挂载不能复活。/ Earlier input stays cancelled after release and later mounting.
    reset_boot(); pending = defer(); add(100,400,1,0); quiet_frames(7);
    run_pending(pending, app_home_page()); assert(!open_calls);
    // 缓存帧同轮按下抬起，末帧无接触仍须取消。/ Buffered press/release cancels even when the final frame is up.
    reset_boot(); pending = defer(); ready_step = 0; first.on_gesture = gesture;
    touch_sampler_test_enable(true); touch_sampler_test_push(0,100,400,1); touch_sampler_test_push(5,0,0,0);
    quiet_frames(8); run_pending(pending, app_home_page()); touch_sampler_test_enable(false);
    assert(!open_calls && events[UI_GESTURE_PRESS] == 1);
    reset_boot(); pending = defer(); first.on_tick = cancel_navigation_tick; quiet_frames(8);
    run_pending(pending, app_home_page()); assert(!open_calls);
    reset_boot(); pending = defer(); first.on_tick = nav_return_tick; second.on_tick = nav_return_tick; quiet_frames(8);
    run_pending(pending, app_home_page()); assert(!open_calls && enters == 3);
    // 同轮上键输入优先于续读。/ Discrete up-key activity on the readiness turn beats resume.
    reset_boot(); pending = defer(); up_key_action = APP_READER_KEY_REFRESH; time_step = 100000; up_key_steps[ready_step] = true; quiet_frames(8);
    run_pending(pending, app_home_page()); assert(!open_calls);
    reset_boot(); pending = defer(); ble_step = ready_step; quiet_frames(8);
    run_pending(pending, app_home_page()); assert(!open_calls);
    reset_boot(); pending = defer(); power_trigger_step = 2; ready_step = 5; time_step = 100000; quiet_frames(8);
    run_pending(pending, app_home_page()); assert(open_calls == 1 && !power_open_draws);
    reset_boot(); pending = defer(); power_trigger_step = 9; ready_step = 10; time_step = 250000; quiet_frames(16);
    run_pending(pending, app_home_page()); assert(!open_calls && power_open_draws == 1);
    reset_boot(); pending = defer(); shake_activity = true; quiet_frames(8);
    run_pending(pending, app_home_page()); assert(!open_calls);
    reset_boot(); pending = defer(); failed_step = 1; ready_step = 4; quiet_frames(8);
    run_pending(pending, app_home_page()); assert(!open_calls);
    reset_boot(); pending = defer(); quiet_frames(8);
    run_pending(pending, &setup_page); assert(!open_calls);
    puts("PASS: real loop: delayed mount opens once through navigation/full refresh/font entry; timeout, live/replayed/up/BLE/power/activity/navigation/media/setup cancel permanently; ignored wake key retains resume");
}
int main(void) {
    boot_selection_cases(); policy_cases(); loop_cases();
    puts("boot_resume: all production-path scenarios passed (ASan/UBSan)");
    return 0;
}
