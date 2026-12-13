## 6. 自己写 OCR 程序时，KVMux 怎么调用它

如果不用现成的 `paddleocr` 命令加包装脚本，而是自己写一个 OCR 程序（下文暂称 `kvmux-ocr`），建议分两步。第一步先做成一次性 CLI：每次识别启动一个进程，结果以一个 JSON 对象写到 stdout。只有实测发现每次启动的开销占了识别时间的大头，才改成常驻进程，在 stdin/stdout 上跑 JSON-RPC。HTTP 不建议用。三种方式里，KVMux 这边要写的代码量差不多，差别在于常驻进程省掉了重复加载模型的时间，代价是要处理分帧、进程崩溃和 stdout 被污染这几个问题。哪种方式划算，取决于一个还没测过的数：`kvmux-ocr` 每次启动要多久。

### 6.1 三种调用方式

| | 一次性 CLI | 常驻进程 + stdio JSON-RPC | 本地 HTTP 服务 |
|---|---|---|---|
| 每次识别的额外开销 | Python 启动、导入库、加载版面模型（VLM 在本地时还要加载 VLM） | 只有第一次有 | 只有服务启动时有 |
| KVMux 侧代码 | `SDL_CreateProcessWithProperties` + `SDL_ReadProcess`，第 5 章已经覆盖 | 在 worker 线程上写请求、按行读响应、匹配 id，处理子进程崩溃 | 需要新增一个 HTTP 客户端依赖 |
| 进程归谁管 | 每次识别后自动结束 | KVMux 负责拉起和结束 | 用户自己管，KVMux 不知道服务是否在运行 |
| 取消 | 杀掉进程 | 杀掉进程，下次识别时重新拉起 | 断开连接，服务端是否停止计算取决于实现 |
| 暴露面 | 无 | 无，管道只有父进程能访问 | 监听端口，本机其他进程也能调用 |

启动开销没有现成的数据。PaddleOCR-VL 用远程 VLM 服务时，客户端 pipeline 仍然要在本地加载 PP-DocLayoutV4 [@paddleocr-vl-1-8-docs]；PP-StructureV3 在本地要加载版面、检测、识别、表格多个模型 [@pp-structurev3-docs]。从这些构成推断，启动开销是秒级，但我没有测过。第 8 章的手工评测里顺便测一下就行：同一张图连续跑两次一次性 CLI，记下总耗时，再在 Python 里只计时 `predict` 这一步，两者的差就是启动开销。

### 6.2 两种方式共用的数据约定

不管采用一次性 CLI 还是 JSON-RPC，请求和结果都用同一个 JSON 结构。这样从第一步换到第二步时，只需要改传输方式。

请求参数：

```json
{"image": "/path/to/kvmux-ocr-XXXX.png", "format": "markdown"}
```

`format` 只有 `markdown` 和 `text` 两个取值。图片按文件路径传，不在 JSON 里塞 Base64。两个进程在同一台机器上，用路径可以避免 Base64 带来的约三分之一体积膨胀，也避免出现一行好几 MB 的 JSON。临时文件由 KVMux 在只有当前用户能访问的目录里创建，收到结果后立即删除。

结果：

```json
{"markdown": "...", "engine": "paddleocr-vl-1.8", "elapsed_ms": 2310}
```

第一版只放这三个字段。逐块的包围盒、置信度、批量识别、边识别边返回，这些等结果窗口真的要用时再加。其中最可能先需要的是包围盒和置信度：结果窗口可以拿它们把识别不确定的字符串标出来，应对第 7 章说的幻觉问题。

出错时，一次性 CLI 用非 0 的退出码表示，JSON-RPC 用规范预定义的错误码，-32602 表示参数错误，-32603 表示内部错误，-32000 到 -32099 由实现自定义 [@jsonrpc-spec]。两种情况下，错误信息里都不能带识别出的文本，因为 KVMux 会把错误信息显示在界面上，有可能还会写进日志。

协议版本放在一个 `hello` 方法里（一次性 CLI 对应 `kvmux-ocr --version`），返回协议版本号和引擎名。KVMux 发现版本不匹配时，就不显示 OCR 入口，不做兼容处理。

### 6.3 一次性 CLI

```
kvmux-ocr recognize --image /path/x.png --format markdown
```

stdout 只输出一个 JSON 对象，退出码 0 表示成功。KVMux 一侧的做法和第 5 章完全一样，配置里那一项命令模板改成指向 `kvmux-ocr` 就行。这个模式还有一个好处：评测和排查问题时，在终端里直接运行就能看到结果，不需要 KVMux 参与。

### 6.4 常驻进程 + JSON-RPC over stdio

```
kvmux-ocr serve --stdio
```

JSON-RPC 2.0 只规定消息的结构，不规定传输方式。规范原文是 "It is transport agnostic"，所以分帧要自己约定 [@jsonrpc-spec]。建议一行一条消息，也就是 NDJSON。JSON 序列化会把字符串里的换行转义成 `\n`，所以一条消息不会跨行。这比 LSP 那种 `Content-Length` 头加正文的格式简单，两边各自按行读写就够了。

生命周期和并发：

- KVMux 在用户第一次使用 OCR 时拉起进程，之后一直保留，KVMux 退出时结束它。不加空闲超时退出，等确实看到常驻进程占的内存成问题时再考虑。
- 同一时间只有一个请求在执行，和第 5 章的“容量为 1、不排队”保持一致。请求里仍然带 `id`，用来丢弃已取消请求迟到的响应。
- JSON-RPC 规范里没有取消请求的机制。即使自定义一个取消通知，Python 也没法安全地中断正在进行的推理。所以取消就是直接杀掉进程，下次识别时重新拉起，并重新付一次启动开销。不定义取消方法。
- 子进程崩溃时，当前请求按失败处理，下次请求重新拉起进程。不自动重试。

有三个具体的坑需要提前处理：

1. **stdout 被污染。** Paddle 和它依赖的库可能直接往 stdout 打印日志或进度条，这些输出会混进协议通道，让 KVMux 解析失败。服务端在启动时应该先复制一份原始的 stdout 文件描述符，协议消息只写到这份副本上，然后把 fd 1 重定向到 stderr。在 Python 里只替换 `sys.stdout` 不够，C 扩展打印的内容直接写 fd 1，挡不住。
2. **stderr 写满后阻塞。** stderr 接成管道却没人读时，缓冲区写满后子进程会卡住。KVMux 应该把子进程的 stderr 设为 `SDL_PROCESS_STDIO_NULL`。这样既不会阻塞，也满足不记录文本的要求 [@kvmux-integration]。
3. **stdout 读取是非阻塞的。** 用 `SDL_PROCESS_STDIO_APP` 创建子进程时，SDL 给的 stdout 流是 "a non-blocking SDL_IOStream" [@kvmux-integration]。`SDL_ReadProcess` 会等到进程结束才返回，常驻进程用不了它。OCR worker 线程需要自己循环读取：没有数据时短暂休眠，读到换行符就切出一条消息。这个循环只在 worker 线程里运行，不影响主线程。

库的选择 [@jsonrpc-libs]：

- Python 服务端用 `jsonrpcserver`（PyPI 5.2.0，2026-11-06 发布）。它的 `dispatch(request_string)` 接收一个请求字符串，返回一个响应字符串，格式错误的请求和方法里抛出的异常都会转成 JSON-RPC 错误响应。它不管传输，自己写一个“按行读 stdin，调 `dispatch`，结果写回协议 fd”的循环就行。`pygls` 是完整的 language server 框架，用在这里太重。`python-lsp-jsonrpc` 自 2023 年 9 月以来没有发布新版本，而且用的是 LSP 分帧。
- C++ 客户端不引入专门的 JSON-RPC 库，用仓库里已有的 `nlohmann_json` 组装请求、解析响应。客户端只需要做两件事：拼一个带 `jsonrpc`、`method`、`params`、`id` 的对象，再从响应里取出 `result` 或 `error`。JSON-RPC 库主要省的是服务端分发的代码，客户端用不上。C++ 的 `json-rpc-cxx` 最新发布是 2024-10 的 v0.3.2，之后再没有更新，引入它省不了多少代码。

### 6.5 为什么不用 HTTP

PaddleOCR 自带 HTTP 服务，所以 HTTP 看起来像是现成的选择 [@paddleocr-install-serving]。但对 KVMux 来说，它要多付出三样东西：一个 HTTP 客户端依赖、一个对本机所有进程开放的端口，以及一个 KVMux 管不到的服务生命周期。HTTP 唯一的好处是能调用别的机器上的 GPU，而这件事可以放在 `kvmux-ocr` 内部完成：`kvmux-ocr` 自己作为 HTTP 客户端，去调用局域网里的 vLLM 服务或 PaddleOCR 服务，KVMux 和 `kvmux-ocr` 之间仍然走 stdio。这样“是否离开本机”这个决定完全由 `kvmux-ocr` 的配置决定，KVMux 的代码不用动。

### 6.6 程序放在哪里，用什么语言

能输出 Markdown 的 pipeline 都是 Python（第 3 章），所以 `kvmux-ocr` 用 Python 写最直接。它不进 KVMux 的 CMake 构建，也不进 KVMux 的发布包，可以单独放一个仓库，或者放在本仓库的 `tools/kvmux-ocr/` 下，自带 `pyproject.toml`。这两种放法只影响维护方式，不影响接口，由你决定。用 C++ 写 `kvmux-ocr` 只在一种情况下合理：只要纯文本，用 Tesseract 或 PP-OCR 加 ONNX Runtime 就能满足。这时它也可以继续作为独立进程，KVMux 这边的接口不用变。
