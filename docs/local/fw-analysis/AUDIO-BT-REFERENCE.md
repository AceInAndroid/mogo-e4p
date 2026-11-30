# 音频与蓝牙 深度参考（官方固件逆向 × mogo 集成落地）

> 生成时间：2026-11-30 · 目标：为在 mogo-e4p / 同硬件上开发音频+蓝牙功能提供落地参考
> 证据：官方固件 2.0.85 字符串与 demangle 符号（`ota0_strings.txt`）、mogo 源码与 sdkconfig、ESP-IDF v6.1 组件。静态逆向，未运行官方固件。
> **需要原理图确认的未知项统一列在 §5，动手前先补齐。**

## 1. 官方固件音频/蓝牙总体架构（逆向结论）

```
                    ┌─────────────────────────── ESP32-S31 ───────────────────────────┐
                    │  App: ConversationController / WorkBuddyVoiceStream / MCP Server │
                    │       │ Opus 流 (ASR/TTS)                        │ 云信文本 wss   │
                    │  网络: WebsocketProtocol / MqttProtocol   wss://mps.yunxinvcloud │
                    │  编解码: OpusEncoderWrapper / OpusDecoderWrapper / OpusResampler │
                    │       │ PCM(int16 vector)                                        │
                    │  AudioCodec 抽象基类 (virtual Start())                            │
                    │       ├── 本机 I2S 全双工 (i2s_std, DMA, rx+tx)                   │
                    │       └── BTAudioCodec / BTAudioCodecDuplex ──┐                  │
                    │  BLE: NimBLE (内置控制器) HID 外设+主机        │ UART(VCOM 寄存器) │
                    │       "ble hci uart init error!" ← HCI UART 传输 │                │
                    └────────────────────────────────────────────── │ ────────────────┘
                                                                    ▼
                            外置经典蓝牙协处理器（芯片型号未从固件确证）
                            A2DP 音箱/耳机 · HFP 通话(SCO) · 麦克风 · 复位=P14(TCA9555)
```

**两条蓝牙路径并存**（这是官方形态的核心设计）：
- **S31 内置 BLE（NimBLE）**：① 设备作为 **BLE HID 外设**连电脑——"蓝牙键盘与语音"、"向连接设备发送按键和语音"、"先在电脑配对 HID"、`bluetooth_hid_test`（"Pair HID on your PC, then test in a blank text field. Click buttons send one keystroke"），这是 WorkBuddy PC 端接入通道；② 作为主机管理外设（"蓝牙设备管理"、"忘记后将清除该设备的配对信息和按键设置"——页翻页器，与 mogo 同型）。
- **外置经典蓝牙协处理器**：承担全部音频外设（A2DP 播"连接蓝牙音箱或耳机播放声音"、HFP 通话"通话模式 (SCO 已建立)"、麦克风"请在电脑配对并选择蓝牙麦克风"）。S31 通过 **UART 寄存器接口（官方称 VCOM，非屏 VCOM）** 控制：`VCOM saved / read successfully / write failed; check the Bluetooth chip`；命令层 `Bluetooth_send_mode_command(BtMode)`、`BluetoothSetCallMode(bool)`、`BluetoothScanDevices/ConnectDevice`、`BluetoothResetModule`。复位时序：**`BT reset: P14 low, motor pulse %u ms, power wait %lu ms`**（P14=TCA9555 扩展口拉低复位，借马达脉动做计时参考）。

## 2. 音频链路证据明细

| 环节 | 固件证据 | 说明/推断 |
| --- | --- | --- |
| I2S 数字音频 | `i2s_std`/`i2s_driver`/`i2s_common`、`the %s channel on I2S%d is switched from master to slave for full-duplex mode`、`i2s_channel_read/write`、`mclk_multiple…24-bit` | 标准 IDF `i2s_std` 全双工（rx+tx 同控制器）；具体引脚/采样率**未在字符串中出现** |
| 抽象层 | `AudioCodec` 基类（`virtual void AudioCodec::Start()`）、`BTAudioCodec`、`BTAudioCodecDuplex` | 工厂按输出目标选 codec：本机喇叭 vs 蓝牙 |
| Opus | `OpusEncoderWrapper`/`OpusDecoderWrapper`/`OpusResampler`、`Resampler configured with input sample rate %d and output sample rate %d`、`Audio data size is not equal to frame size` | 上下行 Opus；有重采样器（xiaozhi 惯例：采集 16k → 编码/网络 24k，**推断**，代码里是变量） |
| 采集服务 | `AudioService::Initialize(AudioCodec*)`、`AudioService::StartOpusCapture(cb, out_string)`（回调出 `vector<int16_t>` PCM 帧）、`AppAudioRecorder/AppAudioPlayer`（app 级录放，`AppRecordAcquire`——"麦克风正被其他功能使用"互斥） | 单麦克风所有权互斥 |
| 会话协议 | `WebsocketProtocol::OpenAudioChannel`、`MqttProtocol::OpenAudioChannel`（小智双协议）、`/api/workbuddy/device/asr/stream?format=opus`（HTTP 流式 ASR）、`listen/StartListeningOnTask`、`AudioStreamPacket` | 语音半双工会话 + 流式识别双通道 |
| TTS | `ConversationController::SetLocalTtsEnabled`、`yx_tts/xz_tts`、`/xiaozhi/api/device/settings/tts`、`TTS on/off`、`skip tts settings: cloud endpoints blank` | 云端 TTS（云造/小智两套端点）+ 可开本地 TTS |
| 云信音频 | `wss://mps.yunxinvcloud.com/` + `http://nrtc.netease.im/v1/ota?appkey=8924…` | 网易云信 NRTC 实时通道（音频/文本兜底） |
| 中文 UI 全集 | 使用本机麦克风和扬声器 / 蓝牙接收 / 蓝牙发送 / 通话模式 / 复位蓝牙 / 蓝牙正在重启 / 蓝牙电源已复位 / 正在启用蓝牙 / 等待蓝牙模块响应 / 蓝牙名称 / 是否将蓝牙名称修改为 / 麦克风正被其他功能使用 | 完整用户可见状态机 |

## 3. 蓝牙证据明细

| 项 | 固件证据 | 说明 |
| --- | --- | --- |
| BLE 栈 | `ble_hs.c/ble_gattc.c/ble_gap.c/ble_store_config*`（NimBLE），`btdm_external_init failed`（Bluedroid/BTDM 经典栈在协处理器侧固件里出现，S31 侧经 HCI UART） | 官方 S31 侧以 NimBLE 为主，`ble hci uart init error!` 表明存在 HCI-over-UART 传输 |
| HID 外设（连电脑） | `bluetooth_hid_test`、HID shortcut test 文案、`Pair HID on your PC…Click buttons send one keystroke; hold Alt to test a held key`、`HID disconnected; pair and connect on PC` | 设备=BLE HID 键盘+语音麦克风外设（WorkBuddy PC 场景） |
| HID 主机（连设备） | 配对信息+按键设置管理（页翻页器） | 与 mogo 同型功能 |
| 协处理器控制 | `BtMode`（含 IDLE，`bluetooth_mode in cfg is IDLE` 持久化在配置）、`Bluetooth_reset_bt_clicked` UI「点击复位蓝牙芯片」、`蓝牙电源已复位` | 模式切换：IDLE/键盘/通话…（枚举值未导出，**开放问题**） |
| 复位电路 | `BT reset: P14 low, motor pulse %u ms, power wait %lu ms` | TCA9555 P14 拉低复位 + 电源等待窗口 |
| MAC | `esp_read_mac(mac, ESP_MAC_BT)` | BT MAC 独立寻址 |

## 4. mogo 现状与可复用资产

### 4.1 现成可用：BLE 页翻页器（central，已量产验证）

`components/ble_page_turner/include/ble_page_turner.h`（NimBLE central，同时只连 1 个外设）：

- **生命周期**：`ble_pt_start()/stop(timeout_ms)/stop_for_sleep(timeout_ms)/running()`；`ble_pt_sync(bool)` 与电源/网络同步
- **租约互斥**（与 Wi-Fi/4G 共存已实现，官方固件同款问题它已解）：`ble_pt_network_check/acquire/release`、`ble_pt_cellular_acquire/release/paused`、`ble_pt_enable_block_reason()`
- **扫描/配对**：`ble_pt_scan_start(ms)/scan_stop/scanning`、`device_count/device(i)`（≤24 台）、`connect(addr)`、`reconnect_recent/cancel_recent`；bond ≤4，绑定学习 ≤4 键/台（`BLE_PT_MAX_BINDINGS`）
- **按键事件**：环形缓冲 + `ble_pt_pop_key(ble_pt_event_t*)/pop_raw(ble_pt_raw_t*)`（`app_book.c` 消费并登记用户活动）；HID 特殊键枚举（ENTER/方向/PGUP/PGDN…）+ 可打印字符 `ch`；报告帧 ≤16 字节
- **sdkconfig 现状**：`CONFIG_BT_NIMBLE_ENABLED=y`、ROLE_CENTRAL+OBSERVER（PERIPHERAL/BROADCASTER=n）、`MAX_CONNECTIONS=1`、`MAX_BONDS=4`、`NVS_PERSIST=y`、内存分配 EXTERNAL(PSRAM)
- 设置页契约：`docs/development/guides/BLUETOOTH.md`（状态卡/分页扫描/行内学习/生命周期）

### 4.2 若要新增"BLE HID 外设连电脑"（官方独有能力）

改动集中在 BLE 配置与新增组件，不冲突现有 central：

```
# sdkconfig.defaults 叠加（与 mogo 现有 central 并存）
CONFIG_BT_NIMBLE_ROLE_PERIPHERAL=y
CONFIG_BT_NIMBLE_ROLE_BROADCASTER=y
CONFIG_BT_NIMBLE_MAX_CONNECTIONS=2        # central 1 + peripheral 1
CONFIG_BT_NIMBLE_MAX_BONDS=8              # 电脑 + 翻页器各自 bond
```

代码参考（IDF v6.1 自带）：
- HID 外设模板：`esp-idf/examples/bluetooth/nimble/blehs_hidd`（HID over GATT，含 keyboard/consumer report 描述符）
- 描述符要点：keyboard boot 协议(8 字节报告) + consumer page（多媒体键）+ 自定义 vendor 通知（对应官方"语音事件上报 PC"）；官方 UI 的"HID shortcut 测试"证明其报告含修饰键（hold Alt）
- 与 mogo 页面集成：事件进 `app_input` 同层（BLE 事件注入点即 `ble_pt_pop_key` 处），render 侧无改动

### 4.3 若要新增音频链路（官方独有能力，mogo 零音频基础）

**第一步确认定性**（§5 未决项）：本机有无声卡（I2S codec 芯片？）、BT 协处理器 UART/I2S 走线与引脚。

分层集成建议（自下而上）：
1. **I2S 层**：`driver/i2s_std.h` 全双工（官方证据：同控制器 rx+tx，master↔slave 切换）；DMA 描述符 ≥8、`mclk_multiple=256/384`
2. **Codec 层**：IDF `esp_codec_dev` 组件（常见 ES8311/ES7210/AW8737 板级封装模板：`esp-idf/components/esp_codec_dev`）；官方是 `AudioCodec` 抽象 + `BTAudioCodec` 变体——照抄该抽象：**同一 App 层，输出目标 = 本机功放 或 BT 协处理器**
3. **编解码**：IDF 组件仓库 `espressif/esp_audio_codec`（含 libopus 封装 OpusEnc/OpusDec）+ 采样率重采样可用 `esp-sr` 的 `esp_afe`/`audio_resample` 或 libopus 内建；官方参数惯例（xiaozhi 上游）：20/60ms 帧、16k 采集/24k 播放，**以实测为准**
4. **协处理器桥**：若走 UART 寄存器协议（官方 "VCOM"）——直接复用 mogo 现成的 **`components/78__uart-uhci`**（UHCI+GDMA 连续 DMA 接收、缓冲池、空闲 EOF、溢出恢复、PM 锁兼容浅睡，README 完整）；mogo 已用它桥 NT26 4G（`main/services/cellular/cellular_service.cc` 的 `UartEthModem` 模式可照抄成 `BtModem`）
5. **会话/流**：ASR 流式上传可参考 mogo 已有 HTTPS 基建（`network_http` 有界 DNS 会话）走 chunked POST；websocket 可引入 IDF `esp_websocket_client`
6. **TTS 播放**：本地文件用 I2S 直写；云端流式 = Opus 解码 → 重采样 → i2s_write

### 4.4 mogo 的"无声"事实

- 板级**无蜂鸣器**：`board_buzzer.h` 是静默兼容接口（冻结契约保留）；曲谱离线渲染 `tools/buzzer_score_wav.c`
- 触觉 = 马达（`board_motor`/`haptics.c`），是官方"motor pulse 计时"字符串的同一硬件
- mogo `sdkconfig.defaults` 中 `CONFIG_BT_BLUEDROID_ENABLED=n`——mogo 从未启用经典蓝牙栈

## 5. 动手前必须补齐的未知项（需原理图/原厂仓）

1. **BT 协处理器芯片型号**与 UART 引脚（S31 侧 TX/RX/RTS/CTS）、VCOM 寄存器协议帧格式——固件字符串无型号；原厂仓 `~/codespace/Metalio-E-INK4-Plus`（当前机器缺失）应有 `power/`、`audio/` 板级文件
2. **TCA9555 P14 之外**的 BT 电源脚（P 口位定义表）与上电时序参数（"power wait %lu ms"具体值）
3. **I2S 引脚与 codec**：本机是否有独立 codec/功放（官方 UI 有"使用本机麦克风和扬声器"，说明本机有麦+喇叭通路；型号未知）
4. `BtMode` 枚举完整取值与 AT/寄存器命令集（`Bluetooth_send_mode_command` 的载荷格式）
5. 官方 HID 外设 report descriptor 精确布局（可从原厂仓或抓 BLE 广播/描述符获得）
6. Opus 帧长与采样率实际值（xiaozhi 上游惯例 60ms/24k，以抓包为准）

## 6. 集成红线（来自 mogo 冻结契约）

1. BLE 模块冻结边界照 `ble_page_turner.h` 头注释执行：**不刷屏、不碰自有 NVS 命名空间以外的存储、不决定业务语义**——新音频模块同样按"服务层持有、页面借用"落位（`main/services/`）。
2. 浅睡边界：BT 活跃时禁用相关 PM 路径；参考 `ble_pt_stop_for_sleep()` 与 `device_power_key_sampler_pause_for_sleep()` 的"等在途读取"模式；uart-uhci 的 PM 锁在 StopReceive 释放，天然兼容浅睡。
3. `render()` 纯绘制红线不变：音频状态只进快照查询（仿 `device_power_get()` 模式，页面 tick 拉取）。
4. 内存：Opus/NimBLE 分配走 PSRAM（mogo 现配 `NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y`）；接入 `memory_manager` 分池准入与 `memory_inventory` 记账。
5. 麦克风互斥（官方"麦克风正被其他功能使用"）：单采集所有权，`StartOpusCapture` 风格 acquire/release。
6. 宿主回归：新服务须补 `tools/*_host_test.*` 替身；音频时序/蓝牙射频行为一律实机验收。
