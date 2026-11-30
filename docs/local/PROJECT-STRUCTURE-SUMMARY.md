# mogo-e4p 项目结构与文档总结

> 生成时间：2026-11-30 · 基点：`36cf21a`（tag `v1.2.4`）
> 本文依据 README、AGENTS、ARCHITECTURE、development/INDEX 与 FEATURES 静态盘点，不构成新的功能验收；2026-11-30 经用户要求随同系列分析文档入库（`docs/local/` 目录其余内容仍按过程资料忽略）。

## 1. 项目概述

**mogo** 是面向 **Metalio E-INK4 Plus（ESP32-S31）** 的独立阅读固件，基于上游 kiikoread / MindReset 阅读固件与 Metalio 板级实现适配开发。

- **产品定位**：阅读 EPUB / TXT / 传统 MOBI / AZW3，书架归类、续读书签、自定义排版；首页组件（最近阅读、迷你书库、天气、阅读手账）、浏览器传书（热点 / WiFi / USB）、锁屏与待机（票根、时钟、日历、壁纸）、BLE 翻页器、晃动翻页。
- **品牌边界**：固件与品牌统一小写 `mogo`；热点口令 `mogo1234`；天气与 OTA 官方域名 `mogo.mantake.shop`；联网 OTA 仅读官方服务器清单。
- **当前版本**：`v1.2.4`（2026-11-29），主要变化为国内主题备用节点自动切换、机内阅读存储重建、电源选项页面重设计。
- **代码规模**：`main/` + `components/` 共约 321 个 `.c`、383 个 `.h`。
- **硬件**：4.7 英寸 1216×684（竖屏逻辑 684×1216）8-bit 并口墨水屏；16 MB Flash @80 MHz、Octal PSRAM @200 MHz；FT6336U 触摸、SC7A20H 加速度计、TCA9555、TPS65185、BQ27220、PCF8563；构建使用 ESP-IDF v6.1，`esp32s31` 为 preview 目标，**构建必须带 `--preview`**。

## 2. 顶层结构

```
mogo-e4p/
├── README.md / README.zh-CN.md / README.ja-JP.md   # 产品入口（zh-CN/ja-JP 为历史资料）
├── AGENTS.md            # AI agent 仓库入口：硬约束、刷机、发布、提交规范
├── CONTRIBUTING.md / LICENSE / THIRD_PARTY_NOTICES.md / SECURITY.md / SUPPORT.md
├── CMakeLists.txt       # 根构建配置
├── sdkconfig.defaults   # 产品配置（.ci 为 CI 叠加；.touch-v04 为对照叠加）
├── partitions_16M.csv   # 16M 分区表
├── main/                # 应用主程序（页面、书籍、显示、电源、服务…）
├── components/          # BSP、芯片驱动、可复用组件与第三方源码
├── docs/                # 文档体系（见第 5 节）
├── tools/               # 宿主回归、资源生成、诊断与发布工具
├── assets/ licenses/    # 图片资源与许可文件
└── .agents/skills/mogo-e4p-flash/  # 项目刷机 skill（仅本仓）
```

## 3. `main/` 目录职责（摘自 ARCHITECTURE.md）

| 目录 | 职责 |
| --- | --- |
| `app_main.c` | 启动装配（设置→板级→前光→时间→VCOM→开机图→字体），经锁屏/恢复门控进入 `app_loop`；根目录其余仅构建配置（CMakeLists.txt、Kconfig.projbuild、idf_component.yml） |
| `app/` | 页面契约 `app_desc_t`、跨页请求、输入路由、导航、介质与生命周期调度（`app_loop.c`、`app_registry.c`、`app_input.c`、`app_lifecycle.c`、`app_quick_layer.c`） |
| `apps/` | 产品页面控制器（首页 dashboard、阅读 book、文件 files、设置 device_settings、图片 image、组件 components、手账 reading_journal、引导 setup、蓝牙子页等） |
| `book/` | 书源与 TXT/EPUB/MOBI/AZW3(KF8) 解析、排版、阅读会话、书架分类、进度、书签、封面缓存、字典解析、迷你书库 |
| `image/` | 通用图像探测/解码（JPEG/PNG/静态 WebP）、裁剪缩放；禁止依赖书籍、UI、字体或页面 |
| `ui/` | 公共绘制与控件（页眉页脚、锁屏样式、日历、阅读器设置面板、背景合成等）；绘制不承担页面状态转换 |
| `font/` | 字体加载、字形缓存与渲染（选择策略在 services） |
| `display/` | 刷新意图、波形目录、物理显示出口与几何；契约见 `designs/DISPLAY_REFRESH.md` |
| `lock/` `power/` | 自动锁屏/PIN/锁屏图缓存；浅睡、唤醒、关机与 S31 CACHE_L1 恢复 |
| `ota/` `boot/` | TF/联网升级、清单与下载校验；启动保护、开书事务与深睡恢复检查点 |
| `settings/` | NVS 设置、迁移与备份恢复（v33–v55 备份尾块兼容），不含设置页面 |
| `time/` | 后台校时、对时准入、离线历法（日历锁屏数据） |
| `services/` | 跨页服务：内存管理、网络承载（Wi-Fi/4G 租约）、cellular(NT26)、天气、主题背景、手账、USB 存储、传书会话等 |
| `platform/` | S31 输入适配与 cache-safe 链接（`s31_cache_safe.lf`，由 `tools/check_s31_cache_safe.py` 每次链接校验） |
| `diagnostics/` | 默认关闭的阅读计时、资源快照与可开关系统日志（TF `/sdcard/logs/sys.log`） |
| `factory/` `assets/` | 出厂 VCOM 标定与自检；内置字体、图标、图片资源 |

**页面注册**：`main/app/app_registry.c` 共 7 项——前四项为主页（dashboard、book、files、device_settings），image / components / reading_journal 为扩展页；setup、传输与启动恢复编译但不属于根导航。新增页面须同时登记 `main/CMakeLists.txt` 与 `app_registry.c`。

## 4. `components/` 概览

| 类别 | 组件 |
| --- | --- |
| 板级 | `board_support`（BSP、EPD 时序、TF、crashlog 黑匣子）、`board_i2c`、`frontlight` |
| 驱动 | `cst836u`（FT6336U 触摸，含 V04 开机升级）、`sc7a20h`（加速度计）、`fca9555`（TCA9555）、`device_power`（电量/充电/RTC，Metalio 后端）、`restore_nvs` |
| 显示 | `epdiy`（上游裁剪 fork，禁"整理注释"式修改）、`e0470_epaper_waveform`（波形数据表）、`e0470_page_turn` |
| 功能 | `book_search`（离线拼音/首字母搜索）、`wifi_transfer`（热点/WiFi 传书网页）、`ble_page_turner`、`mobi_codec`（PalmDOC/HUFF-CDIC 解码）、`webp_decoder`（libwebp 1.6.0 子集）、`jpegdec`、`memory_peak` |
| 第三方 | `espressif__esp_tinyusb`、`espressif__iot_eth`、`78__uart-uhci` |

组件不得包含 main 头文件；`board_*` / `cst836u_*` / `fca9555_*` 是现役兼容接口，不得仅凭旧芯片名删除。

## 5. 文档体系

### 权威入口（根）

| 文件 | 职责 |
| --- | --- |
| `README.md` | 产品、安装与硬件入口（当前版）；`README.zh-CN.md` / `ja-JP` 为历史资料 |
| `AGENTS.md` | agent 硬约束：冻结决策、品牌/硬件红线、禁改文件、构建/刷机/发布/提交契约 |
| `docs/ONBOARDING.md` | 固定构建环境（IDF v6.1 / Python 3.13 路径、macOS sanitizer 约束）、宿主回归命令权威 |
| `docs/ARCHITECTURE.md` | 目录职责、依赖边界、页面回调与按键路由契约、存储所有权表、术语表（DU/GC16/GL16/冻结等） |
| `docs/CHANGELOG.md` | 按版本的用户可见变化（轻量记录） |
| `docs/COMMIT_CONVENTION.md` | 中文提交规范：`分类（范围）：中文摘要` |
| `docs/HANDOFF.md` | 交接协议（本机账本 `docs/HANDOFF.local.md` 被忽略） |

### `docs/development/` 开发资料

- `INDEX.md`：总导航与资料权威表；`FEATURES.md`：功能全景（57 项 F-* 条目 + 3 项 H-* 历史条目，逐项记录入口代码、模块边界、回归入口与历史证据日期）；`CATALOG.md`：自动生成索引。
- `designs/`：`DISPLAY_REFRESH.md`（刷新意图/波形出口/失败恢复）、`MEMORY_MANAGEMENT.md`（分池准入、账本、压力清理）。
- `guides/`（18 份契约/操作文档）：MOBI、AZW3、PERSISTENCE（数据位置/备份/全擦风险）、RELEASE（正式发布契约）、NETWORK、WEATHER、READING_JOURNAL、MINI_LIBRARY、READER_DICTIONARY、READER_ORIENTATION、READER_PERFORMANCE、LOCK_CLOCK、LOCK_STYLE_PICKER、CALENDAR、BLUETOOTH、CLOUDZAO_TRANSFER、PLATFORM_OTA、MANUAL。
- `history/`：移植评估、rc68/rc69 旧 S3 发布说明、旧官网说明书——仅历史参考，不作为当前事实。
- 固定路径构建输入：`docs/ota-release-notes/`、`docs/user-manual*.zh-CN.json`（说明书生成输入）。

### 文档治理规则

计划/检查点/验收证据放 `docs/local/`（不入库）；长期行为写入对应功能文档；用户可见变化只进 `CHANGELOG.md`；提交前跑 `$tidy`（GitNexus 已停用）。

## 6. 关键硬约束（摘自 AGENTS.md）

1. **冻结决策**：文件头 `冻结 / Frozen:` 段是产品决策，改行为前必须先改写该段。
2. **硬件红线**：S31 VCOM 标定存 NVS `panel/vcom`，仅出厂标定页可写；旧 SY7636A 路径禁写 VCOM/VLDO 等；flash 80 MHz + Octal PSRAM 200 MHz。
3. **页面契约**：`render()` 必须纯绘制（禁 I2C 写、蜂鸣、睡眠、改设置）；副作用放 `on_enter/on_exit/on_before_lock/on_lock_persist` 等回调。
4. **禁改文件**：`components/epdiy/**`、`main/font/fallback.h`、`stb_truetype.h`、波形 `waveforms/*.h`；不轻改 UI 字面量。
5. **夜间阅读模式已撤回**，不得恢复实验功能或刷机。
6. **刷机需明确授权**：`python3 tools/flash_fast.py flash --yes`（≤180 秒，官方 S31 RAM stub，不自动整机擦写）。
7. **发布**：同源产物同步 GitHub Release / 官网 / TF / OTA 草稿，不可覆盖已发布附件；构建不证明发布与部署。

## 7. 构建与验证

```sh
python3 tools/check_architecture.py    # 结构检查（根目录归属、头文件边界、源登记）
python3 tools/run_reader_baseline.py   # 宿主回归 runner（ASan/UBSan，真实模块+宿主替身）
idf.py --preview build                 # S31 产品构建（须先按 ONBOARDING 激活固定环境）
```

- 本机硬约束：固定 IDF v6.1 / Python 3.13 路径、禁裸跑 `idf.py`、macOS 禁系统 clang、无输出超 30 秒即停止留日志。
- **构建与宿主测试不能替代设备验收**：FEATURES.md 中大量功能标注"宿主已测、真机待验收"；证据须按静态/宿主/构建/刷入启动/实屏/线上分级记述。
- CI：`.github/workflows/build.yml`（构建）、`ota-submit.yml`（正式标签产物与 OTA 草稿）与 `pages.yml`（官网页面）。

## 8. 一句话导航

改代码前查 `AGENTS.md`（约束）与 `docs/ARCHITECTURE.md`（归属）；改功能查 `docs/development/FEATURES.md`（现状与证据）与对应 `guides/*.md`（契约）；构建与测试查 `docs/ONBOARDING.md`；发布查 `docs/development/guides/RELEASE.md`；用户视角看 `README.md` 与 `docs/CHANGELOG.md`。
