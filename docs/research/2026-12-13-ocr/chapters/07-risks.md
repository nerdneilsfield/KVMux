## 7. 风险，以及会改变结论的证据

**字符幻觉。** VLM 识别字符时会套用它从训练数据里学到的规律，把不常见的字符串“改正”成常见的样子。Paddle 的 CHAOS-Bench 在 500 页论文里植入了 1,025 处细小的字符改动，测量模型能否照原样输出。PaddleOCR-VL-1.8 的幻觉率是 63.32%，1.6 是 83.71%，没有任何错误的页面只占 12.60% [@paddleocr-vl-1-8-docs]。指标的具体定义我只读到这几个数字，没有读到计算方法。不过就算按最宽松的理解，序列号、哈希、IP 地址、命令参数这些字符串也正好是最容易被“改正”的那一类。应对的办法已经写进第 5 章：结果先显示，用户确认后才写进剪贴板，并且永远不自动键入目标机。实测时如果发现 PP-StructureV3 这种非 VLM 的 pipeline 在这类字符串上明显更忠实，就应该把它作为纯文本场景的默认选项。

**屏幕截图上的质量未知。** 第 4.2 节说明，这里没有直接证据。如果自建样本显示 PaddleOCR-VL-1.8 在网页和 Markdown 页上不如 MinerU2.5-Pro，只需要改配置里的命令，KVMux 的代码不用动。这也是 KVMux 只约定命令、不绑定某个引擎的主要理由。

**CPU 机器上太慢。** 如果实测 PP-StructureV3 和 llama.cpp 后端在普通笔记本上处理一屏都要几十秒，交互体验就很难接受。这时有两种做法。一是接受在局域网里的一台 GPU 机器上运行 VLM 服务，KVMux 一侧依然不需要改。二是把纯文本场景退回到进程内的 Tesseract 或 PP-OCR，让它只负责“复制一行字”这类需求，Markdown 场景继续走外部命令。第二种做法会给 KVMux 带来新的依赖和一套新的代码路径，只有在实测证明确实需要时才值得做。

**隐私边界。** 命令模板里可以写远程服务的地址，比如 `--vl_rec_server_url`，甚至可以接云端 API。这意味着屏幕上的内容可能离开本机。KVMux 不能替用户做这个决定，但需要在 OCR 入口旁边显示当前配置的命令，并在文档里写清楚：屏幕内容会交给这条命令处理。

**Windows 部署。** 在 Windows 上，vLLM、SGLang 和 FastDeploy 都只能放在 Docker 里运行，FastDeploy 的镜像约 43 GB [@paddleocr-install-serving; @paddleocr-vl-1-8-docs]。Windows 用户实际可走的路只有三条：PaddlePaddle 的 CPU 推理、llama.cpp，或者连到另一台机器上的服务。llama.cpp 在 Windows AMD GPU 上曾有输出为空的报告 [@llamacpp-paddleocr-vl]。如果这些路都不好用，Windows 上的 OCR 就只能先标为“需要远程服务”，不能宣称本地可用。系统 OCR 不能作为退路，因为它有 MSIX 要求 [@windows-media-ocr]。
