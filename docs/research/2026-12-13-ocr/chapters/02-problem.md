## 2. 问题与约束

### 2.1 要解决的是什么

KVMux 通过 USB 采集卡看到的是目标机的视频画面，画面里的文字在本机上不能选中，也不能复制。常见的需求有：抄下 BIOS 里的一串序列号，复制终端里的报错，或者把远端浏览器里渲染好的 Markdown 文档、带标题和表格的网页搬回本机。

前两种只要求纯文本，难点在于字符必须准确。后两种要的是 Markdown，也就是标题层级、列表、表格、代码块和段落顺序都要恢复出来。两者的技术难度差距很大。纯文本只需要“文字识别”：检测文本行，再逐行识别字符。Markdown 还需要“版面分析”：判断每块区域是标题、正文、表格还是代码，确定阅读顺序，再把表格还原成行列结构。第 3 章会说明，这一步决定了哪些方案能用。

### 2.2 KVMux 已经有的东西

输入这一端，KVMux 基本已经做好了 [@kvmux-integration]。`commit_region`（`src/app/ui_state.hpp:590`）把用户在预览画面上的拖选换算成源视频帧像素坐标 `FrameCrop`，选区产生的鼠标事件不会进入 `InputRouter`，所以框选不会点到目标机。`Recording` 是后台的媒体 worker，`snapshot(frame, crop)` 在 worker 线程上裁剪、编码、写文件。`start_scroll` 到 `finish_scroll` 这组接口把用户滚动时的多帧画面拼成一张长图，并且有像素和字节上限。对“把一整页网页转成 Markdown”这类需求来说，滚动长图正好可以当作输入。

现有输出是 JPEG。编码器是 FFmpeg MJPEG，像素格式为 `AV_PIX_FMT_YUVJ420P`，色度做了 4:2:0 子采样（`src/app/recording.cpp:222-250`）。彩色小字（比如语法高亮的代码、网页链接）在 4:2:0 下边缘会发虚，对 OCR 不利。这一点是推断，没有实测。vendored 的 SDL 3.4.16 提供 `SDL_SavePNG`，换成无损 PNG 不需要新增依赖。

### 2.3 设计约束

下面几条来自 `AGENTS.md` 和 `docs/design/kvm-technical-design-v1.md`，它们限定了 OCR 能放在哪里 [@kvmux-integration]：

- 可替换的接口只有 `CaptureSource` 和 `ControlSink`。如果再抽象出一个 `OcrEngine` 接口，背后挂几种实现，就违反了这一条。
- UI 线程不能等待采集或串口事务。OCR 耗时从几百毫秒到几十秒不等，同样不能放在主线程上。
- 日志不能记录输入文本、截图和视频（设计 §11）。OCR 识别出的文本和中间产生的图片都属于这一类。
- 大型运行库（例如 FFmpeg）通过 CMake 发现，不 vendor 进仓库。ONNX Runtime、PaddlePaddle 都属于这一类，而 Python 环境根本没法这样管理。
- 设计文档首版把“剪贴板同步”列为不做的功能（§1）。把 OCR 结果单向写进本机剪贴板不算同步，但仍然需要像中文粘贴那样，补一条带日期的范围决定。
