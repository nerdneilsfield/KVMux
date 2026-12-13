[English](README.md) | [简体中文](README.zh-CN.md)

![KVMux](assets/branding/banner.png)

# KVMux

通过 USB 采集卡查看另一台电脑的画面，并用 CH9329 控制它的键盘和鼠标。
采集卡和 CH9329 可以都接在运行 GUI 的电脑上，也可以由另一台电脑上的
`kvmux-relay` 经可信局域网提供。二者还可以分开放在不同电脑上。
被控电脑无需安装 KVMux。

## 准备硬件

- USB 采集卡，连接被控电脑的视频输出。
- CH9329 控制线或开发板。串口端连接运行 KVMux 或中继程序的电脑，USB HID 端连接被控电脑。
- 运行桌面 GUI 的电脑。没有直接插在这台电脑上的硬件，需要一台处于可信局域网中的中继电脑。

```text
被控电脑视频输出 ──> USB 采集卡 ──> KVMux 电脑
被控电脑 USB HID <── CH9329     <── 串口适配器

同一台电脑：桌面 GUI 使用采集卡和 CH9329
局域网：    硬件电脑运行 kvmux-relay <── 局域网 ──> 桌面 GUI
```

KVMux 使用外接硬件，不是软件屏幕共享工具。可用的采集模式取决于采集卡。
识别采集设备和串口适配器的方法见[硬件指南](docs/hardware-validation.md)。

## 获取 KVMux

按[构建指南](docs/building.md)从源码构建。仓库的 [Release](.github/workflows/release.yml) workflow
在推送 `v*` tag 时构建 Windows、macOS 和 Linux 安装包，并附在 GitHub Release 草稿上，不跑测试。测试用的 CI（`ci.yml`）已停用。构建需要 C++20 编译器、CMake、Ninja 和 FFmpeg 开发库（包括 avformat）。
Windows 构建需要在 MSVC 开发者命令行中运行。

macOS 用户安装 C++20 编译器和 CMake 后，可用 Homebrew 安装 Ninja 和 FFmpeg，
再从仓库根目录构建 Release 版本：

```sh
brew install ninja ffmpeg
cmake --preset macos-release
cmake --build --preset macos-release
open build/macos-release/kvmux.app
```

构建指南也列出了 Linux、Windows、Release 和无界面中继的预设。
macOS Developer ID 签名和公证尚未完成。Windows/Linux 硬件覆盖、持续性能和长时间运行稳定性仍未完成验证；
选择硬件前可查看[验证记录](docs/acceptance.md)。

## 使用本地硬件

1. 将采集卡和 CH9329 串口适配器接到运行 GUI 的电脑。
   macOS 本地采集需要允许摄像头访问；Linux 用户需要有权打开视频设备和串口。
2. 打开 **Connections**。**Video source** 保持 **Local device**。设置
   **Capture device**（采集设备）和 **Capture mode**（采集模式），然后选择
   **Start preview**。
3. **Control target** 保持 **Local serial**。设置 **Serial port**（串口）和
   **Baud rate**（波特率），然后选择 **Connect serial**。默认波特率为 **9600**；
   如果 CH9329 已改过配置，请使用它的实际波特率。
4. 等待实时画面和控制连接就绪。两者就绪后，连接弹窗会自动关闭。
   单击视频区域即可接管键盘和鼠标；这次激活单击不会发送给被控电脑。

## 输入 ASCII 文本

在本地文本或粘贴输入框中填入内容，然后选择 **Type**。这是一次需要明确发起的模拟输入，
不会转发 SDL 文本输入。KVMux 只接受美式键盘布局的可打印 ASCII 字符，以及 Tab 和 Enter；
其他字符会在输入开始前被拒绝，并可一键选择 **Remove unsupported**；该操作会保留受支持的
美式 ASCII、Tab 和 Enter 字符。移除后请再次选择 **Type**。请让被控电脑的目标输入框保持焦点，
并使用美式键盘布局，因为被控电脑会按模拟的按键解释文本。

输入有固定节奏和上限。取消、按键（含 Host 键）、画面过期、链路丢失和退出会停掉剩余文本并释放已按下的键。失焦和最小化不取消正在进行的粘贴。剪贴板只留在本机，不记录日志。
**Type ASCII** 拒绝任何非 ASCII 字符。五笔没有实现。

## 向 Windows 目标输入中文

选择 **输入 → Chinese paste (Windows hex)**。**Type ASCII** 不走这条路径。

在接收按键的那台 Windows 上，为当前登录用户执行下面的命令，然后注销并重新登录：

```text
reg add "HKCU\Control Panel\Input Method" /v EnableHexNumpad /t REG_SZ /d 1 /f
```

打开 NumLock。注册表没有效果时再重启。输入法必须放行这些按键。KVMux 不改注册表，也不代按 NumLock。焦点放在 Notepad++ 或普通 Win32 编辑框上。带 Markdown 工具栏的 Win11 新版记事本会在序列开头打开「插入链接」。

控制目标必须是 **Local serial** 且已经 Ready。Relay 拒绝这种粘贴。NumLock 关闭或尚未读到时不发送按键。字符上限是 65536。

Tab、Enter 和可打印的美式 ASCII 走 ASCII 按键。BMP 内的其他字符走 Windows 十六进制序列。非法 UTF-8、代理项、BMP 以外的字符，以及 Tab 和 Enter 以外的控制字符，整段拒绝。对话框显示个数和原因，不显示文本。

失焦和最小化不取消正在进行的粘贴。取消、按键、画面过期、链路丢失、ACK 超时、设备故障、退出和休眠仍取消，并松开左 Alt。链路已经丢失时，不把释放报成已确认。日志只记录计数、阶段和取消原因。

## 截图与录制

在顶部 **媒体** 菜单，或 KVMux 标志悬浮按钮打开的菜单里操作。截图只保存原生解码后的视频，
不会包含菜单、鼠标指针或状态显示；文件保存到系统的 **Downloads** 文件夹，命名为
`kvmux_YYYYMMDD_HHMMSS.jpeg`。如有同名文件，KVMux 会添加后缀。

**Screenshot: Full screen** 保存整帧。**Screenshot: Region** 保存已确认的区域。
**Recording: Full screen** 把整帧录成 H.264 MP4，不需要先选区域。
**Recording: Region** 只录已确认的区域。确认区域时每条边对齐到偶数像素。小于 2×2 像素不保存。灰色菜单项会说明缺什么。
文件在 **Downloads**，命名规则与截图相同。**Pause**、**Resume**、**Stop** 仍然可用；
**Stop** 会等文件写完。截图和录制只留在本机。

**Select region** 之后拖动选区。点 **确认** 或按 Enter 保存，Esc 或 **取消** 不保存。选区过程中的鼠标留在本机。Host 键只在本机起作用。轮廓保留到 **Clear region**。**Start scrolling screenshot** 需要已保存的区域，并且只向下滚。控制连接就绪时沿用原模式（激活控制，每次向下滚轮取下一帧新画面）；无可用控制连接时自动进入被动滚动模式（框选时尽量避开吸顶/吸底固定栏，仅框在滚动内容区内），由被控机自身操作向下滚动，窗口失焦不会打断拼接，可通过状态栏或菜单中的 **Finish** / **Cancel** 结束或取消。按 Esc 取消，完成后保存为一张 JPEG。

H.264 MP4 需要 FFmpeg 的 H.264。没有时界面显示错误。写入器只留最新帧，负载高时会丢帧。

## 通过局域网连接

**仅在可信局域网中使用。** 中继没有身份认证或加密。
任何能访问中继端口的人都可能尝试控制被控电脑，不要将这些端口暴露到互联网。

GUI 分别选择 **Video source** 和 **Control target**。同时提供视频和键鼠的中继
每次只接受一个客户端。客户端可以只接收视频、只控制键鼠，或同时使用两者。
如果中继不提供所请求的功能，GUI 会显示 `角色不匹配`。

1. 在连接硬件的 Windows 或 Linux 电脑上，按[局域网快速入门](docs/lan-relay.md)构建并启动中继。
   对于已构建的 Linux Debug 无界面版本，如果采集卡和可识别的串口适配器在同一台电脑上，可运行：

   ```sh
   build/linux-debug-headless/kvmux-relay --serve
   ```

   如果自动选择失败，按指南列出设备，再明确指定采集模式和串口。
2. 在这台中继电脑的防火墙中允许 UDP **17000**（控制）和 **17001**（视频）入站，
   并将访问范围限制在预期的局域网内。只做键鼠的中继只监听控制端口。
   只出视频的中继仍然同时监听控制端口和视频端口。
3. 在 GUI 中打开 **Connections**。对于这台同时提供视频和键鼠的中继，把
   **Video source** 和 **Control target** 都设为 **Relay**。勾选 **Use one relay for
   video and control**，在 **Relay host** 中填写它的局域网地址。**Control port**
   默认是 `17000`，**Video port** 默认是 `17001`。
4. 选择 **Connect relay**。等待实时画面和控制连接就绪，再单击视频区域接管输入。
   目前只支持一个控制端。

采集卡和 CH9329 可以放在不同电脑上。下面三种 GUI 组合都没有硬件实测记录，
也没有手动操作 GUI 的记录。`--no-capture` 和 `--no-serial` 不能同时使用。

1. 本机采集，键鼠走另一台电脑。在串口电脑上：

   ```sh
   build/linux-debug-headless/kvmux-relay --serve --no-capture --serial "/dev/ttyUSB0" --baud 9600
   ```

   GUI：**Video source** 选 **Local device**，**Control target** 选 **Relay**。
2. 一台中继只出视频，另一台只做键鼠。采集电脑使用 `--serve --no-serial`，
   串口电脑使用上面的 `--no-capture` 命令。GUI 两个选择器都选 **Relay**，
   主机不同，或者控制端口不同。

   ```sh
   build/linux-debug-headless/kvmux-relay --serve --no-serial --device "/dev/video0" --mode-index 0
   ```

3. 视频来自中继，CH9329 接在 GUI 电脑上。采集电脑使用上面的 `--no-serial`
   命令。GUI：**Video source** 选 **Relay**，**Control target** 选 **Local serial**。

只做键鼠的中继信任 GUI 对画面是否新鲜的声明，它自己看不到画面。
只出视频的中继仍用控制端口完成握手。端口、角色匹配和未验证状态见
[局域网配置](docs/lan-relay.md#put-the-capture-card-and-the-ch9329-on-different-computers)。

网络视频默认使用 MJPEG。可选的 H.265 编码需要原始视频采集，不支持将 MJPEG 转码为 H.265。
编码器要求和 GUI 的 **Decode** 设置见 [H.265 配置](docs/lan-relay.md#choose-h265-encoding)。

## 释放输入与打开菜单

按 **Host 键**可退出接管，返回 Preview。Host 键不会发送给被控电脑。
macOS 默认使用 **右 Command**，Windows/Linux 默认使用 **右 Control**。
也可以在 **输入 → Keyboard and mouse** 中更改：macOS 可选 **Host: Right Control**，
Windows/Linux 可选 **Host: Right GUI**。

输入接管或恢复期间，顶部菜单会隐藏。单击半透明的 KVMux 标志悬浮按钮可释放输入并打开菜单，
拖动按钮可调整位置，拖动操作不会发送给被控电脑。在 **Relative** 鼠标模式下，需要先按 Host 键解锁指针。
全屏时，释放输入后将指针移到顶部边缘，也可显示顶部菜单。
在 **显示** 菜单中用 **Status overlay** 切换底部状态栏。悬浮按钮位置和状态栏开关不会保存。

**工具 → 连接检查 Doctor** 根据当前视频、控制和共享状态给出排查建议，**实时诊断 Diagnostics** 显示详细指标。
**性能测试 Benchmark** 使用合成画面测试本机 4K 编解码，结果不含采集、网络和显示耗时。
关闭面板后测试继续运行，点 **Cancel test** 可停止。**帮助** 菜单提供快速上手指南和版本信息。

系统保留的快捷键可能仍由本机处理。需要时，可使用 **输入** 菜单中的
**Send Ctrl+Alt+Del** 或 **Send Alt+Tab**。如果串口断开后被控电脑仍有按键或鼠标按钮处于按下状态，
软件无法确认释放是否送达；必要时重新连接被控电脑的 USB HID 线。
视频、输入或串口故障的排查方法见[局域网故障排查](docs/lan-relay.md#troubleshooting-video-appears-but-input-does-not-work)。

## 更多文档

- [构建选项与依赖](docs/building.md)
- [局域网配置与故障排查](docs/lan-relay.md)
- [Linux 下配置 CH9329 波特率](docs/ch9329-baud.md)
- [硬件识别](docs/hardware-validation.md)与[验证状态](docs/acceptance.md)
- 面向贡献者的[技术设计](docs/design/kvm-technical-design-v1.md)
