## 5. KVMux 侧集成

### 5.1 数据流

```mermaid
flowchart LR
  A[预览画面<br/>拖选区域 / 滚动截图] -->|FrameCrop| B[Recording worker<br/>裁剪, 写临时 PNG]
  B --> C[OCR worker<br/>SDL_CreateProcess<br/>SDL_ReadProcess]
  C -->|argv: 图片路径| D[外部命令<br/>paddleocr doc_parser / pp_structurev3]
  D -->|stdout: Markdown| C
  C -->|结果 + 退出码| E[主线程<br/>结果窗口, SDL_SetClipboardText]
  C -->|结束后| F[删除临时 PNG]
```

图 1：OCR 数据流。只有 E 在主线程上运行，B 和 C 都在后台线程上运行，D 是独立的进程。

和现有代码相比，新增的部分有四处，都不引入新接口，也不引入新依赖 [@kvmux-integration]：

1. **输入**：复用 `commit_region` 得到的 `FrameCrop` 和滚动拼接出来的长图。OCR 不走 JPEG，改用 `SDL_SavePNG` 写一张临时 PNG。原因见 2.2 节。
2. **执行**：新增一个 OCR worker 线程，用 `SDL_CreateProcessWithProperties` 启动配置好的命令，把 PNG 路径作为参数传进去，stdin 和 stdout 接管道，stderr 设为 `SDL_PROCESS_STDIO_NULL`。`SDL_CreateProcess(args, true)` 只接管 stdin 和 stdout，stderr 默认继承 KVMux 自己的 stderr，子进程打印的内容会出现在 KVMux 的控制台上。`SDL_ReadProcess` 会一直阻塞到子进程退出，同时读走全部 stdout，所以不能在主线程上调用。头文件注释也说明，打开了管道却不去读，子进程可能因为输出缓冲区写满而永远卡住，`SDL_ReadProcess` 一次读完正好避免这个问题。同一时间只运行一个 OCR 任务，任务正在执行时，再点 OCR 按钮无效。这与 KVMux 用容量为 1 的 mailbox 的做法一致，不排队。
3. **输出**：worker 把结果交回主线程，主线程打开一个只读的结果窗口，用户确认后再调用 `SDL_SetClipboardText`。子进程退出码不为 0 时，只显示“识别失败”和退出码。stderr 已经丢弃，因为里面可能夹带识别出的文本；排查问题时，直接在终端里手动运行这条命令。
4. **配置**：在现有的 JSON 配置里只加一个字段，就是命令模板，例如 `["paddleocr","doc_parser","--input","{image}","--pipeline_version","v1.8", ...]`，按 argv 数组存，不经过 shell 拼接。这个字段为空时，不显示 OCR 入口。

`paddleocr` 的 CLI 会把结果保存成文件，也会打印到终端，但我没有查到能让它“只把 Markdown 写到 stdout”的参数 [@paddleocr-install-serving]。所以实际接的多半是一个十几行的包装脚本：调用 PaddleOCR 的 Python API，然后 `print(res.markdown)`。这个脚本属于用户环境，不进 KVMux 仓库，KVMux 只约定一件事：stdout 输出 UTF-8 Markdown，退出码 0 表示成功。如果你打算自己写一个 OCR 程序来代替这个脚本，接口怎么定，见第 6 章。PaddleOCR 也可以以 HTTP 服务的形式运行，响应里有 `markdown.text` 字段，但走 HTTP 需要给 KVMux 加 HTTP 客户端和 Base64 处理，所以子进程方式更省事。

### 5.2 取消和生命周期

OCR 运行时，用户可以按 Esc 取消，KVMux 退出时也要取消。两种情况都调用 `SDL_KillProcess`，再 `SDL_DestroyProcess`，然后删除临时 PNG。OCR 不碰 `InputRouter` 和 `ControlSink`，所以不需要接入公共的释放路径，焦点丢失和窗口最小化也不需要取消它。

### 5.3 不做的事

- 不把 OCR 结果自动键入目标机。OCR 的输出可能有幻觉（见第 7 章），自动打字会把错误字符直接送进目标系统。
- 不加 `OcrEngine` 抽象层，也不在进程内加第二套引擎。外部命令本身就是替换点。
- 不记录识别文本，不保留中间图片，不缓存结果。

### 5.4 长图

滚动拼接的长图可能有几千像素高。PP-DocLayoutV4 和 PP-StructureV3 在超高图像上表现如何，我没有查到资料 [@paddleocr-vl-1-8-docs]。PaddleOCR 默认只处理 PDF 的前 10 页，这条限制只针对 PDF 输入，对单张图片是否有影响，我没有查到 [@paddleocr-install-serving]。比较稳妥的做法是在包装脚本里把长图按固定高度、带少量重叠切成几段，逐段识别后再把 Markdown 拼起来。这个逻辑放在脚本里，不放进 KVMux，是否需要等实测再决定。
