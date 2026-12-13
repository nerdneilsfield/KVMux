## 3. 三类方案及其工作方式

按“能不能输出结构”和“以什么形态交付”来分，候选方案可以归成三类：系统自带的 OCR、可以链接进 C++ 进程的 OCR 库、外部的文档解析 pipeline。前两类只能给出“文本行加包围盒”，只有第三类能给出 Markdown。

### 3.1 系统自带 OCR

Windows 上有两套系统接口。Windows.Media.Ocr 从 Windows 10 开始就有，通过 `OcrEngine.RecognizeAsync` 返回“行→词→包围盒”的结构 [@windows-media-ocr]。它有两个硬性前提。第一，要识别哪种语言，就得先装这种语言的 OCR 语言包，用户要去 Windows 设置里安装。第二，命名空间文档写明，这组 API“只支持带 package identity 的桌面应用”，也就是通过 MSIX 包安装运行的程序。未打包的程序实际能不能调用，我没有验证。另一套是较新的 Windows App SDK `TextRecognizer`，微软说它比旧接口更快、更准，但它只能跑在带 NPU 的 Copilot+ PC 上，普通 CPU 和 GPU 都不支持 [@windows-ai-text-recognizer]。

macOS 上的 Vision `VNRecognizeTextRequest` 从 10.15 开始提供，有 fast 和 accurate 两档，返回文本行和归一化的包围盒。KVMux 的 macOS 适配层本来就是 Objective-C++，可以直接调用 [@apple-vision-text]。中文需要把 `zh-Hans` 放在语言列表的第一位，而且 Vision 不对中文做语言纠错。支持简体中文的最低系统版本，文档里没有写明，需要在目标机上调用 `supportedRecognitionLanguages` 确认。macOS 26 新增了 `RecognizeDocumentsRequest`，能识别段落、表格和列表，是系统方案里唯一能给出结构的，但它只提供 Swift 风格的 API，没有 Markdown 输出，是否支持中文也没有查到 [@apple-recognize-documents]。

Linux 没有可供应用调用的系统级 OCR。常见的桌面 OCR 工具都只是 Tesseract 等引擎的前端 [@linux-system-ocr]。

所以，系统 OCR 的最好情况是在两个平台上各写一套适配代码，再给 Linux 另找一个引擎，而三者输出的仍然只有文本行。

### 3.2 进程内 OCR 库

Tesseract 5.5.5 是纯 C++ 库，依赖 Leptonica，用 Apache-2.0 许可，支持 CMake 构建。中文 fast 模型约 2.4 MB，best 模型约 12.5 MiB。输出格式有纯文本、hOCR、TSV 和 ALTO，没有 Markdown [@tesseract-5]。官方的质量指南说明了它在屏幕截图上的几个弱点：默认二值化在明暗不均的背景上效果差，深色主题的截图需要先反色，字太小需要先放大。终端的深色背景和细小的等宽字体正好落在这些弱点上。

另一条路是 PP-OCR 模型加 ONNX Runtime。ONNX Runtime 1.32.0 提供三个平台的预编译包，Linux x64 的压缩包约 12.8 MiB，Windows x64 约 92.5 MiB。查资料的 agent 下载并解开了 Linux 包，确认里面带有 `onnxruntimeConfig.cmake` [@onnxruntime]。PP-OCR 本身只做检测和识别，输出文本行和坐标。PP-OCRv6 tiny 的两个模型加起来约 6 MB，medium 约 133 MB [@pp-ocrv5-docs]。现成的 C++ 封装是 RapidOcrOnnx，但它的最后一次功能更新是 2024 年 1 月，自带的模型还是 PP-OCRv3，依赖 OpenCV。RapidOCR 后来加上的版面分析（RapidLayout）和表格识别（RapidTable）都只有 Python 版本 [@rapidocr]。

这一类方案的共同点是：可以链接进 KVMux，体积能控制在几 MB 到一百多 MB，但输出只有文本行。要拿到 Markdown，就得在 C++ 里自己根据行框的几何位置推断段落、标题、表格和代码块。

### 3.3 外部文档解析 pipeline

能输出 Markdown 的方案都采用同一种结构：先用版面检测模型把页面切成带类别的区域，确定阅读顺序，再对每个区域做文字、表格或公式识别，最后按顺序拼成 Markdown。

PP-StructureV3 用若干个小模型串联完成这些步骤：版面检测、通用 OCR，加上可选的表格、公式、印章和图表识别。整个流程不用 VLM，可以只用 CPU 运行，通过 `paddleocr pp_structurev3 -i <图片>` 调用，也可以起一个 HTTP 服务，响应里的 `markdown.text` 就是结果 [@pp-structurev3-docs]。官方只给出了单个模型的 CPU 耗时，测试条件是 Xeon Gold 6271C、8 线程：较大的版面检测模型 PP-DocLayout_plus-L 约 635 ms，较小的 PP-DocLayout-S 约 18.5 ms，服务端检测模型约 383 ms。整页的端到端耗时没有查到。

PaddleOCR-VL-1.8 于 2026-12-03 发布，第一步是 PP-DocLayoutV4 版面检测，它一次前向就输出区域类别、四边形框和阅读顺序。之后每个区域交给一个约 0.9B 参数的 VLM 识别。识别模型的网络结构与 1.5、1.6 相同，只更新了权重 [@paddleocr-vl-1-8-docs]。文档强调必须使用完整 pipeline，不能只用 VLM。VLM 这一步可以由多种后端承担：

| 硬件 | 可用后端 |
|---|---|
| x64 CPU | PaddlePaddle、Transformers、llama.cpp |
| Apple Silicon | PaddlePaddle、MLX-VLM（官方只在 M4 上验证过） |
| NVIDIA GPU | vLLM、SGLang、FastDeploy（Windows 上需要 Docker） |

客户端命令是 `paddleocr doc_parser --input x.png --pipeline_version v1.8 --vl_rec_backend <后端> --vl_rec_server_url <地址>` [@paddleocr-install-serving]。官方提供 1.8 的 GGUF，只有 BF16 一种，主模型 935,768,736 字节，mmproj 881,770,560 字节。llama.cpp 已经合入 PaddleOCR-VL 的支持，但它只能替代 VLM 这一步，版面检测仍然在 Paddle 这一侧运行。PR 作者还提醒，这个模型只针对 `OCR:` 等少数 prompt 训练过，也不支持批量处理 [@llamacpp-paddleocr-vl]。

同类方案还有几个。MinerU 声明可以用“CPU 加 ONNX”运行，约需 2 GB 内存；用 llama.cpp 档位时约需 8 GB。它的许可证在 Apache 2.0 基础上加了商用门槛和署名条款 [@mineru]。Docling 的 granite-docling 约 258M 参数，有官方 GGUF，能在 CPU 上运行，但没有公开的基准分数 [@docling]。dots.ocr、olmOCR 和 DeepSeek-OCR 是单个 VLM 直接输出整页结果，其中 olmOCR 需要 12 GB 以上显存的 NVIDIA 卡 [@dots-ocr; @olmocr; @deepseek-ocr]。

这一类方案全部要求一个 Python 环境，有的还要再起一个模型服务。它们只能以子进程或 HTTP 服务的形式接入 KVMux，无法链接进程序。
