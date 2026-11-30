# mogo 阅读（看书）逻辑梳理

> 生成时间：2026-11-30 · 基点：`36cf21a`（tag `v1.2.4`）
> 本文依据 `main/apps/app_book.c`、`main/book/` 接口注释与 ARCHITECTURE.md 静态梳理，不构成新的功能验收；2026-11-30 经用户要求入库。
> 权威契约：MOBI → `docs/development/guides/MOBI.md` · AZW3 → `AZW3.md` · 刷新 → `designs/DISPLAY_REFRESH.md` · 方向 → `READER_ORIENTATION.md` · 字典 → `READER_DICTIONARY.md` · 性能 → `READER_PERFORMANCE.md`

## 1. 分层总览

```
┌────────────────────────────────────────────────────────────┐
│ 页面层  main/apps/app_book.c（约 9355 行，单文件承载书架+阅读）│
│   视图状态机 · 面板/弹层 · 按键手势 · 生命周期 · 刷新调度      │
├────────────────────────────────────────────────────────────┤
│ 事务层  main/book/reader_*.c（从页面抽出的同步事务）          │
│   reader_open（开书） reader_chapter（换章） reader_turn（翻页）│
│   reader_reflow（重排） reader_present（呈现） reader_session  │
│   reader_prefetch（预绘） reader_selection / reader_dictionary │
├────────────────────────────────────────────────────────────┤
│ 书籍核心  main/book/                                          │
│   book_source（单实例书源 TXT/EPUB/MOBI/AZW3）                │
│   html_text（HTML→UTF-8+块表） book_layout（分页绘制引擎）     │
│   book_progress(_store)（进度） book_bookmark_store（书签）    │
│   book_shelf_*（书架） book_cover*（封面） book_excerpt（摘句）│
├────────────────────────────────────────────────────────────┤
│ 支撑  main/font/（字形缓存） main/display/（刷新意图/波形）     │
│       main/image/（插图解码） components/mobi_codec webp jpeg  │
└────────────────────────────────────────────────────────────┘
```

设计特点：**页面持有状态与调度，事务层只做同步、可回滚的单次操作**。`reader_*` 模块普遍以"回调借用 + 调用方保持资源稳定"的接口风格写作，头文件注释明确写了冻结边界（不绘制、不导航、不隐式改位置）。

## 2. 会话与核心数据结构

| 结构 | 文件 | 内容 |
| --- | --- | --- |
| `reader_session_t` | `reader_session.h` | 单 UI 会话：`reader_book_t`（路径/书名/章题/文件尺寸）+ 会话独占章节 `html_text_t` + `reader_position_t`（chapter, page）+ `layout_owned`。**单实例书源同时只允许一个会话拥有**；位置只在加载/重排成功后由 UI 提交，章节交接不隐式改位置 |
| `book_source` | `book_source.h` | 单实例书源，`book_open/close`、`book_chapter_count`、目录映射（EPUB spine / MOBI 固定分段 / AZW3 KF8 骨架 / TXT 章或 Part）、`book_chapter_load(_blocks)` 加载 PSRAM UTF-8（调用方释放） |
| `html_text_t` | `html_text.h` | 章节 HTML 解析产物：PSRAM UTF-8 文本 + 块表 `blk_t`（标题/章首/对齐/缩进/段距/图片序号）+ 字体 run 表 `html_run_t` + 内链 + 图片表。冻结：不加载网络资源、不执行脚本，CSS 只解释有界阅读子集 |
| `book_layout` | `book_layout.h` | 单实例分页引擎：`book_layout_build(_blocks)` 借用文本分页（>4096 页失败），行距/段距/字距(-15..+15px)/首行缩进(0..3em)/阅读线/插图显隐开关；`book_layout_link_at` 供内链命中；预绘页直接上屏时 `book_layout_adopt_page` 接管命中表 |
| `book_progress_t` | `book_progress.h` | 进度记录：file_size + chapter + **章节内 UTF-8 字节偏移** + 字号 + 全书百分比 + 持久序号。按路径存储，**文件大小不同不恢复** |

关键设计：**页码不持久化**。进度保存的是 `(chapter, byte_off)`，开书/换字号/改边距后按字节锚点在**新布局**中重新定位页码，所以"进度"与"排版参数"解耦。

## 3. 开书流程（`reader_open_run`）

同步事务，页面已校验路径与文件尺寸。五个结果状态：

```
READY / RESERVE_OLD / RESERVE_NEW / SOURCE_FAILED / CONTENT_FAILED
```

时序（页面回调穿插其间）：

1. **reserve(旧路径)** —— 幂等预留旧书的待保存进度槽；失败 → `RESERVE_OLD`，保留旧书不动。
2. **replace()** —— 保存旧进度 → 释放旧书 → 激活阅读字体（显隐沿用当前状态栏/页眉/页脚设置）。
3. **reserve(新路径)** —— 第二次预留（同书重开时 replace 可能清掉首次预留，故两次不可合并）；失败 → `RESERVE_NEW`。
4. `book_open` 打开书源；失败 → `SOURCE_FAILED`（调用方清理预留、提示并恢复系统字体，**不回滚到旧书**）。
5. **describe(path)** —— 应用书内嵌入字体（仅 EPUB）、填写路径与书名。
6. **pending_restore + load(chapter, offset)** —— 优先恢复"脏进度"（内存中未落盘的记录，按尺寸匹配），再走 `book_progress_load`；按进度加载目标章与字节锚点，跳过隐藏插图页。
7. 失败 → `close()` 交还书源/布局/图片/字体（可重复调用）→ `CONTENT_FAILED`；成功 → `READY`，页面提交阅读 UI。

入口来源：书架打开、`app_book_request_open[_from_home]`（首页/深睡恢复/传书页跨页请求）、恢复续读 `app_book_request_resume`。

## 4. 章节加载与排版

- 目录/翻页选定目标后：`reader_chapter_read()` 同步读候选章（解析 HTML→块表+run 表+链接，发生在**获取绘制锁与交还预绘之前**），产出 `reader_chapter_t`（含题头文本、横排题头带高、锚点偏移）。
- 页面随后持锁、交还预绘、应用候选题头与图片尺寸回调，再调 `reader_chapter_apply_locked()`：内部经 `reader_session_build_layout()` 调 `book_layout` 构建新布局。
- 结果三态：`APPLIED`（会话 adopt 新章、释放旧章）/ `RESTORED`（候选失败，按"图片上下文→候选释放→题头几何→旧布局"顺序回滚）/ `LOST_LAYOUT`（新旧布局均不可用，页面回退书架/TOC）。
- 位置、页面借用、图片缓存与解锁顺序仍由页面处理；**摘句（book_excerpt）只在正文显示成功后**借用已显示范围，章节解析与绘制不做 IO。

## 5. 翻页流程（`turn_page` → `reader_turn_move`）

页面函数 `turn_page(ctx, dir)` 的主干（app_book.c:5941）：

1. 登记用户活动（重置自动休眠；音量键/上键/BLE 翻页器不经过触摸帧，只有这里登记）。
2. 有字典选区先收起；`reader_turn_move(position, dir, pages, chapters, ops)` 纯计算：同章只改页码；**跨章先保存（当前用 NULL 延后合并落盘）再同步加载目标章**（`reader_turn_load` 回调走第 4 节的换章事务）。结果：`MOVED` / `EDGE`（整书边界，只剩收起工具栏）/ `LOAD_FAILED`（页面回退 TOC 或书架）。
3. 跳过隐藏插图页 → `reader_turn_chrome()`（本次翻页只收起工具栏/滑块等覆盖层）。
4. 统计：翻页计数、水波纹/全刷周期（`reader_full_pages` 达到设定页数本轮全刷）、手账 `app_reading_journal_record`、票根统计。
5. `paint_reading(ctx, MODE_GL16)` 绘制（预绘未命中也用 GL16），组 `reader_turn_frame_t`（前帧是否纯文字/可差分、目标页有无插图、有无阅读背景、换章…），`reader_turn_effects()` 判定翻页许可（`text` 差分 / `water` 水波纹 / `footer_strong` 换章页脚 GL16）。
6. 呈现走第 7 节 `reader_present_output`。

跨章翻页不再在加载前阻塞写盘，成功换章后标脏交给空闲窗口合并落盘（v1.2.2 起"连续翻页不打断保存，停翻后合并"）。

## 6. 预绘（`reader_prefetch`）

后台任务预画下一页，UI 空闲时逐行接力：

- 绘制锁 `reader_prefetch_lock/try_lock/unlock` 串行化借用布局与字体的绘制；首次启动前无需锁。
- `reader_prefetch_start(page+1, body, px, frame_bytes)` 由 UI 批准后启动，**必须与同次同步推屏后的 `end` 配对**；end 返回前布局/字体/几何/章节不可替换。
- `reader_prefetch_frame(page)` 借同代次完整帧；未命中可 `resume()` 续画部分目标；UI 空闲时 `work_idle()` 最多补画 8 行或 4ms。
- 生命周期收口：`invalidate`（清目标）、`discard`（释放帧缓存）、`trim`（UI 安全边界无等待驱逐——内存压力清理走这条）、`release`（离开阅读后回收，可重复调用）。
- 帧容量固定来自 S31 帧尺寸；预绘资源已纳入 `memory_manager` 分池准入（见 designs/MEMORY_MANAGEMENT.md）。

## 7. 呈现（`reader_present_output`）

页面组一个布尔密集的 `reader_present_request_t`（AREA/PAGE/FULL 三档 + 局部模式 + 各带区矩形：正文/状态/页脚/工具栏/整屏 + 水波纹方向 + 插图灰阶保护 + 周期清理 + 提示收起归一…），事务层**只选择原有显示出口**借用 hl 真实前后帧推屏。欠载恢复、性能收尾和预绘交还仍由调用方按原顺序执行。返回值带 `tools_band / status_updated / footer_updated` 供页面记账（如页脚 pending 重试）。刷新波形与失败恢复契约见 `designs/DISPLAY_REFRESH.md`。

## 8. 重排（`reader_reflow`）

排版滑杆（字号/边距/行距/段距/字距/缩进）、书内样式开关、状态栏显隐、隐藏插图、横竖屏切换都收敛为 `reader_reflow_*` 事务：

- 统一模式：**锁 → 记锚点（当前页字节偏移）→ 交还预绘 → 写设置 → 重建布局 → 成功才持久化并保存进度；失败恢复旧设置+旧布局**。
- `reader_reflow_layout`（字号/四边距/行段距）、`_typography`（字距）、`_indent`（缩进）与按 kind 的显隐类事务（0 状态栏、1 隐藏图片、2 竖排、3 书内样式）。
- 页码不存，重排按**文字锚点**在新布局中定位，不跨过未读段落。
- 「书内样式」是默认开启的全局偏好（settings 持 NVS + v35 备份尾块）；`book_layout` 在测量与绘制共用路径忽略书内字体段/对齐/段边距/整行空白，不改解析数据与源偏移。
- 信息栏显隐：`app_book` 统一算 `body_rect`（上下 9px 基础间距 + 用户边距），排版、分页、预绘、触摸共用；无独立全屏模式。

## 9. 进度与书签持久化

- **待保存链** `s_pending`（PSRAM 链表）：开书时 reserve 路径槽位；`save_progress()` 把当前 `(chapter, byte_off, px, pct)` 写入槽并比对去重，成功落盘清脏；`book_progress_watch` 让 HTTP（传书）可使槽失效（防止 USB/网页并发写）。锁屏前 `on_before_lock`、离页、换章即时保存，翻页期间合并。
- **存储**：`book_progress_store` 内部 FAT 分桶（文件名不含用户路径，RPB 字节可迁移）；NVS 只留最近序号与上次路径。书架空闲时**有界迁移**旧 NVS 记录，校验成功才删旧键；备份经 `book_history_backup` 汇合两处。旧格式冻结：文件大小不匹配不恢复。
- **书签**：TF 卡书签文件由 `book_bookmark_store` 持有，内置书签在 NVS；同一历史流导出。书签保存/取消当前位置（工具栏「书签」）。

## 10. 输入与页面内路由

- `app_book` 是 `owns_keys` 页面：菜单关闭时接管三键；阅读正文四键（中/左/右/上）各有单击/双击/长按独立绑定（同键绑定双击才等 340ms；盖板三键长按 500ms、上键长按 1s，长按不补发单击）。默认左/中/右 = 上一页/工具栏/下一页。
- 触摸：正文九宫格 `book_reader_input.h`（左右留白映射到相邻正文边缘；九格自定义动作抬起即提交）；底部上滑固定呼出工具栏；横滑翻页（非边缘），边缘内滑回首页；顶边轻点可与收起的快捷栏共享（仅无页眉九宫格正文）。
- 电源键：开启「电源键翻页」后短按翻下一页、长按锁屏。
- 禁触：`screen_touch_disabled` 纯查询按当前可见画面声明（只在正文及其弹层禁触，保留底部三键）。
- BLE 翻页器：`components/ble_page_turner`，`ble_pt_pop_key/raw` 进事件队列，翻页处登记活动。
- 晃动翻页：SC7A20H 采样与重力旋转共用；`reader_orientation` 只判稳定重力，`display_orientation` 映射显示方向及触点；四向重排走 reflow 事务，系统菜单/锁屏/目录/设置暂用竖屏。

## 11. 视图状态机与书架

`book_view_t`：`SHELF / READING / TOC / MANAGE / BULK / IMPORT / SEARCH / EDIT / CATEGORIES`（app_book.c:321）。书架与阅读是**同一页面控制器的不同视图**，`set_reader_view()` 切换；阅读面板再分 `READER_PANEL_*`（工具栏、字体/排版/字重/标尺、选字体、统计、书签…）。

- 书架数据：`book_shelf_scan` 枚举 TF `books/` 一级目录 → `book_shelf_category_state` 从路径推导分类 → `book_shelf_model` 纯内存筛选/排序/多选（无 IO 无绘制）→ 页面绘制。
- 分类操作：`book_category_ui` 只发命令，`app_book` 核实 TF 身份/USB 占用；`book_folder_plan` 先出整批计划（含阅读数据冲突），确认时重算比对预览；删除只把安全直系书移回根目录再 `rmdir`。`.mogo-category-op` 日志先于改名落盘，可断点重试。
- 封面：`book_shelf_covers` 独占像素与任务代次，复用全局 `book_cover_jobs` 单队列；只有成功整页/批输出才确认"已显示"。
- 目录（TOC）：`main/apps/book_toc.c` 独立页面，7 行/页，支持进度百分比跳转（`BOOK_TOC_JUMP_*` 命中码）。
- 离线搜索：`components/book_search`（拼音/首字母/英文）。
- 长按查词：`reader_selection`（临时选区）→ `reader_dictionary`（复制查询、串行只读 TF 任务）→ `book_dictionary`（有界解析 .mgdict）→ `ui_reader_dictionary` 画卡片（释义用阅读字体）。字典契约见 READER_DICTIONARY.md。
- 脚注：EPUB 脚注与 MOBI/AZW3 跨分段脚注在 `app_book.c` 的「脚注 / Footnotes」区块弹层展开。

## 12. 阅读周边

- **阅读手账**：只在成功开书、成功翻页、有效计时后记 `app_reading_journal_record`；`track_ticket_stats_impl` 的有效阅读采样口径 = 相邻采样间隔 ≤5s 且最近活动 ≤5min 且工具栏未开，满足则把 elapsed 逐样记入手账，否则只 poll；锁屏与离页尝试保存（`on_before_lock`/`on_exit`）。
- **票根/锁屏联动**：`book_ticket_record` 记时长与翻页数，累计 ≥30s 才 `flush_ticket_stats` 结算入账，锁屏票根借用。
- **摘句**：`book_excerpt` 在正文成功显示后同步借用已显示范围选句，每前进 4 页尝试换句，进度保存交替写两份带校验 TF 缓存。
- **阅读背景**：`ui_reader_background` 持唯一内存成品与 TF 四方向槽，事件准备时读取/重建，绘制只混合成品；`normalize_hold_gray()` 按当前可见画面判断（只有背景+正文时为 true），供快捷栏归一与呈现共用。
- **字体**：阅读字体在开书 replace 时激活；EPUB 书内字体经 `html_font_map` 解析到字体槽，未装载槽自动回退系统字体；失卡时主循环回退字体并重绘。

## 13. 生命周期红线（页面契约）

- `render()` 纯绘制：禁 I2C 写、蜂鸣、睡眠、改设置（app_desc_t 核心红线）。
- 副作用回调：`on_enter`（进入复位书架状态/应用排版开关）、`on_exit`（`save_progress` → `free_book`：票根摘句 flush→字典取消→手账 flush→翻页器 release→预绘 discard→布局/章节释放→关书源→恢复竖屏与系统字体 → `reader_prefetch_release`）、`on_before_lock`（锁屏前保存进度）、`on_lock_persist`、`on_media_lost`（不画屏不重挂载，先停文件消费者）、`on_media_ready`、`on_gesture/on_key/on_key_long`。
- 快捷栏刷新/锁屏顺序：先提交待保存前光 → 收起快捷层恢复底页 → 刷新推屏 / 交回主循环保存阅读状态进锁页。
- 开书事务与深睡恢复检查点在 `main/boot/`；解锁/恢复/阅读返回主页请求整屏 GC16 由显示层持有、成功输出后消费。

## 14. 验证入口

- 宿主回归：`python3 tools/run_reader_baseline.py`（真实模块+宿主替身，ASan/UBSan）；`tools/book_epub_host_test.c`、`book_kf8_host_test.c`、`app_loop_host_test.c` 等是阅读主链的替身测试。
- 结构检查：`python3 tools/check_architecture.py`。
- 构建 ≠ 验收：MOBI/AZW3/字典等大量功能当前为"宿主已验证、实机显示与 TF 冷热恢复待验收"，逐条以 `docs/development/FEATURES.md` 的证据日期为准。

## 15. 阅读算法复查（2026-11-30，09aad88）

| 路径 | 实测与影响 | 修复验收建议 |
| --- | --- | --- |
| 进度滑杆 → `toc_nav_for_target` | 当前章锚点依目录顺序为 `[200, 20]`，预览偏移 50，函数返回第一个条目。首次遇到偏移 200 时 `best` 为空，未来条目被保留，随后偏移 20 无法替换它。预览会显示错误小节。 | 单独保存回退候选，只在没有有效前驱时使用。覆盖有序、乱序、重复偏移及首个锚点之前。 |
| 带书内字体的分页 → `line_runs_build` | 每行从段首扫描字体区段。1,024 个区段、每行 4 个区段，构建 256 行共访问 131,839 次。段尾行反复检查此前的全部区段。 | 二分定位覆盖行首的区段，顺序复制与本行相交的区段。逐行比较字体区段、断行和分页锚点。 |
| 混合字体绘制 → `line_run_push` | 单行传入 65 个交替字体区段时仅输出 64 个，最后记录的偏移是 63。绘制表丢失第 65 次选择，测量仍按原区段选择字体。当前复现到行区段表，实屏效果待测。 | 覆盖 63、64、65 个区段，核对末字字体和字形位置，并验证内存不足路径。 |
| 连续更新滑杆 → `toc_jump_update_preview` | 通用目录回退查询每次全扫描。1,000 条目录、50 个预览位置共访问 50,000 条。当前 TXT 章节走专用查找时可避开此路径。 | 按章及偏移建立有序索引，保留原目录下标。用顺序、回跳和乱序输入核对标题与比较次数。 |

计数来自独立 CLT 配合 ASan/UBSan 编译的宿主夹具。夹具从当前源码提取对应函数，替换目录数据和字体就绪查询。现有 `turn`、`chapter`、`reflow`、`font_runs`、`toc_progress_jump` 五组回归通过。设备耗时、输入延迟及实屏字体仍需硬件测量。

上述记录保留 `09aad88` 的复现基线；对应目录前驱索引、行区段二分与动态容量修复已落实。现行行为和验证入口见 [阅读性能](../development/guides/READER_PERFORMANCE.md#目录字体与插图边界--navigation-font-and-illustration-boundaries)，不将历史扫描结果视为当前未修复问题。
