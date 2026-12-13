## 1. 结论与建议

建议 KVMux 不在进程内集成任何 OCR 引擎。用户框选一块区域（或滚动截出一张长图）后，KVMux 把它存成无损 PNG，在后台调用一条用户配置的外部命令，把命令输出的 Markdown 读回来写进本机剪贴板。外部命令默认用 PaddleOCR-VL-1.8 的 `paddleocr doc_parser`；只有 CPU 的机器换成 PP-StructureV3。哪个引擎做默认，等自建的屏幕截图小样本测完再定，因为现有公开基准都没有覆盖屏幕截图。

做出这个建议有三条理由。

第一，能直接输出 Markdown 的开源方案都是 Python pipeline，没有一个以 C++ 库的形态发布。这些方案包括 PaddleOCR-VL、PP-StructureV3、MinerU、Docling 和 Marker，它们都是先检测版面，再识别各个区域 [@paddleocr-vl-1-8-docs; @pp-structurev3-docs; @mineru; @docling; @marker]。能放进 C++ 进程的引擎，包括 Tesseract、RapidOcrOnnx、Windows 和 macOS 的系统 OCR，都只输出“文本行加包围盒” [@tesseract-5; @rapidocr; @windows-media-ocr; @apple-vision-text]。要在 C++ 里得到 Markdown，就得自己实现版面分析、表格识别和阅读顺序，相当于重写一遍 PP-StructureV3。

第二，系统 OCR 没法用同一套代码覆盖三个平台。Linux 上找不到系统级 OCR 接口 [@linux-system-ocr]。微软文档写明，Windows.Media.Ocr 只支持带 package identity 的桌面应用，也就是从 MSIX 包安装运行的程序，而 KVMux 现在不是这样打包的 [@windows-media-ocr]。Windows 上新的 TextRecognizer 只能跑在带 NPU 的 Copilot+ PC 上 [@windows-ai-text-recognizer]。

第三，外部进程正好符合 KVMux 已有的约束。AGENTS.md 规定可替换接口只有 `CaptureSource` 和 `ControlSink`，大型运行库只通过 CMake 发现，不 vendor 进仓库，UI 也不能等待耗时操作。把 OCR 当成一条外部命令处理，KVMux 不新增接口，不新增依赖，也不新增线程模型。启动子进程和写剪贴板，分别用 vendored SDL 3.4.16 自带的 `SDL_CreateProcess` 和 `SDL_SetClipboardText` 就够了 [@kvmux-integration]。

PaddleOCR-VL-1.8 和 PP-StructureV3 之间，部署成本的差别比准确率的差别更确定。PaddleOCR-VL-1.8 自报在 OmniDocBench v1.6 上总分 97.44，基准维护方的榜单上也是 97.43。代价是它需要一个 VLM 服务：在 NVIDIA 卡上用 vLLM，在 Apple Silicon 上用 MLX-VLM，只有 CPU 时用 llama.cpp 或 PaddlePaddle。官方 GGUF 是 BF16 格式，模型和 mmproj 两个文件加起来约 1.8 GB [@paddleocr-vl-1-8-docs]。PP-StructureV3 用几个小模型串联，可以只用 CPU 运行 [@pp-structurev3-docs]，但我没有查到它整页处理的 CPU 耗时。

这个建议有两个已知的薄弱点，第 4、7 章会展开。一是质量证据全部来自文档页。在含屏幕翻拍和压缩截图的第三方测试 PureDocBench Real 轨道上，各模型的分数大致落在 54 到 63 分之间，PaddleOCR-VL-1.6 还低于 MinerU2.5-Pro [@screen-ocr-benchmarks]。二是 VLM 会产生“看起来合理但写错了”的字符。Paddle 自己的 CHAOS-Bench 测得 1.8 的幻觉率是 63.32% [@paddleocr-vl-1-8-docs]。所以 OCR 结果只放进本机剪贴板，交给人检查，不能自动键入目标机。

如果要自己写一个 OCR 程序给 KVMux 调用（第 6 章），建议先做成一次性 CLI，输出一个 JSON 对象。等实测发现每次启动加载模型的开销占了识别时间的大头，再换成常驻进程，在 stdin/stdout 上用一行一条消息的 JSON-RPC 通信。不建议用 HTTP：要调用远程 GPU，可以由这个 OCR 程序自己去连，KVMux 不需要知道。
