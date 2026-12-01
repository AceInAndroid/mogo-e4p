# 阅读标注与听书 / Reader annotations and narration

## 标注与笔记 / Annotations and notes

长按正文，拖动两端手柄选择文字。松手后可划线、写笔记、查词或从选区开始听书。划线可选实线、波浪线或浅灰底纹。点已有标注可以修改或删除。打开「目录 → 笔记」可以按章查看，点条目会跳回正文并短暂标出原文。

Hold a passage and drag the handles to select text. Release to underline, write a note, look up a word or start narration there. Choose a straight line, wavy line or light gray highlight. Tap an existing annotation to edit or remove it. In **Contents → Notes**, tap an entry to return to its highlighted passage.

「导出 MD」将本书摘录和笔记写入 TF 卡的 `notes` 目录。长选区最多 512 字节，保存的摘录最多 256 字节，单条笔记最多 1,024 字节。每本书最多 512 条，且受 56 KiB 文件上限约束。设备端分类移动、文件页及传书网页的改名会迁移标注。若改名已落盘但侧车写入失败，卡上的意图日志会保留，下一次重放可继续迁移。汇总手账的路径迁移仍由书架分类入口处理。

**Export MD** writes excerpts and notes to the card's `notes` directory. Selections allow 512 bytes, saved excerpts 256 bytes and individual notes 1,024 bytes. A book has a limit of 512 records and 56 KiB. Shelf category moves and renames in Files and web transfer carry the annotations. If the rename succeeds and a sidecar write fails, the card keeps an intent record for replay. Use the shelf category workflow to carry monthly journal identity.

## 在线听书 / Online narration

1. 用浏览器连进设备的 Wi-Fi 传书网页，打开「AI 听书」。填写语音接口的 HTTPS 基地址、模型、音色和接口要求的 API Key。接口需兼容 `/v1/audio/speech` 并返回 `audio/mpeg`。保存后可退出传书。
2. 打开书籍，从顶部或底部「听书」进入。也可在「阅读设置 → 操作 → AI 听书」打开控制面板。界面提供播放、上一句、下一句、语速、音色、输出和定时关闭。
3. 默认使用机身扬声器。在「设置 → 蓝牙 → 听书耳机」搜索并连接耳机，可保存默认输出。侧键可调播放音量，短按电源键停止播放并锁屏。「切回本机」让 BH1098G 返回本机输出模式。设置页显示本次操作确认结果。

1. Open **AI narration** in the device's Wi-Fi transfer page. Enter the speech service's HTTPS base URL, model, voice and API key if required. The service must support `/v1/audio/speech` and return `audio/mpeg`. Save the settings and exit transfer.
2. Open a book and select **Narration** from either toolbar. **Reader settings → Input → AI narration** also opens the controls. Use them to play, change sentences, adjust speed or voice, switch output or set a timer.
3. The device speaker is the initial default. Under **Settings → Bluetooth → Narration headset**, scan, connect and save the default output. The side keys adjust playback volume. A short power-key press stops narration and locks the device. **Use speaker** returns the BH1098G to local output. The page shows the result of the current settings operation.

听书时设备会把正在朗读或预取的句子发送给配置的语音服务。内置 BLE 翻页器占用网络所需资源时，先按设备提示暂停翻页器。蓝牙耳机由独立的 BH1098G 提供。

Narration sends the current and prefetched passages to the configured speech service. Follow the device prompt to pause a built-in BLE page turner if it blocks network access. The separate BH1098G handles the headset.
