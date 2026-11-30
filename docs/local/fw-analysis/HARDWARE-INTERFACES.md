# 硬件接口落地文档（官方固件佐证 × mogo 代码参考）

> 生成时间：2026-11-30 · 硬件：Metalio E-INK4 Plus（ESP32-S31）
> 三个证据源：① 官方固件 2.0.85 字符串（`ota0_strings.txt`，日志佐证）② mogo-e4p 源码（`components/` + `main/`）③ 原厂参考 `~/codespace/Metalio-E-INK4-Plus`（mogo 注释多处声明"编码取自原厂"）。
> 2026-11-30 经用户要求入库。改行为前须先核对 AGENTS.md 冻结红线与 `components/board_support/README.md`。

## 0. 板级总线与 I2C 设备表

mogo 实测引脚（`components/board_support/board_metalio_e4p.c` 宏定义，README 同表）：

| 总线 | 引脚 |
| --- | --- |
| I2C SDA / SCL | GPIO0 / GPIO1（`BOARD_I2C_SDA/SCL`，端口与频率 `CONFIG_BOARD_I2C_PORT/FREQ_HZ`） |
| TCA9555 INT# | GPIO2（浅睡唤醒源，`BOARD_IOE_INT_GPIO`） |
| FT6336U INT | GPIO5（低有效，`BOARD_TP_INT_GPIO`） |
| EPD 数据 D0–D7 | GPIO8–15；控制 XCL16/XLE17/XOE18/XSTL4/SPV35/CKV40/MODE19/BORDER37 |
| TF 卡 | CLK24 / CMD25 / D0–D3=20–23（SDMMC 4-bit，`board_sd.c`） |
| 前光冷 / 暖 | GPIO6 / GPIO7（`board_frontlight_pins()`） |
| 顶部按键（上键） | GPIO61（S31 BOOT 引脚复用，低有效） |
| 4G 模块（NT26，可选） | TX58 / RX59 / MRDY60 / SRDY3（`board_hardware.h`；能力由运行时 AT 探测，不编译期假定） |

I2C 设备普查表（`board_metalio_e4p.c:594`，板级 census 逐台探测）：

| 地址 | 芯片 | 官方固件日志佐证 | mogo 驱动组件 |
| --- | --- | --- | --- |
| 0x20 | TCA9555 | `TCA/PCA9555 ACK at 0x%02X` | `components/fca9555` |
| 0x68 | TPS65185 | `TPS65185 shutdown timeout` / `TPS VCOM write` | `board_metalio_e4p.c` 内 `tps_write/tps_read` |
| 0x38 | FT6336U | `checking FT6336U for panel LT0470GF0430M, target V04` | `components/cst836u` |
| 0x19 | SC7A20H | `SC7A20H online @0x%02X WHO_AM_I=0x%02X` | `components/sc7a20h` |
| 0x55 | BQ27220 | `BQ27220 online @0x%02X, voltage=%u mV` | `components/device_power` |
| 0x6B | CX25601N 充电 | `CX25601N ready @0x%02X, ichg=%lu mA` | `device_power_metalio.c`（原厂 `cx25601n.cc` 编码） |
| 0x51 | PCF8563 RTC | `boot time source: PCF8563` | `device_power_metalio.c`（原厂 `pcf8563.cc`） |

## 1. 逐项接口 · 佐证 · 代码参考 · 使用方法

### 1.1 E0470A14-AF 墨水屏（EPDiy 并口）
- **官方佐证**：`EPDiy init E0470A14-AF 34Pin VCOM=%d mV`、`[upd] waveform_idx=%d type=%u phases=%u temp_range=%d`、`epd_hl_update_area/_screen_full/_screen_from_white`、`standby enter: defer panel commit until Park`
- **mogo 代码**：`components/epdiy`（上游 fork，禁"整理注释"式修改）+ `components/e0470_epaper_waveform/waveforms/*.h`（波形表，禁手改）+ `board_support/board_epd_timing.c` + `board_metalio_e4p.c` 的 `epd_board_reader`（`EpdBoardDefinition`：clock=16/ckv=40/… 引脚表）；呈现出口在 `main/display/` 与 `main/book/reader_present.c`。
- **用法**：`board_init()` 内建 EPD 并取 `board_handle_t.framebuffer/hl`；刷新走 `main/display` 的意图→波形出口契约（`designs/DISPLAY_REFRESH.md`）。EPD 起不来是唯一致命启动失败（其余外设只清 ready 位）。

### 1.2 TPS65185 屏电源 / VCOM
- **官方佐证**：`TPS65185 shutdown timeout`、`Abnormal value: VCOM magnitude must be 1.0`、VCOM 标定上报 JSON（`{"vcom_mv":…,"applied_mv":…,"board_model":…}`）
- **mogo 代码**：`board_metalio_e4p.c`：`board_poweron_once()`（UPSEQ0=0xE4, UPSEQ1=0x55, ENABLE=0x3F，轮询 PG 到 0xFA）/`board_poweroff()`；VCOM 写 `TPS_REG_VCOM1/2`（steps 换算）。标定页 `main/factory/vcom_setup.c` 存 NVS `panel/vcom`；启动读取在 `device_power_metalio.c`。
- **红线**：S31 VCOM 只有出厂标定页可写，产品页只读，未标定拦住开机；旧 SY7636A 路径禁写 VCOM/VLDO/放电/延时/VCOMCTL。

### 1.3 FT6336U 触摸（含 V04 固件升级）
- **官方佐证**：`checking FT6336U for panel LT0470GF0430M, target V04`、`touch_upgrade`（与 mogo 同日志逐字）
- **mogo 代码**：`components/cst836u/cst836u.c`（`cst836u_init/read/get_info/set_mode/reset/wake/int_asserted`）+ `ft6336u_upgrade.cpp/.h`（`ft6336u_upgrade_on_boot()`，固件 bin 在 `components/cst836u/firmware/`，逐字节取自原厂提交 874538eb）。
- **用法**：`board_init()` 内 init；INT=GPIO5 判接触；开机检测到面板 LT0470GF0430M 且版本<V04 时升级。兼容名 `cst836u_*` 不得因旧芯片名删除。

### 1.4 SC7A20H 加速度计（晃动翻页/拿起唤醒）
- **官方佐证**：`SC7A20H online @0x%02X WHO_AM_I=…`、`probe failed`/`ACK` 日志（同 mogo）
- **mogo 代码**：`components/sc7a20h/sc7a20h.c`：`sc7a20h_init/version`（WHO_AM_I）、`read`、`enable_motion`（AOI 运动中断）、`arm_pickup_wake`、`config_light_sleep_wakeup/config_ext1_wakeup`、`power_down/power_up`、`ack_int`；板级封装 `board_init.h`：`board_sensor_wake/sleep`（只在 AXIS 页开 ODR）、`board_accel_to_device`（Xd=-Yc,Yd=-Xc,Zd=-Zc）、`board_accel_map_aoi`。
- **用法**：开机探测后掉电；晃动翻页/自动旋转共用采样；INT 走 TCA9555 共用 GPIO2。零点标定宏 `BOARD_ACCEL_ZERO_*_MG`。

### 1.5 TCA9555/PCA9555 IO 扩展器（+ 震动马达）
- **官方佐证**：`TCA9555 not found; continue (panel power unavailable)`、`Vibration`、`vibration unavailable: IO expander missing`、`vibe_pwm`
- **mogo 代码**：`components/fca9555/fca9555.c`：`fca9555_init/read_all/set_output(port,value)/set_config/set_inversion/clear_int/int_level`；板级入口 `board_hardware.h: board_fca9555()`。马达：`board_metalio_e4p.c: board_has_motor()/board_motor(bool)`（扩展器锁存口）；震动服务 `main/services/haptics.c`（esp_timer 短脉冲，冻结：禁连续震动、睡眠/关机前必停）。
- **用法**：P17 还挂电源键采样（`device_power_metalio.c`）；浅睡唤醒源 INT#→GPIO2；**睡前必须先关马达**（TCA 锁存保持会供电，`board_metalio_e4p.c:735` 注释）。

### 1.6 冷/暖前光 PWM
- **官方佐证**：`init ok mode=pwm cool=%d warm=%d freq=%u`、`frontlight cct=%d brightness=%u`、MCP 指令文案 `Increase/Decrease/Toggle frontlight`
- **mogo 代码**：`components/frontlight/frontlight.c`：`frontlight_init(cool_gpio, warm_gpio)`（6/7）→ `frontlight_apply(on,brightness,cct)` / `frontlight_apply_fade()`（渐亮渐暗，v1.2.3 快捷栏/按键开关）/ `set_on/set_brightness/set_cct` / `suspend/resume`。
- **用法**：`app_main` 启动装配第 2 步初始化；设置页读写偏好；render() 禁调（I2C/PWM 副作用归回调）。

### 1.7 BQ27220 电量计 + CX25601N 充电
- **官方佐证**：`BQ27220 online @0x%02X, voltage=%u mV`、`Bq27220Gauge`、`CX25601N ready @0x%02X, ichg=%lu mA`、`enable charge failed`
- **mogo 代码**：`components/device_power/device_power_metalio.c`（BQ27220@0x55 + CX25601N@0x6B + PCF8563@0x51 + TCA P17 电源键四合一后端）；统一 API `device_power.h`：`device_power_init/refresh/poll`（页面 tick 读电量充电态）、`pmu_battery_percent/charging`、`device_power_set_charge_current()`（充电档位）、`get_batt_calibration`（自动电量校准 beta，`battery_calibration.c`）。
- **用法**：页面 tick 调 `device_power_poll()` 后读 `device_power_get()` 快照；校准数据只留本机不进备份。

### 1.8 PCF8563 RTC
- **官方佐证**：`boot time source: PCF8563`（开机时间源日志）
- **mogo 代码**：`device_power_metalio.c`（读 RTC；注释"参考原厂 sensor/pcf8563.cc"）；API `device_power_read_rtc(&utc)` 只读；后台校时 `main/time/time_service.c`（SNTP 后回写）。
- **用法**：开机 `app_main` 时间装配步读 RTC；日历锁屏超出 2024–2099 显示校时提示。

### 1.9 SDMMC TF 卡
- **官方佐证**：`/sdcard` 路径族、`SdCardManager::QueryCapacityAsync`、`Failed to mount the storage medium`
- **mogo 代码**：`board_support/board_sd.c` + `include/board_sd.h`：`board_sd_start_probe/get_info/refresh_space/remount/format/sync/path_hidden`，`board_sd_info_t` 含 CID 身份（`identity`，供书库按卡隔离、v50 偏好绑 CID）。插拔事件走 `app_desc_t.on_media_lost/on_media_ready`。
- **用法**：4-bit SDMMC（CLK24/CMD25/D0-3）；失卡先停文件消费者不重挂载；机内阅读存储重建走「保存与恢复」。

### 1.10 TinyUSB MSC「U盘模式」
- **官方佐证**：`TinyUSB Driver installed`、`Failed to install MSC driver`、UI「启用后电脑可以将本机识别为U盘」
- **mogo 代码**：`main/services/usb_storage.[ch]`：`usb_storage_start/stop/active/connected`、`usb_storage_phy_init`；与传书 HTTP 互斥（USB 独占 TF 时网页停服）。
- **用法**：设置页/文件管理进入；进度 watch（`book_progress_watch`）防并发写书位。

### 1.11 GC2145 DVP 相机（官方独有，mogo 无）
- **官方佐证**：`PID mismatch: got=0x%04x expected GC2145=0x2145`、`SCCB probe 0x3C (address ACK)`、`init ok %dx%d bus=%d pclk=%dMHz I2C SDA=%d SCL=%d ioexp=%s`、`esp_driver_cam/dvp`、`esp_driver_jpeg/jpeg_encode.c`
- **官方入口**：`Camera`/`DvpCamera` 类、`CameraVision`、`AppCamera`、`SubmitPhoto(ConversationPhoto, Camera, …)`、`camera_diagnostic`；照片上传 `POST /xiaozhi/mcp/vision/upload`；UI「拍照并识别画面」。
- **mogo 侧**：无相机链路。如需支持：S31 `esp_driver_cam` DVP + SCCB（经 IOE？）+ 硬 JPEG 编码（`main/image/` 有硬件 JPEG 适配层可复用）。

### 1.12 I2S 音频 + 经典蓝牙协处理器（官方独有，mogo 无）
- **官方佐证**：`AudioCodec`/`BTAudioCodecDuplex`、`esp_hal_i2s`、`StartOpusCapture`、`VCOM write failed; check the Bluetooth chip`（协处理器走 UART/VCOM 控制）、`BT reset: P14 low, motor pulse %u ms`（复位时序借马达）、`bluetooth_mode in cfg is IDLE`
- **官方入口**：`main/boards/common/audio/audio_codec.cc`、`AudioService::StartOpusCapture`、`BluetoothScanDevices/ConnectDevice/SetCallMode/ResetModule`；语音链路 `WebsocketProtocol/MqttProtocol::OpenAudioChannel` + `wss://mps.yunxinvcloud.com`（网易云信 NRTC）。
- **mogo 侧**：仅 NimBLE（`components/ble_page_turner`，S31 内置 BLE），无音频/经典蓝牙。

### 1.13 NimBLE 页翻页器
- **官方佐证**：`ble_gattc.c`（NimBLE 中心）、UI「Forgetting this device removes its pairing information and button mappings」
- **mogo 代码**：`components/ble_page_turner`（`ble_pt_pop_key/pop_raw` 事件队列，`app_book.c` 消费并登记用户活动）；设置页契约 `guides/BLUETOOTH.md`。

### 1.14 Wi-Fi SoftAP 配网 / 传网
- **官方佐证**：`http://192.168.4.1/`（配网页）、`Found AP … RSSI/Channel/Authmode`、`force_ap ignored (no SoftAP)`
- **mogo 代码**：`components/wifi_transfer`（热点 `mogo-XXXX`+口令 `mogo1234`，20 条内置路由：`/upload /files /books /signature /logs /clock /wifi …`，见 `docs/local/NETWORK-API-INVENTORY.md`）；承载层 `main/services/network_service.c`（8 组已保存网络、扫描分页、租约）。

## 2. 启动装配顺序（`main/app_main.c`，硬件初始化参考序列）

```
app_settings_init()            // NVS 设置先于一切
pico_boot_init()               // 启动保护/深睡恢复检查点
system_log_init()              // 可选日志（抓板级 bring-up）
board_init(&hw)                // EPD(致命门)→SD 探测→SC7A20H(验后掉电)→TPS65185/PMU→FT6336U
前光 frontlight_init(6,7)      // 时间装配(PCF8563→SNTP 后台)→VCOM 读取(NVS panel/vcom)
开机图 → 字体 → 锁屏/恢复门控 → app_loop
```

## 3. 使用约定与红线汇总

1. **板级是唯一硬件入口**：页面/服务不得直接 I2C；`board_*`/`cst836u_*`/`fca9555_*` 为现役兼容接口，删除前核对构建、消费者与宿主工具。
2. **电源轨只读**：产品页禁写 VCOM/VLDO/放电/延时/VCOMCTL（旧 SY7636A 路径全禁）；VCOM 标定仅 `factory/vcom_setup.c`。
3. **睡眠边界**：浅睡前必：马达 off、IMU 停 ODR、前光 suspend、按键快采 `pause_for_sleep`；TCA 锁存会跨睡眠保持。
4. **I2C 并发**：板级总线有锁（电机电源位读改写在锁内，防 stale 快照回写）。
5. **官方 vs mogo 差异**：相机(GC2145)、音频(I2S/Opus)、经典蓝牙协处理器是官方 AI 形态独有；显示/触摸/IMU/电源/RTC/SD 是全同硬件基线（日志逐字同源）。
6. **S31 特例**：flash 80MHz / Octal PSRAM 200MHz；顶部按键在 BOOT 引脚 GPIO61；构建 `--preview`。

## 4. 验证入口

- 板级自检：`main/factory/`（`epd_test` 显示测试、`pmu_selftest` 电源自检、`vcom_setup` 标定）+ `board_i2c_census`（5 台 I2C 设备在线普查）
- 宿主替身：`tools/board_hv_concurrency_host_test.py`（总线并发）、`tools/battery_*_host_test.*`、`tools/ble_turner_host_test.py`
- 实机：触摸/显示/睡眠/供电行为必须真机验收（构建与宿主测试不可替代）。
