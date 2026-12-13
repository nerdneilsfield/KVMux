# KVMux 接入 OCR 的方案研究：把远端屏幕区域识别成 Markdown

2026-12-13 · 决策报告

读者是 KVMux 的维护者。要回答的问题是：KVMux 要不要接入 OCR，以什么形态接入，才能把远端屏幕上的一块区域（包括滚动长截图）识别成纯文本或 Markdown，写进本机剪贴板。识别对象包括终端、BIOS、代码、渲染后的 Markdown 页和有格式的网页。本报告不讨论模型训练和微调、云 OCR 的商业比较、手写体，以及视频流上的实时 OCR。

资料来源：PaddleOCR、Tesseract、ONNX Runtime、RapidOCR、MinerU 等项目的官方文档、模型卡和 GitHub 仓库；Microsoft Learn 和 Apple Developer 文档；OmniDocBench、PureDocBench、WebUIBench、ScreenParse 四个基准；JSON-RPC 2.0 规范和相关库的发布记录；以及 KVMux 仓库本身。每个来源单独做了笔记，放在 `notes/` 目录，对比矩阵在 `matrix.md`。外部页面都是通过网页抓取工具读到的摘要或部分页面，没有逐字读完全文。其中几条关键事实由主线程逐字核对过：PaddleOCR-VL-1.8 的发布日期、CHAOS-Bench 和 OmniDocBench 的分数、吞吐数字、官方 GGUF 的文件和大小，以及 Windows.Media.Ocr 的打包要求。所有模型都没有在本机实际运行过。


## 1. 结论与建议

建议 KVMux 不在进程内集成任何 OCR 引擎。用户框选一块区域（或滚动截出一张长图）后，KVMux 把它存成无损 PNG，在后台调用一条用户配置的外部命令，把命令输出的 Markdown 读回来写进本机剪贴板。外部命令默认用 PaddleOCR-VL-1.8 的 `paddleocr doc_parser`；只有 CPU 的机器换成 PP-StructureV3。哪个引擎做默认，等自建的屏幕截图小样本测完再定，因为现有公开基准都没有覆盖屏幕截图。

做出这个建议有三条理由。

第一，能直接输出 Markdown 的开源方案都是 Python pipeline，没有一个以 C++ 库的形态发布。这些方案包括 PaddleOCR-VL、PP-StructureV3、MinerU、Docling 和 Marker，它们都是先检测版面，再识别各个区域 [1][2][3][4][5]。能放进 C++ 进程的引擎，包括 Tesseract、RapidOcrOnnx、Windows 和 macOS 的系统 OCR，都只输出“文本行加包围盒” [6][7][8][9]。要在 C++ 里得到 Markdown，就得自己实现版面分析、表格识别和阅读顺序，相当于重写一遍 PP-StructureV3。

第二，系统 OCR 没法用同一套代码覆盖三个平台。Linux 上找不到系统级 OCR 接口 [10]。微软文档写明，Windows.Media.Ocr 只支持带 package identity 的桌面应用，也就是从 MSIX 包安装运行的程序，而 KVMux 现在不是这样打包的 [8]。Windows 上新的 TextRecognizer 只能跑在带 NPU 的 Copilot+ PC 上 [11]。

第三，外部进程正好符合 KVMux 已有的约束。AGENTS.md 规定可替换接口只有 `CaptureSource` 和 `ControlSink`，大型运行库只通过 CMake 发现，不 vendor 进仓库，UI 也不能等待耗时操作。把 OCR 当成一条外部命令处理，KVMux 不新增接口，不新增依赖，也不新增线程模型。启动子进程和写剪贴板，分别用 vendored SDL 3.4.16 自带的 `SDL_CreateProcess` 和 `SDL_SetClipboardText` 就够了 [12]。

PaddleOCR-VL-1.8 和 PP-StructureV3 之间，部署成本的差别比准确率的差别更确定。PaddleOCR-VL-1.8 自报在 OmniDocBench v1.6 上总分 97.44，基准维护方的榜单上也是 97.43。代价是它需要一个 VLM 服务：在 NVIDIA 卡上用 vLLM，在 Apple Silicon 上用 MLX-VLM，只有 CPU 时用 llama.cpp 或 PaddlePaddle。官方 GGUF 是 BF16 格式，模型和 mmproj 两个文件加起来约 1.8 GB [1]。PP-StructureV3 用几个小模型串联，可以只用 CPU 运行 [2]，但我没有查到它整页处理的 CPU 耗时。

这个建议有两个已知的薄弱点，第 4、7 章会展开。一是质量证据全部来自文档页。在含屏幕翻拍和压缩截图的第三方测试 PureDocBench Real 轨道上，各模型的分数大致落在 54 到 63 分之间，PaddleOCR-VL-1.6 还低于 MinerU2.5-Pro [13]。二是 VLM 会产生“看起来合理但写错了”的字符。Paddle 自己的 CHAOS-Bench 测得 1.8 的幻觉率是 63.32% [1]。所以 OCR 结果只放进本机剪贴板，交给人检查，不能自动键入目标机。

如果要自己写一个 OCR 程序给 KVMux 调用（第 6 章），建议先做成一次性 CLI，输出一个 JSON 对象。等实测发现每次启动加载模型的开销占了识别时间的大头，再换成常驻进程，在 stdin/stdout 上用一行一条消息的 JSON-RPC 通信。不建议用 HTTP：要调用远程 GPU，可以由这个 OCR 程序自己去连，KVMux 不需要知道。

## 2. 问题与约束

### 2.1 要解决的是什么

KVMux 通过 USB 采集卡看到的是目标机的视频画面，画面里的文字在本机上不能选中，也不能复制。常见的需求有：抄下 BIOS 里的一串序列号，复制终端里的报错，或者把远端浏览器里渲染好的 Markdown 文档、带标题和表格的网页搬回本机。

前两种只要求纯文本，难点在于字符必须准确。后两种要的是 Markdown，也就是标题层级、列表、表格、代码块和段落顺序都要恢复出来。两者的技术难度差距很大。纯文本只需要“文字识别”：检测文本行，再逐行识别字符。Markdown 还需要“版面分析”：判断每块区域是标题、正文、表格还是代码，确定阅读顺序，再把表格还原成行列结构。第 3 章会说明，这一步决定了哪些方案能用。

### 2.2 KVMux 已经有的东西

输入这一端，KVMux 基本已经做好了 [12]。`commit_region`（`src/app/ui_state.hpp:590`）把用户在预览画面上的拖选换算成源视频帧像素坐标 `FrameCrop`，选区产生的鼠标事件不会进入 `InputRouter`，所以框选不会点到目标机。`Recording` 是后台的媒体 worker，`snapshot(frame, crop)` 在 worker 线程上裁剪、编码、写文件。`start_scroll` 到 `finish_scroll` 这组接口把用户滚动时的多帧画面拼成一张长图，并且有像素和字节上限。对“把一整页网页转成 Markdown”这类需求来说，滚动长图正好可以当作输入。

现有输出是 JPEG。编码器是 FFmpeg MJPEG，像素格式为 `AV_PIX_FMT_YUVJ420P`，色度做了 4:2:0 子采样（`src/app/recording.cpp:222-250`）。彩色小字（比如语法高亮的代码、网页链接）在 4:2:0 下边缘会发虚，对 OCR 不利。这一点是推断，没有实测。vendored 的 SDL 3.4.16 提供 `SDL_SavePNG`，换成无损 PNG 不需要新增依赖。

### 2.3 设计约束

下面几条来自 `AGENTS.md` 和 `docs/design/kvm-technical-design-v1.md`，它们限定了 OCR 能放在哪里 [12]：

- 可替换的接口只有 `CaptureSource` 和 `ControlSink`。如果再抽象出一个 `OcrEngine` 接口，背后挂几种实现，就违反了这一条。
- UI 线程不能等待采集或串口事务。OCR 耗时从几百毫秒到几十秒不等，同样不能放在主线程上。
- 日志不能记录输入文本、截图和视频（设计 §11）。OCR 识别出的文本和中间产生的图片都属于这一类。
- 大型运行库（例如 FFmpeg）通过 CMake 发现，不 vendor 进仓库。ONNX Runtime、PaddlePaddle 都属于这一类，而 Python 环境根本没法这样管理。
- 设计文档首版把“剪贴板同步”列为不做的功能（§1）。把 OCR 结果单向写进本机剪贴板不算同步，但仍然需要像中文粘贴那样，补一条带日期的范围决定。

## 3. 三类方案及其工作方式

按“能不能输出结构”和“以什么形态交付”来分，候选方案可以归成三类：系统自带的 OCR、可以链接进 C++ 进程的 OCR 库、外部的文档解析 pipeline。前两类只能给出“文本行加包围盒”，只有第三类能给出 Markdown。

### 3.1 系统自带 OCR

Windows 上有两套系统接口。Windows.Media.Ocr 从 Windows 10 开始就有，通过 `OcrEngine.RecognizeAsync` 返回“行→词→包围盒”的结构 [8]。它有两个硬性前提。第一，要识别哪种语言，就得先装这种语言的 OCR 语言包，用户要去 Windows 设置里安装。第二，命名空间文档写明，这组 API“只支持带 package identity 的桌面应用”，也就是通过 MSIX 包安装运行的程序。未打包的程序实际能不能调用，我没有验证。另一套是较新的 Windows App SDK `TextRecognizer`，微软说它比旧接口更快、更准，但它只能跑在带 NPU 的 Copilot+ PC 上，普通 CPU 和 GPU 都不支持 [11]。

macOS 上的 Vision `VNRecognizeTextRequest` 从 10.15 开始提供，有 fast 和 accurate 两档，返回文本行和归一化的包围盒。KVMux 的 macOS 适配层本来就是 Objective-C++，可以直接调用 [9]。中文需要把 `zh-Hans` 放在语言列表的第一位，而且 Vision 不对中文做语言纠错。支持简体中文的最低系统版本，文档里没有写明，需要在目标机上调用 `supportedRecognitionLanguages` 确认。macOS 26 新增了 `RecognizeDocumentsRequest`，能识别段落、表格和列表，是系统方案里唯一能给出结构的，但它只提供 Swift 风格的 API，没有 Markdown 输出，是否支持中文也没有查到 [14]。

Linux 没有可供应用调用的系统级 OCR。常见的桌面 OCR 工具都只是 Tesseract 等引擎的前端 [10]。

所以，系统 OCR 的最好情况是在两个平台上各写一套适配代码，再给 Linux 另找一个引擎，而三者输出的仍然只有文本行。

### 3.2 进程内 OCR 库

Tesseract 5.5.5 是纯 C++ 库，依赖 Leptonica，用 Apache-2.0 许可，支持 CMake 构建。中文 fast 模型约 2.4 MB，best 模型约 12.5 MiB。输出格式有纯文本、hOCR、TSV 和 ALTO，没有 Markdown [6]。官方的质量指南说明了它在屏幕截图上的几个弱点：默认二值化在明暗不均的背景上效果差，深色主题的截图需要先反色，字太小需要先放大。终端的深色背景和细小的等宽字体正好落在这些弱点上。

另一条路是 PP-OCR 模型加 ONNX Runtime。ONNX Runtime 1.32.0 提供三个平台的预编译包，Linux x64 的压缩包约 12.8 MiB，Windows x64 约 92.5 MiB。查资料的 agent 下载并解开了 Linux 包，确认里面带有 `onnxruntimeConfig.cmake` [15]。PP-OCR 本身只做检测和识别，输出文本行和坐标。PP-OCRv6 tiny 的两个模型加起来约 6 MB，medium 约 133 MB [16]。现成的 C++ 封装是 RapidOcrOnnx，但它的最后一次功能更新是 2024 年 1 月，自带的模型还是 PP-OCRv3，依赖 OpenCV。RapidOCR 后来加上的版面分析（RapidLayout）和表格识别（RapidTable）都只有 Python 版本 [7]。

这一类方案的共同点是：可以链接进 KVMux，体积能控制在几 MB 到一百多 MB，但输出只有文本行。要拿到 Markdown，就得在 C++ 里自己根据行框的几何位置推断段落、标题、表格和代码块。

### 3.3 外部文档解析 pipeline

能输出 Markdown 的方案都采用同一种结构：先用版面检测模型把页面切成带类别的区域，确定阅读顺序，再对每个区域做文字、表格或公式识别，最后按顺序拼成 Markdown。

PP-StructureV3 用若干个小模型串联完成这些步骤：版面检测、通用 OCR，加上可选的表格、公式、印章和图表识别。整个流程不用 VLM，可以只用 CPU 运行，通过 `paddleocr pp_structurev3 -i <图片>` 调用，也可以起一个 HTTP 服务，响应里的 `markdown.text` 就是结果 [2]。官方只给出了单个模型的 CPU 耗时，测试条件是 Xeon Gold 6271C、8 线程：较大的版面检测模型 PP-DocLayout_plus-L 约 635 ms，较小的 PP-DocLayout-S 约 18.5 ms，服务端检测模型约 383 ms。整页的端到端耗时没有查到。

PaddleOCR-VL-1.8 于 2026-12-03 发布，第一步是 PP-DocLayoutV4 版面检测，它一次前向就输出区域类别、四边形框和阅读顺序。之后每个区域交给一个约 0.9B 参数的 VLM 识别。识别模型的网络结构与 1.5、1.6 相同，只更新了权重 [1]。文档强调必须使用完整 pipeline，不能只用 VLM。VLM 这一步可以由多种后端承担：

| 硬件 | 可用后端 |
|---|---|
| x64 CPU | PaddlePaddle、Transformers、llama.cpp |
| Apple Silicon | PaddlePaddle、MLX-VLM（官方只在 M4 上验证过） |
| NVIDIA GPU | vLLM、SGLang、FastDeploy（Windows 上需要 Docker） |

客户端命令是 `paddleocr doc_parser --input x.png --pipeline_version v1.8 --vl_rec_backend <后端> --vl_rec_server_url <地址>` [17]。官方提供 1.8 的 GGUF，只有 BF16 一种，主模型 935,768,736 字节，mmproj 881,770,560 字节。llama.cpp 已经合入 PaddleOCR-VL 的支持，但它只能替代 VLM 这一步，版面检测仍然在 Paddle 这一侧运行。PR 作者还提醒，这个模型只针对 `OCR:` 等少数 prompt 训练过，也不支持批量处理 [18]。

同类方案还有几个。MinerU 声明可以用“CPU 加 ONNX”运行，约需 2 GB 内存；用 llama.cpp 档位时约需 8 GB。它的许可证在 Apache 2.0 基础上加了商用门槛和署名条款 [3]。Docling 的 granite-docling 约 258M 参数，有官方 GGUF，能在 CPU 上运行，但没有公开的基准分数 [4]。dots.ocr、olmOCR 和 DeepSeek-OCR 是单个 VLM 直接输出整页结果，其中 olmOCR 需要 12 GB 以上显存的 NVIDIA 卡 [19][20][21]。

这一类方案全部要求一个 Python 环境，有的还要再起一个模型服务。它们只能以子进程或 HTTP 服务的形式接入 KVMux，无法链接进程序。

## 4. 对比

### 4.1 按 KVMux 的判据比较

| 判据 | 系统 OCR | Tesseract / PP-OCR+ORT（进程内） | PP-StructureV3（外部） | PaddleOCR-VL-1.8（外部） |
|---|---|---|---|---|
| 输出 Markdown | 否；macOS 26 能给结构，但没有 Markdown | 否 | 是 | 是 |
| 三平台同一实现 | 否；Linux 没有，Windows 需要 MSIX | 是 | 是（Python） | 是，但各平台后端不同 |
| 只用 CPU | 是 | 是 | 是 | 可以（llama.cpp 或 Paddle），速度未知 |
| 给 KVMux 新增的依赖 | 平台 SDK | Leptonica 或 ORT（+OpenCV） | 无，用户自己装 | 无，用户自己装 |
| 分发体积 | 0 | 数 MB 到一百多 MB | 用户侧 Python 环境加模型，总量未查到 | 用户侧另加 GGUF 约 1.8 GB，或 Docker 镜像约 43 GB |
| 许可证 | 系统 | Apache-2.0 / MIT | Apache-2.0 | Apache-2.0 |
| 是否守住 KVMux 约束 | 要写多套平台实现 | 要在 C++ 里自写版面推断 | 守住 | 守住 |

只看能否输出 Markdown，前两列就已经出局。后两列的区别主要在部署上，KVMux 一侧的代码几乎一样，因为对 KVMux 来说，两者都只是一条命令。

### 4.2 质量证据有多可靠

文档解析的主流基准是 OmniDocBench。它的 v1.6_full 版本共 1651 页，全部是 PDF，包括论文、教材、试卷、报纸、PPT 导出页等，不含网页截图和终端画面 [22]。在它的榜单上，PaddleOCR-VL-1.8 总分 97.43，MinerU2.5-Pro 95.75，PaddleOCR-VL 原版 94.18，Gemini 3 Pro 92.91，dots.ocr 90.77，DeepSeek-OCR 2 90.25，GPT-5.2 86.59，olmOCR 85.74。这些分数有两点要打折扣。第一，README 没有说明榜单上每一行是基准维护方复测的，还是模型作者自己提交的，而 PaddleOCR-VL-1.8 的 97.43 和 Paddle 模型卡上自报的 97.44 只差 0.01。第二，基准维护方 opendatalab 同时也是 MinerU 的作者。

更接近屏幕截图的第三方证据只有 PureDocBench。它的源页面是用 HTML/CSS 渲染出来的文档，Real 轨道里加入了手机拍摄、屏幕翻拍和“经过社交媒体压缩的截图”。在 Real 轨道上，MinerU2.5-Pro 得 62.56，MinerU2.5 得 59.15，dots.ocr 得 55.68，PaddleOCR-VL-1.6 得 54.24，各模型平均比干净图像低 11.61 分 [13]。PaddleOCR-VL-1.8 没有参加这项测试。Paddle 自己的 Real5-OmniDocBench 中，1.8 得 94.67，但那里的“屏幕”条件是对显示器拍照，和采集卡得到的无损画面不是一回事 [23]。WebUIBench 用的是真实网页截图，但只测了通用多模态大模型，没有测文档解析模型。ScreenParse 根本不评估文字转写的准确率 [13]。

终端、BIOS、代码编辑器，以及滚动拼接出来的长图，我都没有找到任何公开评测。

这些证据能支持两个判断。一是在文档页上，PaddleOCR-VL-1.8 和 MinerU2.5-Pro 属于第一梯队，可信度中等。二是它们在 KVMux 画面上的排序无法从榜单推出来，PureDocBench 上两者的排序还和 OmniDocBench 相反。KVMux 的采集卡画面没有拍照造成的畸变，比 Real 轨道的图像干净，但字号小、深色背景多、等宽字体多，这些都是文档基准里少见的特征。所以默认引擎只能靠自建的样本来定（见第 8 章）。

### 4.3 CPU 上能不能用

只有 CPU 的机器能不能用，是这两条路线之间最大的不确定项。PP-StructureV3 有单个模型的 CPU 耗时，前面提到的几个模型加起来，大致在百毫秒到一秒这个量级 [2]，但整页还要加上表格识别和后处理，我没有查到端到端的数据。PaddleOCR-VL-1.8 的官方速度只有 A100 上的吞吐，单卡并发 160 时为 4.34 页/秒 [1]。llama.cpp 在 CPU 上的速度，我没有查到一手数据。另外，有用户报告过 Apple M4 纯 CPU 运行时崩溃，以及 Windows AMD GPU 输出为空，这两个 issue 都因长期无人跟进被自动关闭，没有修复记录 [18]。CPU 速度只能在用户的机器上实测。

## 5. KVMux 侧集成

### 5.1 数据流

```mermaid
flowchart LR
  A[预览画面<br/>拖选区域 / 滚动截图] -->|FrameCrop| B[Recording worker<br/>裁剪, 写临时 PNG]
  B --> C[OCR worker<br/>SDL_CreateProcess<br/>SDL_ReadProcess]
  C -->|argv: 图片路径| D[外部命令<br/>paddleocr doc_parser / pp_structurev3]
  D -->|stdout: Markdown| C
  C -->|结果 + 退出码| E[主线程<br/>结果窗口, SDL_SetClipboardText]
  C -->|结束后| F[删除临时 PNG]
```

图 1：OCR 数据流。只有 E 在主线程上运行，B 和 C 都在后台线程上运行，D 是独立的进程。

和现有代码相比，新增的部分有四处，都不引入新接口，也不引入新依赖 [12]：

1. **输入**：复用 `commit_region` 得到的 `FrameCrop` 和滚动拼接出来的长图。OCR 不走 JPEG，改用 `SDL_SavePNG` 写一张临时 PNG。原因见 2.2 节。
2. **执行**：新增一个 OCR worker 线程，用 `SDL_CreateProcessWithProperties` 启动配置好的命令，把 PNG 路径作为参数传进去，stdin 和 stdout 接管道，stderr 设为 `SDL_PROCESS_STDIO_NULL`。`SDL_CreateProcess(args, true)` 只接管 stdin 和 stdout，stderr 默认继承 KVMux 自己的 stderr，子进程打印的内容会出现在 KVMux 的控制台上。`SDL_ReadProcess` 会一直阻塞到子进程退出，同时读走全部 stdout，所以不能在主线程上调用。头文件注释也说明，打开了管道却不去读，子进程可能因为输出缓冲区写满而永远卡住，`SDL_ReadProcess` 一次读完正好避免这个问题。同一时间只运行一个 OCR 任务，任务正在执行时，再点 OCR 按钮无效。这与 KVMux 用容量为 1 的 mailbox 的做法一致，不排队。
3. **输出**：worker 把结果交回主线程，主线程打开一个只读的结果窗口，用户确认后再调用 `SDL_SetClipboardText`。子进程退出码不为 0 时，只显示“识别失败”和退出码。stderr 已经丢弃，因为里面可能夹带识别出的文本；排查问题时，直接在终端里手动运行这条命令。
4. **配置**：在现有的 JSON 配置里只加一个字段，就是命令模板，例如 `["paddleocr","doc_parser","--input","{image}","--pipeline_version","v1.8", ...]`，按 argv 数组存，不经过 shell 拼接。这个字段为空时，不显示 OCR 入口。

`paddleocr` 的 CLI 会把结果保存成文件，也会打印到终端，但我没有查到能让它“只把 Markdown 写到 stdout”的参数 [17]。所以实际接的多半是一个十几行的包装脚本：调用 PaddleOCR 的 Python API，然后 `print(res.markdown)`。这个脚本属于用户环境，不进 KVMux 仓库，KVMux 只约定一件事：stdout 输出 UTF-8 Markdown，退出码 0 表示成功。如果你打算自己写一个 OCR 程序来代替这个脚本，接口怎么定，见第 6 章。PaddleOCR 也可以以 HTTP 服务的形式运行，响应里有 `markdown.text` 字段，但走 HTTP 需要给 KVMux 加 HTTP 客户端和 Base64 处理，所以子进程方式更省事。

### 5.2 取消和生命周期

OCR 运行时，用户可以按 Esc 取消，KVMux 退出时也要取消。两种情况都调用 `SDL_KillProcess`，再 `SDL_DestroyProcess`，然后删除临时 PNG。OCR 不碰 `InputRouter` 和 `ControlSink`，所以不需要接入公共的释放路径，焦点丢失和窗口最小化也不需要取消它。

### 5.3 不做的事

- 不把 OCR 结果自动键入目标机。OCR 的输出可能有幻觉（见第 7 章），自动打字会把错误字符直接送进目标系统。
- 不加 `OcrEngine` 抽象层，也不在进程内加第二套引擎。外部命令本身就是替换点。
- 不记录识别文本，不保留中间图片，不缓存结果。

### 5.4 长图

滚动拼接的长图可能有几千像素高。PP-DocLayoutV4 和 PP-StructureV3 在超高图像上表现如何，我没有查到资料 [1]。PaddleOCR 默认只处理 PDF 的前 10 页，这条限制只针对 PDF 输入，对单张图片是否有影响，我没有查到 [17]。比较稳妥的做法是在包装脚本里把长图按固定高度、带少量重叠切成几段，逐段识别后再把 Markdown 拼起来。这个逻辑放在脚本里，不放进 KVMux，是否需要等实测再决定。

## 6. 自己写 OCR 程序时，KVMux 怎么调用它

如果不用现成的 `paddleocr` 命令加包装脚本，而是自己写一个 OCR 程序（下文暂称 `kvmux-ocr`），建议分两步。第一步先做成一次性 CLI：每次识别启动一个进程，结果以一个 JSON 对象写到 stdout。只有实测发现每次启动的开销占了识别时间的大头，才改成常驻进程，在 stdin/stdout 上跑 JSON-RPC。HTTP 不建议用。三种方式里，KVMux 这边要写的代码量差不多，差别在于常驻进程省掉了重复加载模型的时间，代价是要处理分帧、进程崩溃和 stdout 被污染这几个问题。哪种方式划算，取决于一个还没测过的数：`kvmux-ocr` 每次启动要多久。

### 6.1 三种调用方式

| | 一次性 CLI | 常驻进程 + stdio JSON-RPC | 本地 HTTP 服务 |
|---|---|---|---|
| 每次识别的额外开销 | Python 启动、导入库、加载版面模型（VLM 在本地时还要加载 VLM） | 只有第一次有 | 只有服务启动时有 |
| KVMux 侧代码 | `SDL_CreateProcessWithProperties` + `SDL_ReadProcess`，第 5 章已经覆盖 | 在 worker 线程上写请求、按行读响应、匹配 id，处理子进程崩溃 | 需要新增一个 HTTP 客户端依赖 |
| 进程归谁管 | 每次识别后自动结束 | KVMux 负责拉起和结束 | 用户自己管，KVMux 不知道服务是否在运行 |
| 取消 | 杀掉进程 | 杀掉进程，下次识别时重新拉起 | 断开连接，服务端是否停止计算取决于实现 |
| 暴露面 | 无 | 无，管道只有父进程能访问 | 监听端口，本机其他进程也能调用 |

启动开销没有现成的数据。PaddleOCR-VL 用远程 VLM 服务时，客户端 pipeline 仍然要在本地加载 PP-DocLayoutV4 [1]；PP-StructureV3 在本地要加载版面、检测、识别、表格多个模型 [2]。从这些构成推断，启动开销是秒级，但我没有测过。第 8 章的手工评测里顺便测一下就行：同一张图连续跑两次一次性 CLI，记下总耗时，再在 Python 里只计时 `predict` 这一步，两者的差就是启动开销。

### 6.2 两种方式共用的数据约定

不管采用一次性 CLI 还是 JSON-RPC，请求和结果都用同一个 JSON 结构。这样从第一步换到第二步时，只需要改传输方式。

请求参数：

```json
{"image": "/path/to/kvmux-ocr-XXXX.png", "format": "markdown"}
```

`format` 只有 `markdown` 和 `text` 两个取值。图片按文件路径传，不在 JSON 里塞 Base64。两个进程在同一台机器上，用路径可以避免 Base64 带来的约三分之一体积膨胀，也避免出现一行好几 MB 的 JSON。临时文件由 KVMux 在只有当前用户能访问的目录里创建，收到结果后立即删除。

结果：

```json
{"markdown": "...", "engine": "paddleocr-vl-1.8", "elapsed_ms": 2310}
```

第一版只放这三个字段。逐块的包围盒、置信度、批量识别、边识别边返回，这些等结果窗口真的要用时再加。其中最可能先需要的是包围盒和置信度：结果窗口可以拿它们把识别不确定的字符串标出来，应对第 7 章说的幻觉问题。

出错时，一次性 CLI 用非 0 的退出码表示，JSON-RPC 用规范预定义的错误码，-32602 表示参数错误，-32603 表示内部错误，-32000 到 -32099 由实现自定义 [24]。两种情况下，错误信息里都不能带识别出的文本，因为 KVMux 会把错误信息显示在界面上，有可能还会写进日志。

协议版本放在一个 `hello` 方法里（一次性 CLI 对应 `kvmux-ocr --version`），返回协议版本号和引擎名。KVMux 发现版本不匹配时，就不显示 OCR 入口，不做兼容处理。

### 6.3 一次性 CLI

```
kvmux-ocr recognize --image /path/x.png --format markdown
```

stdout 只输出一个 JSON 对象，退出码 0 表示成功。KVMux 一侧的做法和第 5 章完全一样，配置里那一项命令模板改成指向 `kvmux-ocr` 就行。这个模式还有一个好处：评测和排查问题时，在终端里直接运行就能看到结果，不需要 KVMux 参与。

### 6.4 常驻进程 + JSON-RPC over stdio

```
kvmux-ocr serve --stdio
```

JSON-RPC 2.0 只规定消息的结构，不规定传输方式。规范原文是 "It is transport agnostic"，所以分帧要自己约定 [24]。建议一行一条消息，也就是 NDJSON。JSON 序列化会把字符串里的换行转义成 `\n`，所以一条消息不会跨行。这比 LSP 那种 `Content-Length` 头加正文的格式简单，两边各自按行读写就够了。

生命周期和并发：

- KVMux 在用户第一次使用 OCR 时拉起进程，之后一直保留，KVMux 退出时结束它。不加空闲超时退出，等确实看到常驻进程占的内存成问题时再考虑。
- 同一时间只有一个请求在执行，和第 5 章的“容量为 1、不排队”保持一致。请求里仍然带 `id`，用来丢弃已取消请求迟到的响应。
- JSON-RPC 规范里没有取消请求的机制。即使自定义一个取消通知，Python 也没法安全地中断正在进行的推理。所以取消就是直接杀掉进程，下次识别时重新拉起，并重新付一次启动开销。不定义取消方法。
- 子进程崩溃时，当前请求按失败处理，下次请求重新拉起进程。不自动重试。

有三个具体的坑需要提前处理：

1. **stdout 被污染。** Paddle 和它依赖的库可能直接往 stdout 打印日志或进度条，这些输出会混进协议通道，让 KVMux 解析失败。服务端在启动时应该先复制一份原始的 stdout 文件描述符，协议消息只写到这份副本上，然后把 fd 1 重定向到 stderr。在 Python 里只替换 `sys.stdout` 不够，C 扩展打印的内容直接写 fd 1，挡不住。
2. **stderr 写满后阻塞。** stderr 接成管道却没人读时，缓冲区写满后子进程会卡住。KVMux 应该把子进程的 stderr 设为 `SDL_PROCESS_STDIO_NULL`。这样既不会阻塞，也满足不记录文本的要求 [12]。
3. **stdout 读取是非阻塞的。** 用 `SDL_PROCESS_STDIO_APP` 创建子进程时，SDL 给的 stdout 流是 "a non-blocking SDL_IOStream" [12]。`SDL_ReadProcess` 会等到进程结束才返回，常驻进程用不了它。OCR worker 线程需要自己循环读取：没有数据时短暂休眠，读到换行符就切出一条消息。这个循环只在 worker 线程里运行，不影响主线程。

库的选择 [25]：

- Python 服务端用 `jsonrpcserver`（PyPI 5.2.0，2026-11-06 发布）。它的 `dispatch(request_string)` 接收一个请求字符串，返回一个响应字符串，格式错误的请求和方法里抛出的异常都会转成 JSON-RPC 错误响应。它不管传输，自己写一个“按行读 stdin，调 `dispatch`，结果写回协议 fd”的循环就行。`pygls` 是完整的 language server 框架，用在这里太重。`python-lsp-jsonrpc` 自 2023 年 9 月以来没有发布新版本，而且用的是 LSP 分帧。
- C++ 客户端不引入专门的 JSON-RPC 库，用仓库里已有的 `nlohmann_json` 组装请求、解析响应。客户端只需要做两件事：拼一个带 `jsonrpc`、`method`、`params`、`id` 的对象，再从响应里取出 `result` 或 `error`。JSON-RPC 库主要省的是服务端分发的代码，客户端用不上。C++ 的 `json-rpc-cxx` 最新发布是 2024-10 的 v0.3.2，之后再没有更新，引入它省不了多少代码。

### 6.5 为什么不用 HTTP

PaddleOCR 自带 HTTP 服务，所以 HTTP 看起来像是现成的选择 [17]。但对 KVMux 来说，它要多付出三样东西：一个 HTTP 客户端依赖、一个对本机所有进程开放的端口，以及一个 KVMux 管不到的服务生命周期。HTTP 唯一的好处是能调用别的机器上的 GPU，而这件事可以放在 `kvmux-ocr` 内部完成：`kvmux-ocr` 自己作为 HTTP 客户端，去调用局域网里的 vLLM 服务或 PaddleOCR 服务，KVMux 和 `kvmux-ocr` 之间仍然走 stdio。这样“是否离开本机”这个决定完全由 `kvmux-ocr` 的配置决定，KVMux 的代码不用动。

### 6.6 程序放在哪里，用什么语言

能输出 Markdown 的 pipeline 都是 Python（第 3 章），所以 `kvmux-ocr` 用 Python 写最直接。它不进 KVMux 的 CMake 构建，也不进 KVMux 的发布包，可以单独放一个仓库，或者放在本仓库的 `tools/kvmux-ocr/` 下，自带 `pyproject.toml`。这两种放法只影响维护方式，不影响接口，由你决定。用 C++ 写 `kvmux-ocr` 只在一种情况下合理：只要纯文本，用 Tesseract 或 PP-OCR 加 ONNX Runtime 就能满足。这时它也可以继续作为独立进程，KVMux 这边的接口不用变。

## 7. 风险，以及会改变结论的证据

**字符幻觉。** VLM 识别字符时会套用它从训练数据里学到的规律，把不常见的字符串“改正”成常见的样子。Paddle 的 CHAOS-Bench 在 500 页论文里植入了 1,025 处细小的字符改动，测量模型能否照原样输出。PaddleOCR-VL-1.8 的幻觉率是 63.32%，1.6 是 83.71%，没有任何错误的页面只占 12.60% [1]。指标的具体定义我只读到这几个数字，没有读到计算方法。不过就算按最宽松的理解，序列号、哈希、IP 地址、命令参数这些字符串也正好是最容易被“改正”的那一类。应对的办法已经写进第 5 章：结果先显示，用户确认后才写进剪贴板，并且永远不自动键入目标机。实测时如果发现 PP-StructureV3 这种非 VLM 的 pipeline 在这类字符串上明显更忠实，就应该把它作为纯文本场景的默认选项。

**屏幕截图上的质量未知。** 第 4.2 节说明，这里没有直接证据。如果自建样本显示 PaddleOCR-VL-1.8 在网页和 Markdown 页上不如 MinerU2.5-Pro，只需要改配置里的命令，KVMux 的代码不用动。这也是 KVMux 只约定命令、不绑定某个引擎的主要理由。

**CPU 机器上太慢。** 如果实测 PP-StructureV3 和 llama.cpp 后端在普通笔记本上处理一屏都要几十秒，交互体验就很难接受。这时有两种做法。一是接受在局域网里的一台 GPU 机器上运行 VLM 服务，KVMux 一侧依然不需要改。二是把纯文本场景退回到进程内的 Tesseract 或 PP-OCR，让它只负责“复制一行字”这类需求，Markdown 场景继续走外部命令。第二种做法会给 KVMux 带来新的依赖和一套新的代码路径，只有在实测证明确实需要时才值得做。

**隐私边界。** 命令模板里可以写远程服务的地址，比如 `--vl_rec_server_url`，甚至可以接云端 API。这意味着屏幕上的内容可能离开本机。KVMux 不能替用户做这个决定，但需要在 OCR 入口旁边显示当前配置的命令，并在文档里写清楚：屏幕内容会交给这条命令处理。

**Windows 部署。** 在 Windows 上，vLLM、SGLang 和 FastDeploy 都只能放在 Docker 里运行，FastDeploy 的镜像约 43 GB [17][1]。Windows 用户实际可走的路只有三条：PaddlePaddle 的 CPU 推理、llama.cpp，或者连到另一台机器上的服务。llama.cpp 在 Windows AMD GPU 上曾有输出为空的报告 [18]。如果这些路都不好用，Windows 上的 OCR 就只能先标为“需要远程服务”，不能宣称本地可用。系统 OCR 不能作为退路，因为它有 MSIX 要求 [8]。

## 8. 下一步

1. **先手工评测，不改代码。** 用现有的区域截图和滚动截图功能，从真实的目标机上采集 20 到 30 张图：BIOS 页面、深色和浅色主题的终端、代码编辑器、浏览器里渲染好的 Markdown 页、带表格的网页，以及一到两张滚动长图。每张图手工写一份标准答案。然后在手头的机器上分别运行 `paddleocr doc_parser --pipeline_version v1.8`、`paddleocr pp_structurev3`，如果有余力，再加上 MinerU，记录三项：字符错误（尤其是序列号、IP 这类精确字符串）、Markdown 结构是否正确、每张图的耗时。耗时要拆成启动开销和识别本身两部分，后面选一次性 CLI 还是常驻进程（第 6 章）就看这两个数。截图目前是 JPEG，可以先用 JPEG 跑一遍。如果怀疑压缩影响了识别，再用同一画面的 PNG 对照测一次。
2. **记录范围决定。** 按中文粘贴那次的做法，在 `docs/design/kvm-technical-design-v1.md` 的范围更新里补一条带日期的决定：“OCR 结果经用户确认后单向写入本机剪贴板，引擎为用户配置的外部命令，识别文本和中间图片不写日志、不持久化。”同时在 `docs/plans/` 下写一份实现计划。
3. **实现第 5 章的四处改动。** 包括 PNG 输出、OCR worker、结果窗口加剪贴板写入，以及一个配置字段。另外提供一个示例包装脚本，放在文档里，不放进构建。

## 参考资料

1. PaddlePaddle, 「PaddleOCR-VL 使用教程 (PaddleOCR-VL.en.md)」, main 分支, https://github.com/PaddlePaddle/PaddleOCR/blob/main/docs/version3.x/pipeline_usage/PaddleOCR-VL.en.md ；「PaddleOCR VL 1.8」, https://www.paddleocr.ai/latest/en/version3.x/algorithm/PaddleOCR-VL/PaddleOCR-VL-1.8.html ；HF 模型卡 https://huggingface.co/PaddlePaddle/PaddleOCR-VL-1.8 ；GGUF 卡 https://huggingface.co/PaddlePaddle/PaddleOCR-VL-1.6-GGUF ；Apple Silicon 教程 .../pipeline_usage/PaddleOCR-VL-Apple-Silicon.en.md ；context7 /paddlepaddle/paddleocr（阅读程度：部分页面（WebFetch 经小模型摘要，使用教程只读到约 100k 字符中的部分；服务化 API 章节未读到）；笔记 `notes/paddleocr-vl-1-8-docs.md`）
2. PaddlePaddle, 「PP-StructureV3 Pipeline Usage」, https://www.paddleocr.ai/latest/en/version3.x/pipeline_usage/PP-StructureV3.html ；GitHub 同名 md（该文件只读到模型表）；Cheng Cui 等, "PaddleOCR 3.0 Technical Report", arXiv:2507.05595, 2025-07-08, https://arxiv.org/abs/2507.05595（阅读程度：部分页面（官方页前 100k + 100k 之后的服务化章节；arXiv 仅摘要页）；笔记 `notes/pp-structurev3-docs.md`）
3. opendatalab/MinerU README 与 LICENSE.md, https://github.com/opendatalab/MinerU , https://github.com/opendatalab/MinerU/blob/master/LICENSE.md（阅读程度：部分页面（摘要）；笔记 `notes/mineru.md`）
4. docling-project/docling GitHub, https://github.com/docling-project/docling ；HF ibm-granite/granite-docling-258M-GGUF 列表（阅读程度：部分页面（摘要）；笔记 `notes/docling.md`）
5. datalab-to/marker GitHub, https://github.com/datalab-to/marker（阅读程度：部分页面（摘要）；笔记 `notes/marker.md`）
6. tesseract-ocr/tesseract README https://github.com/tesseract-ocr/tesseract ；releases API https://api.github.com/repos/tesseract-ocr/tesseract/releases/latest ；tessdoc ImproveQuality https://tesseract-ocr.github.io/tessdoc/ImproveQuality.html ；Data-Files https://tesseract-ocr.github.io/tessdoc/Data-Files.html ；Compiling https://tesseract-ocr.github.io/tessdoc/Compiling.html ；Command-Line-Usage https://tesseract-ocr.github.io/tessdoc/Command-Line-Usage.html ；tessdata_fast/best contents API。2026-12-13。（阅读程度：部分页面（WebFetch 摘要式）；笔记 `notes/tesseract-5.md`）
7. RapidAI, RapidOcrOnnx README+changelog, https://github.com/RapidAI/RapidOcrOnnx ; GitHub API 仓库元数据 https://api.github.com/repos/RapidAI/RapidOcrOnnx ; RapidAI/RapidOCR README https://github.com/RapidAI/RapidOCR ; cpp/README.md ; RapidOCRDocs model_list https://rapidai.github.io/RapidOCRDocs/main/model_list/ ; RapidTable https://github.com/RapidAI/RapidTable ; RapidLayout https://github.com/RapidAI/RapidLayout ; HF SWHL/RapidOCR 文件树 API。抓取日期 2026-12-13。（阅读程度：部分页面（WebFetch 摘要式读取，非逐字全文）；笔记 `notes/rapidocr.md`）
8. Microsoft Learn, OcrEngine https://learn.microsoft.com/en-us/uwp/api/windows.media.ocr.ocrengine (updated 2025-11-21) ；OcrResult；MaxImageDimension；AvailableRecognizerLanguages；Windows.Media.Ocr Namespace https://learn.microsoft.com/en-us/uwp/api/windows.media.ocr ；Language FOD https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/features-on-demand-language-fod 。2026-12-13。（阅读程度：部分页面（API 页全文级，FOD 页）；笔记 `notes/windows-media-ocr.md`）
9. Apple Developer Documentation（通过 developer.apple.com/tutorials/data/documentation/vision/*.json 读取）：VNRecognizeTextRequest、VNRecognizeTextRequestRevision3、VNRequestTextRecognitionLevel、Recognizing Text in Images、supportedRecognitionLanguages()。2026-12-13。（阅读程度：部分页面；笔记 `notes/apple-vision-text.md`）
10. WebSearch 结果（搜索摘要，未打开页面）：Arch Wiki ocrdesktop、OCRFeeder、gImageReader、KBookOCR 等页面标题和摘要。2026-12-13。（阅读程度：仅摘要；笔记 `notes/linux-system-ocr.md`）
11. Microsoft Learn, Get started with text recognition (OCR) in the Windows App SDK, updated 2026-12-07, https://learn.microsoft.com/en-us/windows/ai/apis/text-recognition ；What are Windows AI APIs https://learn.microsoft.com/en-us/windows/ai/apis/ (updated 2026-12-07)；TextRecognizer 类 https://learn.microsoft.com/en-us/windows/windows-app-sdk/api/winrt/microsoft.windows.ai.imaging.textrecognizer (updated 2026-09-30)。（阅读程度：全文（前两页）、部分（类页）；笔记 `notes/windows-ai-text-recognizer.md`）
12. KVMux 仓库 master@af06e11：`src/app/recording.hpp`、`src/app/recording.cpp`、`src/app/ui_state.hpp`、`src/app/ui_panels.cpp`、`third_party/SDL/include/SDL3/SDL_process.h`、`third_party/SDL/include/SDL3/SDL_surface.h`、`docs/design/kvm-technical-design-v1.md`、`docs/plans/2026-09-15-scrolling-screenshot.md`、`AGENTS.md`（阅读程度：相关段落全文；笔记 `notes/kvmux-integration.md`）
13. (1) Lin et al., WebUIBench, arXiv:2506.07818, 2025-06-09, https://arxiv.org/html/2506.07818v1；(2) Gurbuz et al., ScreenParse / Complete Screen Parsing Supervision, arXiv:2602.14276v2, 2026-05-01, https://arxiv.org/html/2602.14276；(3) Li et al., PureDocBench, arXiv:2605.07492v2, 2026-09-27, https://arxiv.org/html/2605.07492；(4) PaddleOCR-VL-1.8 模型卡 Real5/Wild-OmniDocBench, https://huggingface.co/PaddlePaddle/PaddleOCR-VL-1.8（阅读程度：(1)(2)(3) 页面经摘要读取，(3) 读了约一半以上但未读全；(4) 部分页面；另有一次 WebSearch（仅摘要）提到 BigDocs-Bench Screenshot2HTML、OCRBench v2、CC-OCR（含 web 文档，但未打开，仅摘要）；笔记 `notes/screen-ocr-benchmarks.md`）
14. Apple Developer Documentation RecognizeDocumentsRequest（JSON 接口）https://developer.apple.com/tutorials/data/documentation/vision/recognizedocumentsrequest.json ；WWDC25 session 272 https://developer.apple.com/videos/play/wwdc2025/272/ 。2026-12-13。（阅读程度：部分页面（文档页 + WWDC 页）；笔记 `notes/apple-recognize-documents.md`）
15. Microsoft, onnxruntime releases v1.32.0, https://api.github.com/repos/microsoft/onnxruntime/releases/latest ；安装文档 https://onnxruntime.ai/docs/install/ ；LICENSE https://raw.githubusercontent.com/microsoft/onnxruntime/main/LICENSE ；另外本地下载 onnxruntime-linux-x64-1.32.0.tgz 并列出内容（实测）。2026-12-13。（阅读程度：部分页面；Linux tgz 做了实际下载和解包列表；笔记 `notes/onnxruntime.md`）
16. PaddlePaddle, 「General OCR Pipeline」, https://github.com/PaddlePaddle/PaddleOCR/blob/main/docs/version3.x/pipeline_usage/OCR.en.md ；「C++ General OCR Pipeline on Linux」, https://www.paddleocr.ai/latest/en/version3.x/inference_deployment/local_inference/cpp/OCR.html ；HF PaddlePaddle/PP-OCRv5_server_rec_onnx, https://huggingface.co/PaddlePaddle/PP-OCRv5_server_rec_onnx（阅读程度：部分页面（OCR.en.md 读了前 100k/116k；C++ 页全文摘要；HF 卡摘要）；C++ Windows 指南和 ONNX Runtime C++ 示例未打开；笔记 `notes/pp-ocrv5-docs.md`）
17. PaddlePaddle, 「Installation」 https://github.com/PaddlePaddle/PaddleOCR/blob/main/docs/version3.x/installation.en.md ；「PaddlePaddle Installation」 https://www.paddleocr.ai/latest/en/version3.x/paddlepaddle_installation.html ；PaddleOCR-VL.en.md ；Apple Silicon 教程 ；PP-StructureV3 / OCR 页的服务化章节（阅读程度：部分页面；笔记 `notes/paddleocr-install-serving.md`）
18. ggml-org/llama.cpp PR #18825 https://github.com/ggml-org/llama.cpp/pull/18825 ；docs/multimodal.md；HF PaddlePaddle/PaddleOCR-VL-1.8-GGUF https://huggingface.co/PaddlePaddle/PaddleOCR-VL-1.8-GGUF ；HF 搜索页；llama.cpp issues 搜索页（阅读程度：部分页面（PR、模型卡、列表页经摘要）；CPU 速度部分仅搜索摘要；笔记 `notes/llamacpp-paddleocr-vl.md`）
19. rednote-hilab/dots.ocr GitHub, https://github.com/rednote-hilab/dots.ocr ；ggml-org/dots.ocr-GGUF（HF 列表页）（阅读程度：部分页面（摘要）；笔记 `notes/dots-ocr.md`）
20. allenai/olmocr GitHub, https://github.com/allenai/olmocr（阅读程度：部分页面（摘要）；笔记 `notes/olmocr.md`）
21. deepseek-ai/DeepSeek-OCR GitHub, https://github.com/deepseek-ai/DeepSeek-OCR ；HF 列表 ggml-org/DeepSeek-OCR-GGUF（阅读程度：部分页面（摘要）；笔记 `notes/deepseek-ocr.md`）
22. opendatalab, OmniDocBench GitHub README（含 changelog 与 v1.6_full 榜单）, 抓取于 2026-12-13, https://github.com/opendatalab/OmniDocBench（阅读程度：部分页面（README 经 WebFetch 摘要，未读论文原文）；笔记 `notes/omnidocbench.md`）
23. PaddlePaddle, PaddleOCR GitHub README 与 HF 模型卡 PaddleOCR-VL-1.8, 2026-12-03 发布, https://github.com/PaddlePaddle/PaddleOCR , https://huggingface.co/PaddlePaddle/PaddleOCR-VL-1.8（阅读程度：部分页面（WebFetch 摘要），未读技术报告全文；笔记 `notes/paddleocr-vl.md`）
24. JSON-RPC Working Group, "JSON-RPC 2.0 Specification", https://www.jsonrpc.org/specification （2026-12-13 抓取）（阅读程度：部分页面（逐字核对了下列段落）；笔记 `notes/jsonrpc-spec.md`）
25. PyPI JSON API：jsonrpcserver、python-lsp-jsonrpc、pygls（https://pypi.org/pypi/<name>/json）；context7 /bensynapse/jsonrpcserver 文档；GitHub API jsonrpcx/json-rpc-cxx（https://api.github.com/repos/jsonrpcx/json-rpc-cxx）；本仓库 `third_party/nlohmann_json`。2026-12-13 查询。（阅读程度：元数据 + 文档片段；笔记 `notes/jsonrpc-libs.md`）
