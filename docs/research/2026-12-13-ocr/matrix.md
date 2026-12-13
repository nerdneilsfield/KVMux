# 概念矩阵

| 来源 | 类别 | 输出 | Markdown/版面 | 部署形态 | 平台/硬件 | 关键数字（条件） | 许可证 | 屏幕截图证据 | 可信度 |
|---|---|---|---|---|---|---|---|---|---|
| `paddleocr-vl-1-8-docs` | 版面检测 + 0.9B VLM | MD/JSON/HTML/docx | 有 | Python pipeline + VLM 服务 | x64 CPU（Paddle/Transformers/llama.cpp）；Apple Silicon（MLX-VLM）；NVIDIA（vLLM 等）；Windows 的 vLLM 走 Docker | OmniDocBench v1.6 97.44；A100 4.34 页/s；GGUF 约 936MB+882MB | Apache-2.0 | Real5 为屏幕翻拍照片 | 中高（自报） |
| `paddleocr-vl` | 同上，版本史 | 同上 | 有 | 同上 | 同上 | 原版 2025-10-16 … 1.8 2026-12-03；CHAOS 幻觉率 63.32 | Apache-2.0 | 无 | 中 |
| `paddleocr-vl-paper` | 初版方法 | 同上 | 有 | 同上 | A100 | v1.5 92.86（初版） | CC BY 4.0 | 无 | 中高 |
| `llamacpp-paddleocr-vl` | VLM 阶段走 llama.cpp | 元素级文本 | 需外部版面 | llama-server | CPU 可运行，速度未知 | 官方 1.8 GGUF BF16 | Apache-2.0 | 无 | 中 |
| `pp-structurev3-docs` | 多个小模型串联 | MD/JSON/docx | 有 | Python pipeline / HTTP | 纯 CPU 可跑 | 单模型 CPU 18–635ms（Xeon 6271C） | Apache-2.0 | 无 | 中 |
| `pp-ocrv5-docs` | 检测+识别 | 行+框 | 无 | Paddle C++ demo / ONNX(Python) | 三平台 | v6 tiny 约 6MB，medium 约 133MB | Apache-2.0 | 无 | 中高 |
| `paddleocr-install-serving` | 安装与服务 | JSON 含 markdown.text | — | pip / CLI / HTTP | Python≥3.9 | FastDeploy 镜像约 43GB | Apache-2.0 | — | 中 |
| `rapidocr` | PP-OCR + ONNX Runtime | 行+框 | 无（表格/版面仅 Python） | C++ 库 | 三平台 | C++ 版停在 PP-OCRv3 | Apache-2.0 | 无 | 中高 |
| `onnxruntime` | 推理运行时 | — | — | 预编译库 | 三平台 | linux tgz 12.8MiB，win zip 92.5MiB | MIT | — | 高 |
| `tesseract-5` | LSTM OCR | txt/hOCR/TSV/ALTO | 无 | C++ 库 + Leptonica | 三平台 | chi_sim fast 2.4MB / best 12.5MiB | Apache-2.0 | 官方说明暗底、小字需预处理 | 中高 |
| `windows-media-ocr` | 系统 OCR | 行→词→框 | 无 | WinRT | Windows 10+，需语言包，需 package identity | — | 系统 | 无 | 高 |
| `windows-ai-text-recognizer` | 系统 OCR（新） | 行/词/多边形 | 无 | Windows App SDK | 仅 NPU（Copilot+） | — | 系统 | 无 | 高 |
| `apple-vision-text` | 系统 OCR | 行+框 | 无 | Vision（ObjC 可调） | macOS 10.15+，Rev3 13+ | — | 系统 | 无 | 高 |
| `apple-recognize-documents` | 系统文档结构 | 段落/表格/列表 | 结构有，MD 无 | Swift API | macOS 26+ | 26 种语言，中文未确认 | 系统 | 无 | 高 |
| `linux-system-ocr` | — | — | — | 无系统 API | Linux | — | — | — | 低到中 |
| `omnidocbench` | 基准 | — | — | — | — | 1.8 97.43；MinerU2.5-Pro 95.75；dots.ocr 90.77 | 研究 | 不含网页/截图 | 中 |
| `screen-ocr-benchmarks` | 基准 | — | — | — | — | PureDocBench Real：MinerU2.5-Pro 62.56，PaddleOCR-VL-1.6 54.24 | — | 只有合成 HTML 页 + 翻拍/压缩 | 中 |
| `mineru` | 版面 + VLM | MD/JSON | 有 | Python | CPU+ONNX 约 2GB；llama.cpp 约 8GB | 95.75（Pro） | MinerU 许可（Apache 2.0 加条件） | PureDocBench Real 最高 | 中 |
| `dots-ocr` | 单 VLM | MD/JSON | 有 | Python / GGUF | CUDA 示例 | 90.77 | MIT+附加 | — | 中 |
| `olmocr` | 7B VLM | MD | 有 | Python | 12GB+ 显存 | 85.74 | Apache-2.0 | — | 中 |
| `deepseek-ocr` | VLM | MD | 有 | Python / GGUF | — | v2 90.25 | MIT | — | 中 |
| `docling` | 流水线 + granite-docling | MD/HTML/JSON | 有 | Python / GGUF | CPU 可跑 | 约 258M，无分数 | MIT（模型另计） | — | 中 |
| `marker` | Surya | MD/JSON | 有 | Python | CPU 可跑 | 自报为主 | 权重限商用 | — | 低到中 |
| `jsonrpc-spec` | 协议规范 | — | — | 任意传输 | — | 无分帧、无取消定义 | — | — | 高 |
| `jsonrpc-libs` | 实现库 | — | — | Python 服务端 / C++ 客户端 | — | jsonrpcserver 5.2.0（2026-11）；json-rpc-cxx v0.3.2（2024-10） | MIT 等 | — | 中高 |
| `kvmux-integration` | 本仓库 | — | — | — | — | SDL 3.4.16；区域/滚动截图为 JPEG 4:2:0 | — | — | 高 |

## 读出来的东西

- 共识：能直接出 Markdown 的方案全部是 Python pipeline（版面检测 + 识别/VLM），没有一个提供 C++ 库形态。能进 C++ 进程的（Tesseract、RapidOcrOnnx、系统 OCR）都只出行+框。
- 分歧：文档页基准上 PaddleOCR-VL-1.8 最高；在 PureDocBench 的 Real 轨道（含压缩截图、屏幕翻拍）上 MinerU2.5-Pro 高于 PaddleOCR-VL-1.6（1.8 未参评）。
- 空白：终端、BIOS、代码、滚动长图没有任何公开评测；CPU 端到端延迟几乎没有可信数字。
- 独立性：OmniDocBench 维护方 opendatalab 同时是 MinerU 作者；Real5/Wild/CHAOS 是 Paddle 自报。
