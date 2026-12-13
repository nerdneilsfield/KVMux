# olmOCR
- 引用：allenai/olmocr GitHub, https://github.com/allenai/olmocr
- 阅读程度：部分页面（摘要）
- 主张：v0.4.0（2025-10-21），olmOCR-2-7B-1025-FP8；7B；Apache 2.0；输出 Markdown。
- 证据：olmOCR-Bench 82.4±1.1（自报）；需要 NVIDIA GPU 12GB+，磁盘 30GB。OmniDocBench v1.6 榜单 85.74。GGUF：仅 allenai/olmOCR-7B-0225-preview-GGUF 在官方命名空间；olmOCR-2 只有社区（mradermacher）GGUF（来自 HF 搜索第 1 页）。
- 局限：太大，不适合本地 CPU；README 未提 llama.cpp。
- 可信度：中。
- 与 KVMux 相关的点：不适合作为默认本地方案。
