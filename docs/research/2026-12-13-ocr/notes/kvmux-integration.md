# KVMux 现有代码与设计约束（本仓库，2026-12-13 读取）

- 引用：KVMux 仓库 master@af06e11：`src/app/recording.hpp`、`src/app/recording.cpp`、`src/app/ui_state.hpp`、`src/app/ui_panels.cpp`、`third_party/SDL/include/SDL3/SDL_process.h`、`third_party/SDL/include/SDL3/SDL_surface.h`、`docs/design/kvm-technical-design-v1.md`、`docs/plans/2026-09-15-scrolling-screenshot.md`、`AGENTS.md`
- 阅读程度：相关段落全文
- 主张 / 证据：
  - 区域选择已存在：`ui_state.hpp:590` `commit_region` 把显示坐标换算成源帧像素 `FrameCrop`；只在 Preview 中可用，选区鼠标事件不进入 `InputRouter`（滚动截图计划 T1）。
  - `Recording` 是后台媒体 worker：`snapshot(frame, crop)` 在 worker 线程编码并写文件；`start_scroll/sample_scroll/finish_scroll` 做滚动拼接，输出一张长图，有像素/字节上限（`recording.hpp:151-200`，滚动截图计划）。
  - 输出格式是 JPEG：FFmpeg MJPEG 编码器，像素格式 `AV_PIX_FMT_YUVJ420P`（`recording.cpp:222-250`，`write_rgb_jpeg` 在 386 行）。4:2:0 色度子采样。
  - vendored SDL 为 `release-3.4.16`（`third_party/SDL/README.kvmux.md`）。提供 `SDL_SavePNG`（`SDL_surface.h:730`）和进程 API：`SDL_CreateProcess(args, pipe_stdio)`、`SDL_CreateProcessWithProperties`、`SDL_ReadProcess`（阻塞到进程结束，读全部 stdout 并给出退出码，非线程安全）、`SDL_WaitProcess(block)`、`SDL_KillProcess`（`SDL_process.h:106-414`）。头文件注释写明：开了管道却不读输出，子进程可能因输出缓冲满而永久阻塞。
  - 剪贴板：`ui_panels.cpp:273/392` 已用 `SDL_GetClipboardText` 做粘贴；还没有 `SDL_SetClipboardText` 的调用点。
  - 设计约束：可替换接口只有 `CaptureSource`、`ControlSink`（AGENTS.md）；UI 不等待捕获或串口事务；日志不记录输入文本、截图或视频（设计 §11）；配置为一个带 schema_version 的 JSON（设计 §11）；大运行库用 CMake 发现，不 vendor（AGENTS.md）；“剪贴板同步”在首版不做清单里，后续范围更新需带日期记录（设计 §1 第 27–29 行）。
- 局限：没有运行过 GUI；JPEG 对 OCR 的影响是推断，未测。
- 可信度：高（直接读代码与头文件）。
- 与 KVMux 相关的点：OCR 输入可以直接复用区域截图和滚动长图的产物；`SDL_ReadProcess` 是阻塞调用，必须放在 worker 线程；文本只进剪贴板和界面，不写日志。
- 补充（2026-12-13）：`SDL_GetProcessProperties` 文档写明，以 `SDL_PROCESS_STDIO_APP` 创建时，`SDL_PROP_PROCESS_STDOUT_POINTER` / `STDERR_POINTER` 是 “a non-blocking SDL_IOStream”，`SDL_PROP_PROCESS_STDIN_POINTER` 可写（`SDL_process.h` 240–262 行附近）。常驻子进程做双向通信时，读 stdout 要自己轮询或在专用线程上循环；`SDL_ReadProcess` 只适合一次性进程。
- 补充（2026-12-13）：`SDL_CreateProcess(args, pipe_stdio=true)` 等价于把 stdin、stdout 设为 `SDL_PROCESS_STDIO_APP`；`SDL_CreateProcessWithProperties` 中 stderr 默认 `SDL_PROCESS_STDIO_INHERITED`，可设为 `SDL_PROCESS_STDIO_NULL`（`SDL_process.h` 64–200 行）。
