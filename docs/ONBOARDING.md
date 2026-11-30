# 开发上手 / Developer onboarding

本仓库维护 mogo 在 Metalio E-INK4 Plus（ESP32-S31）上的阅读固件。旧 S3 板和演示固件的历史设计不能作为当前构建或硬件参数。
This repository maintains the mogo reader firmware for Metalio E-INK4 Plus (ESP32-S31). Historical S3/demo designs are not current build or hardware specifications.

## 阅读顺序 / Reading order

1. [README](../README.md)：产品目标与构建入口。/ Product target and build entry.
2. [AGENTS.md](../AGENTS.md)：硬约束、页面契约、版本与提交规则。/ Hard rules, page contracts, versions and commits.
3. [架构说明](ARCHITECTURE.md)：目录职责和依赖边界。/ Directory ownership and dependency boundaries.
4. [交接协议](HANDOFF.md)：接手未完任务时读取本机 HANDOFF.local.md，再对照实际工作区。/ For unfinished work, read local HANDOFF.local.md and verify it against the checkout.

行为以当前代码和文件头 Frozen 决策为准。README 是产品、安装与构建入口；早期移植评估保留在 docs/development/history/porting，不覆盖当前 CMake、sdkconfig.defaults 或页面契约。
Current code and file-header Frozen decisions define behavior. README covers the product, installation and builds; early port assessments remain in docs/development/history/porting and do not override current CMake, sdkconfig.defaults or page contracts.

## 构建环境 / Build environment

使用 ESP-IDF v6.1，产品仅接受 esp32s31；preview 目标必须传 --preview。先按下方本机环境硬约束激活对应 IDF 环境并核对 Python、IDF 路径/版本；以下命令只在该检查通过后执行。
Use ESP-IDF v6.1 and esp32s31 only; the preview target requires --preview. First pass the fixed environment checks below; run these commands only afterwards.

```sh
idf.py --version
idf.py --preview set-target esp32s31
idf.py --preview build
```

- sdkconfig.defaults 是产品配置：flash 80 MHz、Octal PSRAM 200 MHz。sdkconfig.ci 仅叠加编译警告，不能单独使用。
  sdkconfig.defaults defines the product: 80 MHz flash and 200 MHz octal PSRAM. sdkconfig.ci only adds compiler warnings and must not be used alone.
- sdkconfig 与 build 被忽略；本地配置会保留旧值，修改 defaults 后需要核对实际生成配置。
  sdkconfig and build are ignored. Existing local values persist, so verify generated configuration after changing defaults.
- 需要在本地开发固件中使用 CloudZao 时，按[本机开发包配置](development/guides/CLOUDZAO_TRANSFER.md#本机开发包--local-development-builds)设置一次本机接入 ID；它与正式发布独立。
  To use CloudZao in local firmware, set up the [local integration ID](development/guides/CLOUDZAO_TRANSFER.md#本机开发包--local-development-builds) once; it is separate from official releases.
- 推荐系统字体为单文件简繁通用的霞鹜新晰黑屏显版（`LXGWNeoXiHeiScreen.ttf`，IPA Font License 1.0），直接从华为云、腾讯云、北大、中科大四路中国大陆 HTTPS CTAN 镜像（`CTAN/fonts/lxgw-fonts/`）按序回退下载，不经官网中转；设备按长度区间与 TrueType SFNT 表结构校验，兼容上游 CTAN 版本更新。
  Recommended system font is the single pan-SC/TC LXGW Neo XiHei Screen (`LXGWNeoXiHeiScreen.ttf`, IPA Font License 1.0), fetched directly over HTTPS with failover across mainland China CTAN mirrors (`CTAN/fonts/lxgw-fonts/` on Huawei Cloud, Tencent Cloud, PKU and USTC). The device validates bounded length and TrueType SFNT table structure so upstream CTAN refreshes stay compatible.
- 日常本地测试沿用当前正式版本号，通过测试日期和说明区分；构建默认版本与 PICO_PROJECT_VER 的覆盖逻辑见根 CMakeLists.txt。
  Local tests retain the current published version and use dates/notes for identification; root CMakeLists.txt defines the fallback and PICO_PROJECT_VER override.
- 本地包不得覆盖已发布的固定下载文件；创建新 OTA 版本标签前先提交准确的更新日志，详见[正式发布契约](development/guides/RELEASE.md)。
  Local bundles must not overwrite immutable published downloads. Commit accurate notes before new OTA tags as required by AGENTS.md.

GitHub CI 先构建以准备锁定的 IDF 组件，再用 Clang 执行宿主回归，保留 ASan/UBSan。已有 OTA 标签可通过 `Build and submit OTA firmware` 的手动入口输入原标签重试；构建与提交记录使用该标签的源码提交，不移动标签。失败时保留宿主测试日志附件。
GitHub CI builds first to prepare locked IDF components, then runs host regressions with Clang and ASan/UBSan. Retry an existing OTA tag through the manual entry of `Build and submit OTA firmware`; the build and submission use that tag's source commit without moving it. Failed host logs are retained as artifacts.

天气绘制回归需要 `fonttools==4.63.0` 和 `Pillow==12.2.0`，分别校验内置字体覆盖与背景位图。CI 在激活的 ESP-IDF Python 环境安装这两项测试依赖，本机运行回归也须在实际执行测试的 Python 环境中提供它们。
Weather raster regressions require `fonttools==4.63.0` and `Pillow==12.2.0` for built-in font coverage and background masks. CI installs these test dependencies in the activated ESP-IDF Python environment; local runs must provide them in the Python environment actually running the tests.

CI 等价命令 / CI-equivalent commands:

```sh
idf.py --preview -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci" set-target esp32s31
idf.py --preview -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci" build
python3 tools/run_reader_baseline.py
```

### 本机环境硬约束 / Local environment hard rules

项目工具链固定为 ESP-IDF **v6.1** 发布标签（提交 `fff9895c82d744c7237be8847347bdd1b07c6643`）、Python **3.13** 与目标 **esp32s31**。固件交叉编译器由该 IDF 的工具清单安装；macOS 宿主回归使用独立 Command Line Tools 的 Apple Clang，二者分开验证。/ Pin ESP-IDF v6.1 at the recorded commit, Python 3.13 and esp32s31. Install the firmware compiler from that IDF tool manifest; verify the macOS host CLT compiler separately.

2026-11-30 的本机验证组合为 macOS 26.7（Apple Silicon）、Python 3.13.11、独立 CLT 26.6、Apple Clang 21.0.0（clang-2100.1.1.101）和该 CLT 的 SDK 26.5；固件编译器为 IDF 配套的 RISC-V GCC 15.2.0（esp-15.2.0_20251204）。CMake 3.31.5、Ninja 1.12.1。其他机器先运行 doctor，不能只凭版本接近跳过 sanitizer 探针。/ Validated on 2026-11-30 with macOS 26.7 on Apple Silicon, Python 3.13.11, standalone CLT 26.6, Apple Clang 21.0.0 (clang-2100.1.1.101), its SDK 26.5, IDF RISC-V GCC 15.2.0 (esp-15.2.0_20251204), CMake 3.31.5 and Ninja 1.12.1. Run doctor on every new machine; similar versions do not replace the sanitizer probe.

推荐目录与覆盖项：/ Default paths and overrides:

| 项目 / Item | 默认 / Default | 覆盖 / Override |
| --- | --- | --- |
| IDF | `$HOME/esp/esp-idf-v6.1` | `MOGO_IDF_PATH` |
| 工具目录 / Tools | `$HOME/.espressif` | `IDF_TOOLS_PATH` |
| Python venv | `$IDF_TOOLS_PATH/python_env/idf6.1_py3.13_env` | `MOGO_PYTHON_ENV` |
| macOS CLT | `/Library/Developer/CommandLineTools` | `MOGO_DEVELOPER_DIR`（独立 CLT 安装 / standalone CLT installation） |

首次安装保留其他 IDF、Conda 与系统配置；安装独立 CLT 需要系统安装权限，不修改全局 `xcode-select`。以下 Homebrew Python 路径适用于 Apple Silicon；其他平台将 `python3.13` 替换成实际绝对路径。/ Preserve other IDFs, Conda and system settings. CLT requires system installation authority; do not change global xcode-select. The Homebrew Python path below targets Apple Silicon; use the actual Python 3.13 path elsewhere.

```sh
git clone --branch v6.1 --depth 1 --recurse-submodules --shallow-submodules \
  https://github.com/espressif/esp-idf.git "$HOME/esp/esp-idf-v6.1"
export IDF_PATH="$HOME/esp/esp-idf-v6.1"
export IDF_TOOLS_PATH="$HOME/.espressif"
export IDF_PYTHON_ENV_PATH="$IDF_TOOLS_PATH/python_env/idf6.1_py3.13_env"
/opt/homebrew/bin/python3.13 "$IDF_PATH/tools/idf_tools.py" install --targets=esp32s31
/opt/homebrew/bin/python3.13 "$IDF_PATH/tools/idf_tools.py" install-python-env
"$IDF_PYTHON_ENV_PATH/bin/python" -m pip install \
  "fonttools==4.63.0" "Pillow==12.2.0" -r tools/dictionary-requirements.txt
python3 tools/dev.py doctor
python3 tools/dev.py build
python3 tools/dev.py build size
python3 tools/dev.py test reflow storage management
```

`tools/dev.py` 在子进程激活专用环境、移除 Conda 路径优先级，不依赖当前终端的 IDF。构建固定传 `--preview`，使用 `build/dev/sdkconfig` 和 `build/dev/`，不复用其他目标的根配置。对照 CI 时运行 `python3 tools/dev.py build '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ci' build`。`doctor` 检查标签提交、Python、IDF 工具、宿主依赖与 sanitizer，把实际版本保存到忽略目录 `build/environment/doctor.json`。/ The launcher activates its environment in a child process and removes Conda precedence. Preview builds isolate sdkconfig under build/dev. The CI comparison command adds sdkconfig.ci. Doctor records actual versions and probe results in the ignored report.

- macOS 禁止直接使用 `/usr/bin/clang`、系统 `cc` 或系统 `gcc`。独立 CLT 编译器使用绝对路径，并在子进程设置 `DEVELOPER_DIR`、`CC`、`CXX` 和 `xcrun --show-sdk-path` 对应 SDK；只有 ASan/UBSan 编译及执行探针在合计 **10 秒**内成功才运行 C 回归。不得静默禁用 sanitizer。/ Never use system compiler entry points for macOS host regressions. Explicitly select CLT and its SDK; the combined sanitizer compile/run probe must pass within ten seconds. Never silently disable sanitizers.
- 优先用 `tools/dev.py test <suite...>`；已有已激活环境可运行 `tools/run_reader_baseline.py <suite...>`。运行器给直接调用 cc/gcc/clang 的子脚本提供同一个编译器。每套总时限默认180秒，连续 **30 秒无输出**则终止整组进程并保留日志与退出码；已有明确 macOS 运行时豁免的套件仅按其文档局部处理。/ Prefer the project test launcher; the baseline runner shares one compiler with legacy scripts, enforces separate total and silence deadlines, and retains diagnostics. Existing documented suite-specific runtime exceptions remain local.
- IDF 标签、Python、目标或 sanitizer 检查失败时，不启动全量回归、冷构建或刷机。CLI 返回的配置候选不代表构建、回归或设备验收已通过；完整 Xcode 的版本也不代表独立 CLT 已验证。/ Failed environment checks block the affected full regression, cold build or flash. Configuration candidates and Xcode version strings do not establish CLT or device acceptance.


### 首页主题备用线路 / Theme-only backup origin

默认不配置国内地址，仍只访问官网。部署纽约签名服务、国内只读节点并验证健康状态后，使用真实公网 IPv4、端口和 SEC1 未压缩 P-256 公钥（`04` 开头、130 个小写十六进制字符），分别设置 `MOGO_THEME_MIRROR_IPV4`、`MOGO_THEME_MIRROR_PORT`（默认 8080）、`MOGO_THEME_SIGNER_HEX`。本地 `menuconfig` 可直接配置；也可把同名环境变量传给 `python3 tools/theme_mirror_config.py build/theme-mirror.defaults`，在**新的**构建目录和 sdkconfig 上，将该文件作为 `sdkconfig.defaults` 之后的叠加配置。已有 sdkconfig 会覆盖 defaults。正式 OTA 构建从同名 Actions Variables 读取，勿将签名私钥放入固件、CI 或仓库；未配置不会获得备用下载能力。
The optional mirror uses public build parameters only. Use a fresh build/config when applying generated defaults. An uncalibrated device uses official HTTPS only. Test Wi-Fi and cellular on hardware before release.

## 改动入口 / Where to work

| 任务 / Task | 入口 / Entry |
| --- | --- |
| 页面行为 / Page behavior | main/apps，对应 app_desc_t / Corresponding app_desc_t |
| 新增页面 / Add a page | main/CMakeLists.txt 与 main/app/app_registry.c / Build list and registry |
| 触摸、导航、睡眠前置 / Input, navigation, sleep handoff | main/app |
| 字体选择策略、USB 存储、文件任务交还与震动 / Font policy, USB storage, file handoff and haptics | main/services |
| 书源、进度、章节、排版 / Sources, progress, chapters, layout | main/book |
| 图片尺寸、解码与缩放 / Image probing, decoding, scaling | main/image |
| 公共控件与题头 / Shared controls and headings | main/ui |
| 字体加载与缓存 / Font loading and caches | main/font |
| 板级驱动 / Board support | components/board_support、device_power 及实际芯片组件 / Actual driver components |
| 显示、波形与灰阶 / Display, waveforms and gray normalization | main/display |
| 自动锁屏、密码与锁屏图缓存 / Idle lock, PIN and lock-frame cache | main/lock |
| 睡眠、唤醒与关机 / Sleep, wake and power-off | main/power |
| 设置存取与备份 / Settings storage and backup | main/settings |
| TF / 联网升级 / Card and online upgrades | main/ota |
| 时间服务与校时策略 / Time services and sync policy | main/time |
| 启动保护与恢复检查点 / Boot protection and resume checkpoints | main/boot |
| 阅读性能与资源诊断 / Reader timing and resource diagnostics | main/diagnostics |
| 平台输入适配 / Platform input adaptation | main/platform |

render 只绘图；副作用放在事件或生命周期回调。更改资源释放路径前先核对章节、字体、预绘和后台文件任务的所有权。具体契约见 AGENTS.md、app.h 和各模块头文件。
Render only paints; events/lifecycle callbacks own side effects. Check chapter, font, prefetch and background-file ownership before changing cleanup. See AGENTS.md, app.h and module headers.

## 测试与设备验证 / Tests and device acceptance

```sh
python3 tools/check_architecture.py
python3 tools/run_reader_baseline.py
```

[工具入口](../tools/README.md)列出宿主回归、资源生成和发布工具。[阅读性能文档](development/guides/READER_PERFORMANCE.md)说明诊断开关和测量方法。宿主回归保留 sanitizer；不得通过禁用检查掩盖失败。
The [tool guide](../tools/README.md) groups host tests, generators and release tools. The [reader performance guide](development/guides/READER_PERFORMANCE.md) documents diagnostic switches and measurements. Preserve host sanitizers instead of disabling checks to hide failures.

烧写前确认目标芯片、版本和生成包；使用该次构建生成的 flash_args，不手写或沿用旧板地址。设备操作应获得对应授权。构建通过、写入校验通过和用户实际验收是不同证据等级，报告时分别说明。
Before flashing, confirm the chip, version and bundle. Use that build's generated flash_args instead of handwritten or old-board addresses. Obtain the relevant device-operation authorization. Build success, flash verification and actual user acceptance are distinct evidence levels.

## Git、许可与文档 / Git, licenses and documentation

- 提交遵循[中文提交规范](COMMIT_CONVENTION.md)，不混入用户已有改动或本地配置。
  Follow the [Chinese commit convention](COMMIT_CONVENTION.md); exclude unrelated user changes and local configuration.
- 计划、调试与验收记录写入 docs/local 或忽略的构建目录。长期行为写入功能文档；用户可见变化按版本轻量记入 CHANGELOG。
  Keep plans/debug/acceptance records in docs/local or ignored build directories. Document lasting behavior in feature guides and user-visible changes briefly in CHANGELOG.
- 适用许可见根 LICENSE、CONTRIBUTING.md 与 THIRD_PARTY_NOTICES.md；保留既有授权和真实版权人，不批量更换文件头。
  See root LICENSE, CONTRIBUTING.md and THIRD_PARTY_NOTICES.md; retain existing grants and actual copyright holders without bulk header replacement.
- 旧芯片名不等于无效接口；生成表和第三方文件不要手工整理。以 AGENTS.md 的硬约束为准。
  Legacy chip names can be active APIs. Do not manually clean generated tables or third-party files; follow AGENTS.md's hard rules.
