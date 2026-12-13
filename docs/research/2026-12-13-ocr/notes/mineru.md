# MinerU
- 引用：opendatalab/MinerU README 与 LICENSE.md, https://github.com/opendatalab/MinerU , https://github.com/opendatalab/MinerU/blob/master/LICENSE.md
- 阅读程度：部分页面（摘要）
- 主张：README 突出的最新版本为 MinerU 4.4；输出 Markdown 与结构化 JSON；档位 flash/basic/standard/advanced；引擎含 ONNX、PyTorch、llama.cpp、vLLM/LMDeploy/MLX。
- 证据：basic+ONNX 约 2 GB 内存；standard/advanced + ONNX + llama.cpp 约 8 GB 内存，建议 Vulkan；PyTorch 路线 16 GB 内存、8 GB+ 显存或 MPS；模型下载约 0.8/2/3 GB。许可证：“MinerU Open Source License”，基于 Apache 2.0，月活超 1 亿或月收入超 2000 万美元需商业授权，对第三方提供在线服务须显著声明使用 MinerU。该页面没有出现 AGPL（旧版许可证历史未查到）。OmniDocBench：MinerU2.5-Pro 95.75、MinerU-2.5 93.04（来自 OmniDocBench 榜单，见 omnidocbench.md）。
- 局限：README 没给自己的 OmniDocBench 分数，也没说 GGUF。参数量未在页面读到。PureDocBench Real 轨道 MinerU2.5-Pro 62.56，高于 PaddleOCR-VL-1.6 的 54.24。
- 可信度：中。
- 与 KVMux 相关的点：自带 llama.cpp 引擎和 CPU/8GB 路线，是少数声明能 CPU 跑的方案；但是 Python 项目，嵌入 C++ 客户端需另起进程或服务，许可证有条件条款需法务确认。
