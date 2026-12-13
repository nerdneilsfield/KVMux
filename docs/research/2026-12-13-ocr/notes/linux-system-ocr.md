# Linux 系统级 OCR
- 引用：WebSearch 结果（搜索摘要，未打开页面）：Arch Wiki ocrdesktop、OCRFeeder、gImageReader、KBookOCR 等页面标题和摘要。2026-12-13。
- 阅读程度：仅摘要
- 主张：未发现 GNOME/KDE 提供给应用调用的系统级 OCR API；常见 OCR 工具都是 Tesseract 等引擎的前端。
- 证据：搜索未返回任何系统 OCR 框架；ocrdesktop、gImageReader 基于 Tesseract，OCRFeeder 支持多种命令行引擎。
- 局限：仅摘要，搜索结果多为老页面；“不存在”是从未搜到推断，不是官方声明。
- 可信度：低到中。
- 与 KVMux 相关的点：Linux 只能自带引擎（Tesseract 或 ONNX Runtime+PP-OCR）；因此跨平台统一引擎方案的价值更大。
