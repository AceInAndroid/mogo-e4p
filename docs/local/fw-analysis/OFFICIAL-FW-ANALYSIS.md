# 官方固件分析：Metalio E-INK4 Plus 出厂固件

> 分析时间：2026-11-30 · 样本：`~/Downloads/4eb19dd0-….bin`（16,405,079 字节整机镜像）
> 方法：分区表解析（自写脚本）+ IDF v6.1 `esptool image-info`（校验和/哈希均 valid）+ 字符串/符号提取（`riscv32-esp-elf-c++filt` demangle）。静态分析，未运行固件。
> 切出件与字符串证据清单（`ota_0.bin / model.bin / resources.bin / font_data.bin / nvs.bin / ota0_strings.txt`）为本机分析产物，体积大且为固件派生数据，未入库；可按下法在本地复现。

## 1. 固件身份

| 项 | 值 | 证据 |
| --- | --- | --- |
| 项目名 | **Metalio-E-Ink4-Plus** | `esp_app_desc` project 字段 |
| App 版本 | **2.0.85** | `esp_app_desc` |
| 编译时间 | 2026-11-27 20:28:56 | 同上 |
| 工具链 | **ESP-IDF v6.1-dirty**（preview S31），与 mogo 同代 | 同上 |
| 镜像 | Flash 16MB / **DIO** / 80MHz；6 段；entry `0x2f004352`；SHA-256 校验 valid | `esptool image-info` |
| 框架形态 | **xiaozhi（小智）AI 固件框架 + 阅读/墨水屏定制**：源码路径证据 `main/boards/common/display/…`、`main/boards/common/audio/audio_codec.cc`、`xiaozhi/api/*`、`xiaozhi/mcp/vision/upload`；MCP serverInfo `{"name":"metalio-e-ink4-plus", protocolVersion:"2024-11-05"}` | 固件字符串 |

> 与 mogo-e4p 的关系：同一硬件（同板卡日志逐字匹配：FT6336U/LT0470GF0430M、SC7A20H、E0470A14-AF），官方是"AI 助手为中心"的出厂固件，mogo 是"阅读为中心"的第三方固件。`model` 分区在本镜像中为全 0xFF（出厂未烧/按机烧录）。

## 2. 分区表（0x8000 解析）

| 分区 | 偏移 | 大小 | 内容（实测） |
| --- | --- | --- | --- |
| nvs | 0x9000 | 16K | 设置 |
| otadata / phy_init | 0xD000 / 0xF000 | 8K / 4K | 启动槽（本镜像 ota_1 全空，单槽出厂） |
| **model** | 0x10000 | 400K | **本镜像空白**（推测 AI 模型/按机数据区） |
| ota_0 | 0x80000 | 5M | 应用镜像（上文） |
| ota_1 | 0x580000 | 5M | 空 |
| **resources** | 0xA80000 | 400K | **MMAP 资源分区**："MMAP" 头，内含 `bg_shutdown.a2i1`、`ic_s_assistant_hint.a2i1` 等，日志 "MMAP Assets mounted successfully" |
| **font_data** | 0xAE4000 | 5M | **EFNT 位图字体分区**（MiSans `.ef`、`extended-fonts.fontpack`），TF 侧还有 `fonts_ime/zh-CN/pinyin-dictionary.bin` 拼音词表 |
| coredump | 0xFE4000 | 64K | 崩溃转储 |

## 3. 硬件接口（芯片 → 固件证据 → 代码入口）

"代码入口"列为二进制内观测到的类/函数符号与源文件路径字符串（无 ELF 符号表，属推断锚点）：

| 硬件 | 芯片/接口 | 固件证据（日志字符串） | 入口锚点 |
| --- | --- | --- | --- |
| 墨水屏 | **E0470A14-AF 34Pin**（EPDiy 并口驱动） | `EPDiy init E0470A14-AF 34Pin VCOM=%d mV`、waveform LUT 日志、`epd_hl_update_area / _screen_full / _screen_from_white` | `main/boards/common/display/epdiy/panel/epd_board_adapter.c`、`epd_hl_*` |
| 屏电源/VCOM | **TPS65185** | `TPS65185 shutdown timeout`、`TPS VCOM write`、`VCOM magnitude must be 1.0`；VCOM 诊断 JSON（含 `board_model`/`device_mac` 上报） | `Frontlight`/panel power 路径 |
| 触摸 | **FT6336U**（面板 LT0470GF0430M） | `checking FT6336U for panel LT0470GF0430M, target V04`、`touch_upgrade` | 与 mogo 同一 V04 固件升级流程 |
| 加速度计 | **SC7A20H** | `SC7a20h online @0x%02X WHO_AM_I=…`（探针/日志与 mogo 完全一致） | `Sc7a20h` |
| IO 扩展器 | **TCA9555/PCA9555** | `TCA9555 not found; continue (panel power unavailable)`、`TCA/PCA9555 ACK at 0x%02X`；震动挂在它下面 | `Vibration`（`vibration unavailable: IO expander missing`） |
| 前光 | 冷/暖 **PWM** | `init ok mode=pwm cool=%d warm=%d freq=%u`、`frontlight cct=%d brightness=%u` | `main/boards/common/display/frontlight.cc` · `Frontlight::SavePreferences` |
| 震动马达 | PWM `vibe_pwm` | `motor pulse %u ms`（BT 复位时序里也用它） | `Vibration` |
| 电量计 | **BQ27220** | `BQ27220 online @0x%02X, voltage=%u mV` | `Bq27220Gauge` |
| 充电 | **CX25601N**（I2C） | `CX25601N ready @0x%02X, ichg=%lu mA`、`enable charge failed` | charger init 路径 |
| RTC | **PCF8563** | `boot time source: PCF8563` | `Pcf8563` |
| SD 卡 | SDMMC（fatfs） | `/sdcard` 挂载、`SdCardManager::QueryCapacityAsync`、SDSC 容量上限日志 | `SdCardManager` |
| USB | **TinyUSB MSC** + USB-Serial-JTAG | `TinyUSB Driver installed`、UI「启用后电脑可以将本机识别为U盘」 | `tinyusb_msc_*` |
| 相机 | **GC2145 DVP**（SCCB 0x3C 探针，PCLK 门控时钟） | `PID mismatch: got=0x%04x expected GC2145=0x2145`、`SCCB probe 0x3C`、`esp_driver_cam/dvp` | `Camera`、`DvpCamera`、`CameraVision`、`AppCamera` |
| 音频 | I2S + `AudioCodec` + **经典蓝牙协处理器**（UART/VCOM 控制） | `AudioCodec`/`BTAudioCodecDuplex`、`VCOM write failed; check the Bluetooth chip`、`BT reset: P14 low, motor pulse …`、`bluetooth_mode in cfg is IDLE`、`Bluetooth MAC: …` | `main/boards/common/audio/audio_codec.cc`、`BluetoothScanDevices/ConnectDevice/SetCallMode/ResetModule` |
| 按键 | gpio 三键 + 自定义映射 | `Button mapping`、页翻页器按键映射 UI 文案 | 按键子系统 + `app_key` |
| Wi-Fi | STA + SoftAP 配网 | `http://192.168.4.1/`、`Found AP … RSSI`、`force_ap ignored (no SoftAP); … Configure in Settings` | `SsidManager` |
| BLE | NimBLE（GATTC 中心） | `ble_gattc.c`、页翻页器「Forgetting this device removes its pairing information and button mappings」 | BLE 页翻页器与 mogo 同类 |
| 音频流 | **Opus** | `StartOpusCapture`、`/api/workbuddy/device/asr/stream?format=opus` | `AudioService`/`WorkBuddyVoiceStream` |

## 4. 功能清单（→ 代码入口锚点）

1. **WorkBuddy AI 语音助手（核心卖点）**：AI 页「按住说话」→ Opus 流式 ASR → 会话回复 → TTS（可 `SetLocalTtsEnabled` 本地 TTS）；「一键规划/整理成待办」；录音/会话状态文案一整套。入口：`ConversationController`、`WorkBuddyVoiceStream`、`WorkBuddyBeginTurn/FinishTurn/CancelTurn`、`AudioService`、协议层 `WebsocketProtocol`/`MqttProtocol::OpenAudioChannel`（小智双协议）。
2. **MCP 设备控制（服务器内置）**：固件本身就是 MCP server（`metalio-e-ink4-plus`，protocol 2024-11-05）：按键与语音下发（「向连接设备发送按键和语音」）、前光增减/开关英文指令文案（`Increase frontlight brightness.` 等）。入口：`McpServer::DoToolCall`、`InitializeDeviceMcpTools(R5Board, McpToolActions)`、`ConversationController::SendMcpMessage`。
3. **相机视觉**：「拍照并识别画面」，照片上传 `/xiaozhi/mcp/vision/upload`，`AppCameraPreview`。入口：`Camera`/`DvpCamera`、`SubmitPhoto(ConversationPhoto, Camera, …)`、`CameraDiagnostic`。
4. **应用商店生态**：云端 app-store 目录、安装/删除/更新（「可从商店重新安装」「应用列表已过期」），TF `/sdcard/metalio/e-ink/apps`。入口：`AppStoreSubmit`、`AppStoreRuntime`、`AppRuntimeImages`；目录 `/api/v1/device/app-store`。
5. **阅读**：书签存储/校验/满限文案、书籍损坏检测、字体加载（EFNT 分区 + TTF 目录）；首页 `app_home_book` 组件。入口：`BookBookmarkStore`、`BookSession`、`SaveBookmarkChange`。
6. **阅读配套输入**：屏幕拼音输入法（`ScreenPinyinInput::Query`、`PinyinLookupSession`、TF `fonts_ime/zh-CN/pinyin-dictionary.bin`）。
7. **首页组件体系**：`app_home_workbuddy / wallpaper / teacher（老师）/ task（任务）/ setting / cloud / book` 七类磁贴；「老师」磁贴提示它是教育场景定位。
8. **壁纸**：全屏壁纸选择/删除/解码校验（「壁纸格式或尺寸不支持」「解码内存不足」），`WallpaperSave/Select/Delete`，异步加载任务。
9. **天气**：云端代理 `/api/weather/latest`（`api.cloudzao.cn`），雾霾等级文案（轻/中/重度霾）。
10. **待办/清单**：`/api/checklist/items(/all)`，完成/删除/新建任务（`ChecklistSubmit`）。
11. **网易云信 IM 通道**：`wss://mps.yunxinvcloud.com/`（NRTC 信令，appkey 内嵌 `nrtc.netease.im/v1/ota`），`YunxinTextInbox` 文本收件——云信实时消息/通话通道。
12. **固件升级**：三通道——OTA 清单（xiaozhi 协议 `*/xiaozhi/ota/`，官方 `admin.metalio.world`、`api.tenclass.net`、`api.cloudzao.cn`）、URL 直下（`FirmwareUpdate::UpgradeFromUrl`）、**SD 卡升级**（`FirmwareUpdate::TrySdCard`，TF 根 `/sdcard/Metalio-E-Ink4-Plus.bin`）；升级前确认对话框 `OtaConfirmDialog`。
13. **传书/文件**：`/api/files`、`/api/storage`、上传/下载/扫码（「二维码已过期/无法显示」——**二维码配对传书**，配套 `yun.cloudzao.com/download` App 下载页徽标资源内嵌）。
14. **设备远程运维**：日志上传 `/api/ink-screen/device/logs`（`LogUploadStart`、UI「上传日志」）、云端推送资源 `/api/ink-screen/device/push-resources(/next)`、`http://ipwho.is/` IP 定位（推测天气选城辅助）。
15. **WorkBuddy 账号授权**：`/api/workbuddy/device/authorization(-sessions)`、`WorkBuddyAuthorizationSession` 存储/提升（「正在检查 WorkBuddy 授权/绑定」）。
16. **工程模式**：`AgingTestPoll`（老化测试）、`SystemControlPoll`、coredump 分区、VCOM 标定上报 JSON。

## 5. 网络端点（固件内明文 URL）

| 端点 | 用途 |
| --- | --- |
| `https://claw.cloudzao.cn`（含 `/xiaozhi/api/v1/device/app-store`） | 云造主 API：应用商店、AI 会话、WorkBuddy、天气、文件 |
| `https://admin.metalio.world(/xiaozhi)` · `https://api.tenclass.net/xiaozhi/ota/` · `http://api.cloudzao.cn/xiaozhi/ota/` | xiaozhi 协议 OTA 清单（官方三个源） |
| `wss://mps.yunxinvcloud.com` · `nrtc.netease.im/v1/ota?appkey=…` | 网易云信实时通道 |
| `/api/workbuddy/device/asr/stream?format=opus` · `/localassistant(/message|/reply)` · `/turn/text` · `/authorization(-sessions)` | AI 助手 API 族 |
| `/api/ink-screen/device/logs` · `/push-resources(/next)` · `/api/weather/latest` · `/api/checklist/items*` · `/api/files` · `/api/storage` · `/xiaozhi/mcp/vision/upload` · `/api/device/settings/tts` | 设备运维/功能 API |
| `http://192.168.4.1/` · `http://ipwho.is/` | SoftAP 配网页 · IP 定位 |

## 6. 与 mogo-e4p 的关键差异速记

| 维度 | 官方 2.0.85 | mogo v1.2.4 |
| --- | --- | --- |
| 定位 | AI 助手 + 应用生态（阅读是其中一个 app） | 纯阅读固件 |
| GUI | **LVGL** | 自绘 ui 层 |
| 语言形态 | C++ 类体系（ConversationController/Board 抽象，xiaozhi 框架） | C 模块 + `app_desc_t` 页面契约 |
| 字体 | EFNT 位图字体分区 + fontpack + 拼音词表分区 | TTF + 字形缓存 |
| 网络 | 云信/云造/小智/商店/推送/ASR 十余端点 | 官方域收口 6 类 |
| 相机 | GC2145 视觉（AI 拍照识别） | 无相机功能 |
| 音频 | I2S+Opus+BT 协处理器（BTAudioCodec） | 无音频链路 |
| 触摸升级/SC7A20H/E0470 波形 | 同源同日志（同一硬件基线） | 同源 |

## 7. 证据边界

- 全部结论来自**静态**：分区表、`esptool image-info`（校验通过）、字符串与 demangle 符号；未反汇编函数体、未运行固件，"代码入口"是符号/路径锚点，非调用图验证。
- `model` 分区空白，不能断言其线上用途；`ipwho.is` 用途为推测。
- 完整字符串清单在 `ota0_strings.txt`（17,208 条），可复查。
