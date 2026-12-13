## 4. 对比

### 4.1 按 KVMux 的判据比较

| 判据 | 系统 OCR | Tesseract / PP-OCR+ORT（进程内） | PP-StructureV3（外部） | PaddleOCR-VL-1.8（外部） |
|---|---|---|---|---|
| 输出 Markdown | 否；macOS 26 能给结构，但没有 Markdown | 否 | 是 | 是 |
| 三平台同一实现 | 否；Linux 没有，Windows 需要 MSIX | 是 | 是（Python） | 是，但各平台后端不同 |
| 只用 CPU | 是 | 是 | 是 | 可以（llama.cpp 或 Paddle），速度未知 |
| 给 KVMux 新增的依赖 | 平台 SDK | Leptonica 或 ORT（+OpenCV） | 无，用户自己装 | 无，用户自己装 |
| 分发体积 | 0 | 数 MB 到一百多 MB | 用户侧 Python 环境加模型，总量未查到 | 用户侧另加 GGUF 约 1.8 GB，或 Docker 镜像约 43 GB |
| 许可证 | 系统 | Apache-2.0 / MIT | Apache-2.0 | Apache-2.0 |
| 是否守住 KVMux 约束 | 要写多套平台实现 | 要在 C++ 里自写版面推断 | 守住 | 守住 |

只看能否输出 Markdown，前两列就已经出局。后两列的区别主要在部署上，KVMux 一侧的代码几乎一样，因为对 KVMux 来说，两者都只是一条命令。

### 4.2 质量证据有多可靠

文档解析的主流基准是 OmniDocBench。它的 v1.6_full 版本共 1651 页，全部是 PDF，包括论文、教材、试卷、报纸、PPT 导出页等，不含网页截图和终端画面 [@omnidocbench]。在它的榜单上，PaddleOCR-VL-1.8 总分 97.43，MinerU2.5-Pro 95.75，PaddleOCR-VL 原版 94.18，Gemini 3 Pro 92.91，dots.ocr 90.77，DeepSeek-OCR 2 90.25，GPT-5.2 86.59，olmOCR 85.74。这些分数有两点要打折扣。第一，README 没有说明榜单上每一行是基准维护方复测的，还是模型作者自己提交的，而 PaddleOCR-VL-1.8 的 97.43 和 Paddle 模型卡上自报的 97.44 只差 0.01。第二，基准维护方 opendatalab 同时也是 MinerU 的作者。

更接近屏幕截图的第三方证据只有 PureDocBench。它的源页面是用 HTML/CSS 渲染出来的文档，Real 轨道里加入了手机拍摄、屏幕翻拍和“经过社交媒体压缩的截图”。在 Real 轨道上，MinerU2.5-Pro 得 62.56，MinerU2.5 得 59.15，dots.ocr 得 55.68，PaddleOCR-VL-1.6 得 54.24，各模型平均比干净图像低 11.61 分 [@screen-ocr-benchmarks]。PaddleOCR-VL-1.8 没有参加这项测试。Paddle 自己的 Real5-OmniDocBench 中，1.8 得 94.67，但那里的“屏幕”条件是对显示器拍照，和采集卡得到的无损画面不是一回事 [@paddleocr-vl]。WebUIBench 用的是真实网页截图，但只测了通用多模态大模型，没有测文档解析模型。ScreenParse 根本不评估文字转写的准确率 [@screen-ocr-benchmarks]。

终端、BIOS、代码编辑器，以及滚动拼接出来的长图，我都没有找到任何公开评测。

这些证据能支持两个判断。一是在文档页上，PaddleOCR-VL-1.8 和 MinerU2.5-Pro 属于第一梯队，可信度中等。二是它们在 KVMux 画面上的排序无法从榜单推出来，PureDocBench 上两者的排序还和 OmniDocBench 相反。KVMux 的采集卡画面没有拍照造成的畸变，比 Real 轨道的图像干净，但字号小、深色背景多、等宽字体多，这些都是文档基准里少见的特征。所以默认引擎只能靠自建的样本来定（见第 8 章）。

### 4.3 CPU 上能不能用

只有 CPU 的机器能不能用，是这两条路线之间最大的不确定项。PP-StructureV3 有单个模型的 CPU 耗时，前面提到的几个模型加起来，大致在百毫秒到一秒这个量级 [@pp-structurev3-docs]，但整页还要加上表格识别和后处理，我没有查到端到端的数据。PaddleOCR-VL-1.8 的官方速度只有 A100 上的吞吐，单卡并发 160 时为 4.34 页/秒 [@paddleocr-vl-1-8-docs]。llama.cpp 在 CPU 上的速度，我没有查到一手数据。另外，有用户报告过 Apple M4 纯 CPU 运行时崩溃，以及 Windows AMD GPU 输出为空，这两个 issue 都因长期无人跟进被自动关闭，没有修复记录 [@llamacpp-paddleocr-vl]。CPU 速度只能在用户的机器上实测。
