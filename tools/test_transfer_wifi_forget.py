#!/usr/bin/env python3
"""运行生产遗忘入口，复用 NVS 故障替身验证失败重试与资源保护。
Exercise the production forget API with existing NVS fault shims and resource guards.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
production = (ROOT / "components/wifi_transfer/wifi_transfer.c").read_text()


def function(name):
    match = re.search(r"(?m)^(?:static )?[^\n;]*\b" + name + r"\([^)]*\)\s*\{", production)
    assert match, name
    opening = production.index("{", match.start())
    depth = 1
    end = opening + 1
    while depth:
        depth += (production[end] == "{") - (production[end] == "}")
        end += 1
    return production[match.start():end]


# 复用真实凭据读写与已有故障替身，只替换平台边界，不复制遗忘实现。
# Reuse real credential I/O and existing fault shims; replace platform boundaries, not forget logic.
harness = (ROOT / "tools/transfer_wifi_host_test.c").read_text()
harness = harness.replace("int main(void)", "static void policy_test(void)")
harness = harness.replace('"../components/', '"' + str(ROOT / "components") + '/')
harness += r'''
enum {WIFI_TRANSFER_MODE_AP, WIFI_TRANSFER_MODE_STA};
enum {WIFI_TRANSFER_STOPPED, WIFI_TRANSFER_STARTING, WIFI_TRANSFER_READY,
      WIFI_TRANSFER_UPLOADING, WIFI_TRANSFER_ERROR};
typedef struct {int mode,state;bool wifi_configured,owns_radio;char wifi_ssid[33];} wifi_transfer_status_t;
typedef unsigned memory_peak_token_t;
typedef struct {int mode;bool network_only;const char *root_dir;void *free_bytes_cb;} wifi_transfer_cfg_t;
static char s_root[160]="/test/books";
static wifi_transfer_status_t s_status;
static bool s_wifi,s_started,s_config_busy;
static bool s_stopping,s_files_disabled,s_upload_active,s_time_active,s_connect_calling;
static bool stop_after_read, files_disabled_after_read, stop_failure;
static unsigned stop_calls;
typedef struct {size_t content_len;} httpd_req_t;
static int64_t esp_timer_get_time(void) {return body_time * 1000;}
static int httpd_req_recv(httpd_req_t *req,char *out,size_t cap) {
    int got=body_receive(req,out,cap);
    if(stop_after_read)s_stopping=true;
    if(files_disabled_after_read)s_files_disabled=true;
    return got;
}
static void wifi_transfer_stop(void) {
    assert(s_stopping && !s_upload_active);++stop_calls;
    s_status.state=stop_failure?WIFI_TRANSFER_ERROR:WIFI_TRANSFER_STOPPED;
}
static bool cancel_time_sync(bool automatic_only){(void)automatic_only;return true;}
static void *s_http,*s_netif;
#define portENTER_CRITICAL(lock) ((void)0)
#define portEXIT_CRITICAL(lock) ((void)0)
#define ESP_LOGI(...) ((void)0)
'''
harness += "\n".join(function(name) for name in (
    "wifi_transfer_get_status", "claim_config", "release_config",
    "publish_credentials", "wifi_transfer_get_saved_networks", "wifi_transfer_select_saved_wifi",
    "wifi_transfer_forget_saved_wifi", "wifi_transfer_forget_wifi",
    "receive_stopped", "receive_now", "receive_body", "recv_small_body",
    "wifi_transfer_begin_stop_if_idle", "wifi_transfer_try_stop_if_idle"))
# 只截取真实启动入口的平台调用前部分，验证失败清理后的准入而不复制条件。
# Exercise the real start prefix before platform calls, without duplicating admission conditions.
harness += function("wifi_transfer_start_admitted").split("    memory_peak_token_t peak = 0;", 1)[0]
harness += "    (void)admitted; release_config(); return ESP_OK; }\n"
harness += r'''
static void start_retry_regression(void) {
    const wifi_transfer_cfg_t cfg={.mode=WIFI_TRANSFER_MODE_STA,.network_only=true,.root_dir=s_root};
    s_wifi=false;s_http=s_netif=NULL;s_config_busy=false;s_stopping=true;
    s_status=(wifi_transfer_status_t){.mode=WIFI_TRANSFER_MODE_STA,.state=WIFI_TRANSFER_ERROR};
    assert(wifi_transfer_start_admitted(&cfg,0)==ESP_OK && !s_config_busy);
    s_status.owns_radio=true;
    assert(wifi_transfer_start_admitted(&cfg,0)==ESP_ERR_INVALID_STATE && !s_config_busy);
    s_status.owns_radio=false;s_stopping=false;s_http=&s_status;
    assert(wifi_transfer_start_admitted(&cfg,0)==ESP_ERR_INVALID_STATE && !s_config_busy);
    s_http=NULL;s_config_busy=true;
    assert(wifi_transfer_start_admitted(&cfg,0)==ESP_ERR_INVALID_STATE && s_config_busy);
    s_config_busy=false;
}
static void reset_small_request(void) {
    body_time=body_reads=body_cancel_at=body_failure=0;body_step=1;
    s_stopping=s_files_disabled=s_upload_active=s_config_busy=s_time_active=s_connect_calling=false;
    stop_after_read=files_disabled_after_read=stop_failure=false;
}
static void small_request_regression(void) {
    char text[257];httpd_req_t req={.content_len=2};
    reset_small_request();
    assert(recv_small_body(&req,text,sizeof(text)) && !strcmp(text,"aa") && body_reads==2);
    req.content_len=256;reset_small_request();
    assert(recv_small_body(&req,text,sizeof(text)) && strlen(text)==256);
    reset_small_request();req.content_len=0;text[0]='x';
    assert(recv_small_body(&req,text,sizeof(text)) && !text[0] && !body_reads);
    reset_small_request();s_stopping=true;
    assert(!recv_small_body(&req,text,sizeof(text)) && !body_reads);
    req.content_len=2;reset_small_request();s_files_disabled=true;
    assert(!recv_small_body(&req,text,sizeof(text)) && !body_reads);
    reset_small_request();stop_after_read=true;
    assert(!recv_small_body(&req,text,sizeof(text)) && body_reads==1 && !s_upload_active);
    reset_small_request();files_disabled_after_read=true;
    assert(!recv_small_body(&req,text,sizeof(text)) && body_reads==1 && !s_upload_active);
    // 每次接收成功仍须受总时限约束；最后一个字节恰好到期也不提交。
    // Successful trickle reads still share a total deadline; reject even the final byte at expiry.
    reset_small_request();req.content_len=256;body_step=4000;
    assert(!recv_small_body(&req,text,sizeof(text)) && body_reads==4 && !s_upload_active);
    reset_small_request();req.content_len=1;body_step=15000;
    assert(!recv_small_body(&req,text,sizeof(text)) && body_reads==1);
    reset_small_request();req.content_len=2;body_failure=-11;
    assert(!recv_small_body(&req,text,sizeof(text)) && body_reads==1 && !s_upload_active);
    reset_small_request();body_failure=3;
    assert(!recv_small_body(&req,text,sizeof(text)) && body_reads==1);
    reset_small_request();req.content_len=sizeof(text);
    assert(!recv_small_body(&req,text,sizeof(text)) && !body_reads);
    req.content_len=SIZE_MAX;
    assert(!recv_small_body(&req,text,sizeof(text)) && !body_reads);
    assert(!recv_small_body(&req,text,0) && !body_reads);
    reset_small_request();req.content_len=2;
    assert(recv_small_body(&req,text,sizeof(text)) && !strcmp(text,"aa"));
    s_upload_active=true;
    assert(!wifi_transfer_begin_stop_if_idle(false) && !s_stopping);
    s_upload_active=false;s_config_busy=true;
    assert(!wifi_transfer_begin_stop_if_idle(false) && !s_stopping);
    s_config_busy=false;s_time_active=true;
    assert(!wifi_transfer_begin_stop_if_idle(false) && !s_stopping);
    s_time_active=false;s_connect_calling=true;
    assert(!wifi_transfer_begin_stop_if_idle(false) && !s_stopping);
    s_connect_calling=false;
    assert(wifi_transfer_begin_stop_if_idle(false) && s_stopping && !stop_calls);
    assert(!recv_small_body(&req,text,sizeof(text)) && body_reads==2);
    stop_failure=true;
    assert(!wifi_transfer_try_stop_if_idle() && stop_calls==1 && !s_upload_active);
    stop_failure=false;
    assert(wifi_transfer_try_stop_if_idle() && stop_calls==2 && !s_upload_active);
    reset_small_request();s_status.mode=WIFI_TRANSFER_MODE_STA;s_time_active=true;
    assert(wifi_transfer_begin_stop_if_idle(true) && s_files_disabled && !s_stopping);
    assert(!recv_small_body(&req,text,sizeof(text)) && !body_reads);
    reset_small_request();
    puts("transfer small body: cancellation, deadline, bounds, stop admission and retry PASS");
}
static void saved_network(int mode, int state) {
    fail_open=fail_write=fail_commit=0;
    s_wifi=s_started=s_config_busy=false;s_http=s_netif=NULL;
    s_status=(wifi_transfer_status_t){.mode=mode,.state=state};
    assert(store_credentials(NULL)==ESP_OK);
    transfer_credentials_t c;
    assert(credentials_from_text("saved", "12345678", &c));
    assert(store_credentials(&c)==ESP_OK);publish_credentials(&c);
    clear_secret(&c,sizeof(c));
}
int main(void) {
    policy_test();
    small_request_regression();
    start_retry_regression();
    // 已清理的失败连接可遗忘；NVS 提交失败保留配置与公开状态，下一次确认可重试。
    // A cleaned-up failed connection can be forgotten; failed commits retain credentials and allow retry.
    saved_network(WIFI_TRANSFER_MODE_STA, WIFI_TRANSFER_ERROR);
    fail_commit=1;
    assert(wifi_transfer_forget_wifi()==ESP_FAIL && present && s_status.wifi_configured);
    assert(!s_config_busy && !handles && !strcmp(s_status.wifi_ssid,"saved"));
    fail_commit=0;
    assert(wifi_transfer_forget_wifi()==ESP_OK && !present && !s_status.wifi_configured);
    assert(!s_config_busy && !handles && !s_status.wifi_ssid[0]);
    transfer_credentials_t check;
    assert(load_credentials(&check)==ESP_OK && !check.version);
    assert(wifi_transfer_forget_wifi()==ESP_OK);
    saved_network(WIFI_TRANSFER_MODE_STA, WIFI_TRANSFER_ERROR);
    fail_open=1;
    assert(wifi_transfer_forget_wifi()==ESP_FAIL && present && s_status.wifi_configured);
    fail_open=0;s_config_busy=true;
    assert(wifi_transfer_forget_wifi()==ESP_ERR_INVALID_STATE && present);
    s_config_busy=false;
    // 任一 STA 资源仍活跃都拒绝；热点遗忘只删保存的 STA，不中断热点。
    // Reject any live STA resource; forgetting saved STA credentials leaves an AP intact.
    for(int resource=0;resource<4;++resource){
        saved_network(WIFI_TRANSFER_MODE_STA, WIFI_TRANSFER_ERROR);
        if(resource==0)s_wifi=true;if(resource==1)s_started=true;
        if(resource==2)s_http=&s_status;if(resource==3)s_netif=&s_status;
        assert(wifi_transfer_forget_wifi()==ESP_ERR_INVALID_STATE && present);
    }
    saved_network(WIFI_TRANSFER_MODE_AP, WIFI_TRANSFER_READY);
    s_wifi=s_started=true;s_http=s_netif=&s_status;
    assert(wifi_transfer_forget_wifi()==ESP_OK && !present && s_wifi && s_started && s_http && s_netif);
    for(int mode=0;mode<2;++mode){
        saved_network(mode, WIFI_TRANSFER_UPLOADING);
        assert(wifi_transfer_forget_wifi()==ESP_ERR_INVALID_STATE && present);
    }
    saved_network(WIFI_TRANSFER_MODE_STA, WIFI_TRANSFER_STOPPED);
    transfer_credentials_t second;
    assert(credentials_from_text("second", "abcdefgh", &second));
    assert(store_credentials(&second)==ESP_OK);publish_credentials(&second);
    wifi_transfer_saved_network_t networks[WIFI_TRANSFER_SAVED_MAX];size_t count=0;
    assert(wifi_transfer_get_saved_networks(networks,&count)==ESP_OK && count==2);
    assert(!strcmp(networks[0].ssid,"second") && networks[0].requires_password);
    fail_commit=1;
    assert(wifi_transfer_select_saved_wifi("saved")==ESP_FAIL && !strcmp(s_status.wifi_ssid,"second"));
    fail_commit=0;
    assert(wifi_transfer_select_saved_wifi("saved")==ESP_OK && !strcmp(s_status.wifi_ssid,"saved"));
    assert(wifi_transfer_forget_saved_wifi("second")==ESP_OK && !strcmp(s_status.wifi_ssid,"saved"));
    assert(wifi_transfer_get_saved_networks(networks,&count)==ESP_OK && count==1);
    assert(wifi_transfer_select_saved_wifi("missing")==ESP_ERR_NOT_FOUND);
    assert(wifi_transfer_forget_saved_wifi("missing")==ESP_ERR_NOT_FOUND && s_status.wifi_configured);
    s_config_busy=true;count=99;memset(networks,0xa5,sizeof(networks));
    assert(wifi_transfer_get_saved_networks(networks,&count)==ESP_ERR_INVALID_STATE && !count && !networks[0].ssid[0]);
    assert(wifi_transfer_select_saved_wifi("saved")==ESP_ERR_INVALID_STATE);
    s_config_busy=false;s_wifi=true;
    assert(wifi_transfer_select_saved_wifi("saved")==ESP_ERR_INVALID_STATE);
    s_wifi=false;
    assert(wifi_transfer_forget_saved_wifi("saved")==ESP_OK && !s_status.wifi_configured && !handles);
    puts("transfer WiFi forget: failed-start recovery, persistence faults, busy/upload and resource guards PASS");
}
'''
with tempfile.TemporaryDirectory(prefix="mogo-wifi-forget-") as directory:
    work = Path(directory)
    source = work / "test.c"
    source.write_text(harness)
    cjson = ROOT / "managed_components/espressif__cjson/cJSON"
    if not (cjson / "cJSON.c").exists():
        import os
        cjson = Path(os.environ["KIIKO_CJSON_DIR"])
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation",
                    "-Wno-deprecated-declarations",
                    "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                    "-I" + str(cjson), str(source), str(cjson / "cJSON.c"), "-lm",
                    "-o", str(work / "test")], check=True)
    subprocess.run([str(work / "test")], check=True)
