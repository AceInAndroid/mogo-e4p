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
                            外置经典蓝牙协处理器 BH1098G（2026-12-01 经原厂仓确认）
                            A2DP 音箱/耳机 · HFP 通话(SCO) · 麦克风 · I2S从机 GPIO42-45 · 复位=P14(TCA9555)
```

**两条蓝牙路径并存**（这是官方形态的核心设计）：
- **S31 内置 BLE（NimBLE）**：作为主机管理外设（"蓝牙设备管理"、"忘记后将清除该设备的配对信息和按键设置"——页翻页器，与 mogo 同型；`ble hci uart init error!` 是 S31 控制器 HCI UART 初始化串）。
- **外置经典蓝牙协处理器 BH1098G**：承担**全部经典蓝牙角色**——音频外设（A2DP 播"连接蓝牙音箱或耳机播放声音"、HFP 通话"通话模式 (SCO 已建立)"、麦克风"请在电脑配对并选择蓝牙麦克风"）**以及连电脑的 HID 键盘**（"蓝牙键盘与语音"= 模式5，`AT+SHORTCUT=` 指令经 UART 下发；"先在电脑配对 HID"、"模式5：请在电脑配对并选择蓝牙麦克风"——配对对象都是 BH1098G，2026-12-01 经原厂仓证实，修正了早期"BLE HID 外设"的逆向推断）。S31 通过 **UART AT 接口（官方称 VCOM，非屏 VCOM，UART1 GPIO39/38 @115200）** 控制：`VCOM saved / read successfully / write failed; check the Bluetooth chip`；命令层 `Bluetooth_send_mode_command(BtMode)`、`BluetoothSetCallMode(bool)`、`BluetoothScanDevices/ConnectDevice`、`Bluetooth_send_hid_shortcut`、`BluetoothResetModule`。复位时序：**`BT reset: P14 low, motor pulse %u ms, power wait %lu ms`**（P14=TCA9555 扩展口拉低复位，借马达脉动做放电计时参考；实参各 3000ms）。完整指令集见 `PHASE4-AUDIO-BT-PINS-PROTOCOL.md`。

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

### 4.2 若要新增"BLE HID 外设连电脑"（备选路线）

> **2026-12-01 更正**：原厂仓证实官方"蓝牙键盘与语音"（模式5）**不走 S31 BLE**，而是 BH1098G 经典蓝牙 HID——S31 只需发 `AT+SHORTCUT=<键名>`（"ALT,UP"/"RELEASE" 等，≤32 字符）即可让电脑收到键盘事件，**S31 侧零 BLE 改动**，详见 `PHASE4-AUDIO-BT-PINS-PROTOCOL.md` §3.2。本节 NimBLE 外设方案保留为**无 BH1098G 硬件时的备选**。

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

**第一步确认定性**（✅ 2026-12-01 已解决，见 `PHASE4-AUDIO-BT-PINS-PROTOCOL.md`）：本机无独立 codec 芯片，音频 PCM 全部经 BH1098G 进出——I2S GPIO42/43/44/45（**S31 从机**，无 MCLK，16k/32bit/立体声，2ch 采集含回声参考），AT 控制口 UART1 GPIO39/38 @115200，功放 NS4150（P04）。下述分层建议按此实参执行。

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

> **2026-12-01 更新**：已克隆原厂开源仓 `CloudZao/Metalio-E-INK4-Plus` 逐项核对，**1–4 全部解决**，引脚/AT 指令集/时序全表见同目录 `PHASE4-AUDIO-BT-PINS-PROTOCOL.md`。仅 5、6 遗留（不阻塞开工）。

1. ✅ **已解决**——协处理器为 **BH1098G**（本机确认；原厂源码只称"蓝牙芯片"）。控制口 = **UART1，GPIO39(TX)/GPIO38(RX)，115200 8N1，无流控**（"VCOM"即此 UART 的 AT 协议，非屏 VCOM）。RTS/CTS 不存在。
2. ✅ **已解决**——P14 = "4G+蓝牙+功放共享电源，高有效"，无其他 BT 电源脚。复位时序实参：马达放电脉冲 `POWER_DISCHARGE_MOTOR_PULSE_MS=3000ms`、最短断电 `POWER_BT_RESET_LOW_MS=3000ms`、上电稳定 `POWER_RAIL_SETTLE_MS=80ms`、启动稳定 `kBootSettleUs=700000`。
3. ✅ **已解决**——I2S = **GPIO42 BCLK / 43 WS / 44 DOUT / 45 DIN，无 MCLK，S31 为 I2S 从设备**（时钟由蓝牙芯片提供），16kHz·32bit·立体声，采集 2ch（麦+回声参考）。功放 = **NS4150**（P04 CTRL 高有效）；音量纯软件（二次曲线，NVS `audio/output_volume` 默认 80）。本机无独立 codec 芯片，音频 PCM 经 BH1098G 进出。
4. ✅ **已解决**——`enum BtMode : uint8_t { kNone=0, kMode1, kMode2, kMode3, kMode5=5 }`（无模式4）。AT 全集：`AT+RX=2/1`、`AT+TX=1`、`AT+MODE=1/2/3/5`（ack `SET MODE n`，超时1000ms重试3次）、`AT+GVER=1`、`AT+GLBN=1`/`AT+SLBN=`、`AT+INQUIRING`（设备行 `AT+BT:<12hex><名>`）、`AT+CONNECT=<12hex>`、`AT+PP=1`/`AT+BTSCO=1/0`（通话/音乐 SCO 切换，间隔200ms）、`AT+SHORTCUT=`、`AT+WDATA/RDATA/FLUSHDATA`（芯片自带存储，校准槽470）。
5. ⏳ 官方 HID 外设 report descriptor 精确布局（原厂 UI 仅暴露键名串；照抄 `AT+SHORTCUT=` 即可开工，自定义键才需要描述符）
6. ⏳ Opus 帧长与采样率实际值（板级 config 输入/输出均 16000；帧长以抓包为准）

## 6. 集成红线（来自 mogo 冻结契约）

1. BLE 模块冻结边界照 `ble_page_turner.h` 头注释执行：**不刷屏、不碰自有 NVS 命名空间以外的存储、不决定业务语义**——新音频模块同样按"服务层持有、页面借用"落位（`main/services/`）。
2. 浅睡边界：BT 活跃时禁用相关 PM 路径；参考 `ble_pt_stop_for_sleep()` 与 `device_power_key_sampler_pause_for_sleep()` 的"等在途读取"模式；uart-uhci 的 PM 锁在 StopReceive 释放，天然兼容浅睡。
3. `render()` 纯绘制红线不变：音频状态只进快照查询（仿 `device_power_get()` 模式，页面 tick 拉取）。
4. 内存：Opus/NimBLE 分配走 PSRAM（mogo 现配 `NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y`）；接入 `memory_manager` 分池准入与 `memory_inventory` 记账。
5. 麦克风互斥（官方"麦克风正被其他功能使用"）：单采集所有权，`StartOpusCapture` 风格 acquire/release。
6. 宿主回归：新服务须补 `tools/*_host_test.*` 替身；音频时序/蓝牙射频行为一律实机验收。
