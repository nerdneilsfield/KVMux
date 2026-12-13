# DeepSeek-OCR
- 引用：deepseek-ai/DeepSeek-OCR GitHub, https://github.com/deepseek-ai/DeepSeek-OCR ；HF 列表 ggml-org/DeepSeek-OCR-GGUF
- 阅读程度：部分页面（摘要）
- 主张：2025-10-20 发布，MIT；OCR2 于 2026-01-27 发布，另仓库；可输出 Markdown（prompt `<|grounding|>Convert the document to markdown.`）。
- 证据：A100-40G + vLLM 约 2500 tokens/s（自报）；环境 CUDA 11.8/torch 2.6。ggml-org/DeepSeek-OCR-GGUF（3B，官方转换）存在；llama.cpp PR #17400。榜单 v1.6：DeepSeek-OCR 2 为 90.25；v1 不在榜单。
- 局限：README 未给参数量与 OmniDocBench 分数；README 未提 GGUF（来自 llama.cpp 与 HF 页）。
- 可信度：中。
- 与 KVMux 相关的点：可 GGUF，但质量低于 PaddleOCR-VL 1.8/MinerU 榜单分数。
