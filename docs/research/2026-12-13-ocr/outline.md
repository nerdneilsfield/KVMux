# Outline

主张：KVMux 不内嵌 OCR 引擎，只把选区存成无损 PNG，在后台调用一条用户配置的外部命令（默认 PaddleOCR-VL-1.8 的 `paddleocr doc_parser`，CPU 机器可换 PP-StructureV3），读回 Markdown 放进剪贴板；引擎选择要靠自建的屏幕截图小样本来定，因为公开基准都不覆盖屏幕截图。

1. 结论与建议 —— 外部进程 + 可配置命令是唯一能同时满足“出 Markdown、三平台、不破坏 KVMux 依赖与线程约束”的形态。[@paddleocr-vl-1-8-docs][@pp-structurev3-docs][@rapidocr][@tesseract-5][@kvmux-integration]
2. 问题与约束 —— “识别成 Markdown”是版面分析问题而不只是文字识别，而 KVMux 的设计约束限定了它能放在哪里。[@kvmux-integration][@pp-structurev3-docs][@paddleocr-vl-1-8-docs]
3. 三类方案怎么工作 —— 系统 OCR 和进程内库只给“行+框”，文档解析 pipeline 才给结构，后者全部是 Python 栈。[@windows-media-ocr][@windows-ai-text-recognizer][@apple-vision-text][@apple-recognize-documents][@linux-system-ocr][@rapidocr][@onnxruntime][@tesseract-5][@pp-ocrv5-docs][@pp-structurev3-docs][@paddleocr-vl-1-8-docs][@llamacpp-paddleocr-vl][@mineru][@docling]
4. 对比 —— 质量证据只来自文档页，部署成本差异比准确率差异更可确定。[@omnidocbench][@screen-ocr-benchmarks][@paddleocr-vl][@paddleocr-install-serving][@mineru][@dots-ocr][@olmocr][@deepseek-ocr][@marker]
5. KVMux 侧集成 —— 复用区域截图和滚动长图，新增一个 worker、一个配置项和剪贴板写入，不新增接口。[@kvmux-integration][@paddleocr-install-serving]
6. 自写 OCR 程序的调用方式 —— 先一次性 CLI，启动开销被实测证明过大时换常驻进程 + stdio NDJSON JSON-RPC，不用 HTTP。[@jsonrpc-spec][@jsonrpc-libs][@kvmux-integration][@paddleocr-install-serving]
7. 风险与会改变结论的证据 —— 幻觉、长图、隐私和 Windows 后端是主要风险，各有一条可检验的反证条件。[@paddleocr-vl-1-8-docs][@screen-ocr-benchmarks][@llamacpp-paddleocr-vl][@windows-media-ocr]
8. 下一步 —— 先手工评测，再补范围决定，最后实现。
