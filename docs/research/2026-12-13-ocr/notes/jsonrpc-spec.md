# JSON-RPC 2.0 Specification
- 引用：JSON-RPC Working Group, "JSON-RPC 2.0 Specification", https://www.jsonrpc.org/specification （2026-12-13 抓取）
- 阅读程度：部分页面（逐字核对了下列段落）
- 主张：轻量 RPC 协议，只定义数据结构和处理规则；"It is transport agnostic"，可以在进程内、socket、HTTP 等各种消息通道上使用。
- 证据：Notification 是没有 "id" 的 Request，服务端 MUST NOT 回复；预定义错误码 -32700 Parse error、-32600 Invalid Request、-32601 Method not found、-32602 Invalid params、-32603 Internal error，-32000 到 -32099 留给实现。规范没有定义取消请求，也没有定义分帧（framing）。
- 局限：分帧、取消、版本协商都要使用方自己约定（LSP 用 Content-Length 头和 `$/cancelRequest`，这是 LSP 的约定，不是 JSON-RPC 的）。
- 可信度：高（规范原文）。
- 与 KVMux 相关的点：用在 stdio 上时要自己定分帧；取消只能靠自定义通知或杀进程。
