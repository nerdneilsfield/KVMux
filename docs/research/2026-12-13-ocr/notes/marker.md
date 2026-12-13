# Marker (datalab-to)
- 引用：datalab-to/marker GitHub, https://github.com/datalab-to/marker
- 阅读程度：部分页面（摘要）
- 主张：代码 Apache 2.0；模型权重为修改过的 AI Pubs Open Rail-M，研究/个人/年收入或融资低于 500 万美元的创业公司免费，其他商用需付费授权。输出 Markdown/HTML/JSON/chunks。fast 模式在 CPU/MPS 运行（约 29MB ONNX 权重），balanced/vllm 用 llama-server 或 vLLM；Surya 2.5 VLM 约 0.69B。
- 证据（自报）：OmniParseBench vllm 85.9、balanced 80.5、fast 78.6、Docling 67.5；吞吐 fast 23.6 页/s；olmOCR-bench vllm 83.7、fast 66.6。README 内表格互相不一致。
- 局限：全部为作者自报，自家基准；权重许可证有商用限制。
- 可信度：低到中。
- 与 KVMux 相关的点：商用限制与自报数字让它不适合作主角。
