# PaddleOCR-VL 版本、许可证与自报成绩
- 引用：PaddlePaddle, PaddleOCR GitHub README 与 HF 模型卡 PaddleOCR-VL-1.8, 2026-12-03 发布, https://github.com/PaddlePaddle/PaddleOCR , https://huggingface.co/PaddlePaddle/PaddleOCR-VL-1.8
- 阅读程度：部分页面（WebFetch 摘要），未读技术报告全文
- 主张：版本 原版（2025-10-16）、1.5（2026-01-29）、1.6（2026-05-28）、1.8（2026-12-03）；识别模型约 0.9B（HF 元数据显示 1.0B/0.5B，不一致）；Apache-2.0。
- 证据：1.8 自报 OmniDocBench v1.6 Overall 97.44（官方 v1.6_full 协议，部分对比行为本地复测）；Real5-OmniDocBench 94.67；Wild-OmniDocBench 91.18；MDPBench 91.02；CHAOS-Bench 31.41、幻觉率 63.32。官方吞吐 A100 上 4.34 页/s（1.8 模型卡）；早期论文称 1.6184 页/s、2486 tokens/s（A100，搜索摘要，未打开）。
- 局限：Transformers 里只有元素级识别（prompt：OCR:/Table Recognition:/Formula Recognition:/Chart Recognition:/Spotting:/Seal Recognition:）；整页解析需要 PaddleOCR 流水线先做版面检测（PP-DocLayoutV4）。跨页表格、标题层级需额外调用。
- 可信度：中（作者自报，但与 OmniDocBench 榜单数字一致）。
- 与 KVMux 相关的点：不能“整张图直接出 Markdown”，要带版面检测；元素级 OCR 才是 GGUF 路径能做的。
