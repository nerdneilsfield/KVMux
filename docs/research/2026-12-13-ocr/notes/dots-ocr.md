# dots.ocr / dots.mocr
- 引用：rednote-hilab/dots.ocr GitHub, https://github.com/rednote-hilab/dots.ocr ；ggml-org/dots.ocr-GGUF（HF 列表页）
- 阅读程度：部分页面（摘要）
- 主张：1.5 于 2026-03-19 更名 dots.mocr；README 写“基于 1.7B LLM”，表格写 3B；输出 JSON（框、类别、文本）、Markdown、SVG（dots.mocr-svg）。许可证：侧栏为 MIT，另有 dots.ocr LICENSE AGREEMENT 文件，条款未读到。
- 证据：README 自报 OmniDocBench v1.5：Elo 1027.2（dots.ocr）/1059.0（dots.mocr），TextEdit 0.048/0.031。官方榜单 v1.6：dots.ocr 90.77。GGUF：ggml-org/dots.ocr-GGUF（2B，约 4 月更新），llama.cpp PR #17575。
- 局限：硬件要求未写，示例仅 CUDA+vLLM；CPU 不见文档。PureDocBench Real 轨道 55.68。
- 可信度：中。
- 与 KVMux 相关的点：有 ggml-org 官方转换的 GGUF，llama.cpp 路径存在；协议文件需读。
