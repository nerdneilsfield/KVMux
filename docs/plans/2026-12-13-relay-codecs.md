# Relay 硬件编解码

范围为 Share 与 Remote 的 H.264 和 HEVC。复用 FFmpeg 的设备和帧接口，保持 MJPEG 透传、UDP 格式、单帧邮箱、250 ms 时限及输入释放规则。硬件不可用时 Auto 可在配置或首个输入被拒绝时回退，已接受输入后不得切换参考链。显式选择失败时返回错误。

| 顺序 | 改动和验收 | 进度 |
| --- | --- | --- |
| A | 在 codec_factory 和 FFmpeg 编码器选择平台后端。用合成 NV12 和 YUV420P 测首帧、强制 IDR、PTS、重置和有界积压，解码验证输出 | macOS 两种编码均通过 |
| B | 在 FFmpeg 解码器匹配设备格式，检查硬件帧并传回 CPU。验证两种编码、错误回退与显式选择 | macOS 回环和显式解码通过 |
| C | 接入 Share 状态和 Remote 选择，更新 LAN 指南。运行 Debug 构建、相关 CTest 和 lint | Debug、Release 构建和 16 项定向测试通过 |

macOS 选 VideoToolbox，Windows 选硬件 MFT 和 D3D11VA，Linux 优先已启用的 Jetson 编码，另按设备尝试 NVENC/CUDA 和 VAAPI。Linux ARM64 优先查找 JetPack 的 NVV4L2 解码器。硬件表面由 FFmpeg 引用持有。按 A、B、C 顺序验证，一起交付。跨平台和真机结果单独记录。

## 本机结果

Apple M5 Pro，macOS 27.2 (26B123)，FFmpeg 9.1，Release。运行 `kvmux-benchmark`，每种编码输入 300 帧 3840×2160 NV12 合成画面，目标 60 fps、40 Mbit/s。首帧单列，统计不含配置耗时。

| 编码 | 编码 P50 | 解码 P50 | 含线程交接 P50 / P95 | 首帧 | 吞吐 |
| --- | ---: | ---: | ---: | ---: | ---: |
| H.264 | 14.09 ms | 4.77 ms | 21.45 / 28.18 ms | 142.16 ms | 59.86 fps |
| HEVC | 15.17 ms | 3.65 ms | 21.88 / 25.55 ms | 56.45 ms | 59.92 fps |

编码使用 VideoToolbox 且禁用软件编码。解码输出 VideoToolbox 硬件上下文帧并读回 NV12，底层 Apple 解码会话的硬件属性未确认。未测采集卡、跨机网络、显示或物理输入延迟。Windows 和 Linux 仅在本机编译选择分支并验证缺少对应后端时的回退，目标系统、驱动与设备未验证。
