# Frame

- 读者：KVMux 维护者（熟悉 C++/CMake/本仓库架构，不熟悉 OCR/文档解析模型生态）。
- 决策：KVMux 要不要、以什么形态接入 OCR，把远端屏幕的一块区域（含滚动长截图）识别成纯文本或 Markdown（终端、BIOS、代码、Markdown 渲染页、有格式的网页），写入本机剪贴板。选哪个引擎，进程内还是进程外，KVMux 侧最小改动是什么。
- 报告类型：Decision report。
- 范围内：PaddleOCR-VL-1.8 及其部署后端；PP-StructureV3；PP-OCRv5/v6 + ONNX Runtime（RapidOCR）；Tesseract；Windows.Media.Ocr；Apple Vision；作为参照的其他文档解析 VLM（MinerU 等）；公开基准（OmniDocBench）；许可证；三平台可用性；KVMux 集成点（区域截图、滚动截图、SDL_CreateProcess、剪贴板、设计约束）。
- 范围外：训练/微调模型；云 OCR API 的商业比较；手写体；视频流实时 OCR；KVMux 代码实现本身。
- 约束：设计文档只允许 CaptureSource/ControlSink 两个可替换接口；UI 不等待；文本不得写日志或持久化；大运行库用 CMake 发现不 vendor；剪贴板同步原在范围外，需记录范围决定。
