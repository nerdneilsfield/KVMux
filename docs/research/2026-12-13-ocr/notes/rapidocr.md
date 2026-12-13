# RapidOCR / RapidOcrOnnx(C++) / RapidTable / RapidLayout
- 引用：RapidAI, RapidOcrOnnx README+changelog, https://github.com/RapidAI/RapidOcrOnnx ; GitHub API 仓库元数据 https://api.github.com/repos/RapidAI/RapidOcrOnnx ; RapidAI/RapidOCR README https://github.com/RapidAI/RapidOCR ; cpp/README.md ; RapidOCRDocs model_list https://rapidai.github.io/RapidOCRDocs/main/model_list/ ; RapidTable https://github.com/RapidAI/RapidTable ; RapidLayout https://github.com/RapidAI/RapidLayout ; HF SWHL/RapidOCR 文件树 API。抓取日期 2026-12-13。
- 阅读程度：部分页面（WebFetch 摘要式读取，非逐字全文）
- 主张：
  1. RapidOCR 主仓库只含 Python；其 cpp/README.md 仅 147 字节，指向 RapidOcrNcnn 和 RapidOcrOnnx 两个独立仓库。RapidOcrOnnx 是 C++（CMake）实现，Apache-2.0，未归档。
  2. RapidOcrOnnx 最新 changelog 是 v1.2.3（2024-01-07），依赖 ONNX Runtime 1.15.1、OpenCV 4.8.1；自带模型是 PP-OCRv3 det/rec + mobile v2.0 cls。README 未提 PP-OCRv4/v5。
  3. 主仓库 Python 包已支持 PP-OCRv5/v4（model_list），最新 release v3.10.1（2026-12-08），Python 版更新快，C++ 版落后。
  4. 版面/表格：RapidTable（Python，输出 HTML，不是 Markdown）、RapidLayout（Python，输出元素类别+位置，不是 Markdown）。均为 Python + onnxruntime，未见 C++ 版。RapidOCR 文档导航有“导出为 markdown 格式”，但页面只有标题，未读到细节。
- 证据：
  - RapidOcrOnnx：GitHub API 显示 archived=false，pushed_at 2026-10-04；最近 3 个 commit：2026-10-04 修复 session 指针未初始化（sparcyu 2026-10-02 作者）、2025-03-25 文档、2024-10-22 合并 PR#32；open issues 25，stars 380。
  - RapidOcrOnnx 平台：Windows/Linux/macOS 均有预编译包（windows-bin.7z 等）；Linux 预编译在 Ubuntu 18.04 上构建；支持 CUDA、DirectML。
  - RapidOcrOnnx 仓库 models 目录 API 仅列出 ppocr_keys_v1.txt（26,249 字节），模型文件未直接在该目录列出；README 称模型位于 models/。模型体积：该来源未查到。
  - HF SWHL/RapidOCR 的 PP-OCRv4 目录（WebFetch 读取 API，1 MB=1e6 字节）：ch_PP-OCRv4_det_infer.onnx 4,745,517 字节（4.75MB）；ch_PP-OCRv4_rec_infer.onnx 10,857,958（10.86MB）；det_server 113.35MB；rec_server 90.53MB。该仓库顶层只有 PP-OCRv1–v4，PP-OCRv5 体积未查到。
  - RapidTable 模型：SLANet+ 6.8M，ppstructure_zh 7.4M，Unitable 约 500M（pytorch）；60KB 单图 onnx 0.15s（页面未说明 CPU 型号）。RapidTable 3.0.0 2025-08-29。
  - PP-OCRv5 上游（paddleocr.ai）：mobile 在 Xeon Gold 6271C、PaddlePaddle 3.0.0、200 张图、含读图时间下约 1.75s/张；server 约 4.34s/张。这是 Paddle 推理而非 ONNX Runtime，不能直接代表 RapidOcrOnnx。
- 局限：未读 BUILD.md；未验证 RapidOcrOnnx 能否在当前工具链编译；v1.2.3 以后仅有 bugfix 级 commit，PP-OCRv4/v5 在 C++ 版是否可替换模型（输入尺寸、字典）未查。RapidTable/RapidLayout 的 C++ 化需自行移植。
- 可信度：中高。仓库元数据来自 GitHub API；README 内容来自 WebFetch 摘要；体积数字仅 PP-OCRv4，来自 HF API。
- 与 KVMux 相关的点：C++ 可直接集成但模型老（v3）；换 v4/v5 需自行验证。输出只有文本行+框，没有 Markdown；版面/表格是 Python 栈。要走 C++ 就需要自己用行框几何信息拼段落/代码块。ONNX Runtime + OpenCV 两个依赖较重（OpenCV 可只用 core/imgproc/imgcodecs，未验证）。
