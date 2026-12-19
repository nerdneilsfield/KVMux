[English](README.md) | [简体中文](README.zh-CN.md)

![KVMux](assets/branding/banner.png)

# KVMux

View and control another computer through a USB capture card and a CH9329
keyboard/mouse controller. Attach both to the GUI computer, or run
`kvmux-relay` on another computer and connect over a trusted LAN. The capture
card and the CH9329 can be on different computers. The target computer does
not need KVMux installed.

## What you need

- A USB capture card connected to the target's video output.
- A CH9329 control cable or board, with its serial side connected to the
  computer running KVMux or the relay, and its USB HID side connected to the target.
- A computer running the desktop GUI. Hardware that is not plugged into that
  computer needs a relay computer on the trusted LAN.

```text
Target video output ──> USB capture card ──> KVMux computer
Target USB HID      <── CH9329           <── serial adapter

On one computer: the desktop GUI owns the capture card and the CH9329
Over LAN:        kvmux-relay on the hardware computer <── LAN ──> desktop GUI
```

This is a hardware KVM, not software screen sharing. Capture modes depend on
your capture card. See the [hardware guide](docs/hardware-validation.md) for
identifying the capture and serial devices.

## Get KVMux

Build from source using the [build guide](docs/building.md). The repository's
[Release](.github/workflows/release.yml) workflow builds Windows, macOS and
Linux packages for each `v*` tag and attaches them to a draft GitHub Release; it
runs no tests. The test CI (`ci.yml`) is disabled. You need a C++20 compiler, CMake, Ninja and FFmpeg development
libraries, including avformat. Windows builds require an MSVC developer shell.

On macOS with a C++20 compiler and CMake installed, install Ninja and FFmpeg
with Homebrew, then build Release from the repository root:

```sh
brew install ninja ffmpeg
cmake --preset macos-release
cmake --build --preset macos-release
open build/macos-release/kvmux.app
```

The build guide lists Linux, Windows, Release and headless presets. For
common development tasks, the root Makefile detects the host preset:

```sh
make dev                 # configure and build Debug
make test                # build Debug and run tests
make lint                # formatting and static-analysis checks
make release HEADLESS=1  # headless Release build
make help                # all commands and options
```

Set `JOBS=N` to limit parallel builds. The lint tools are found on `PATH`; on
macOS, Homebrew LLVM is also detected automatically.

macOS Developer ID signing and notarization are not complete. Windows/Linux hardware
coverage, sustained performance and long-session stability remain incomplete;
see the [verification record](docs/acceptance.md) before choosing hardware.

## Use local hardware

1. Connect the capture card and CH9329 serial adapter to the GUI computer.
   On macOS, allow camera access for local capture. On Linux, your user needs
   permission to open the video device and serial port.
2. Open **连接设置**. Leave **视频源** on **本地设备**. Choose
   **采集设备** and **采集模式**, then select **开始预览**. If a newly connected capture device is missing, select **刷新设备列表**.
3. Leave **控制目标** on **本地串口**. Choose **串口** and
   **波特率**, then select **连接串口**. The default is **9600**; use the
   actual rate configured on your CH9329.
4. Wait for fresh video and ready control. The connection popup closes when
   both are ready. Click the video to capture keyboard and mouse input; this
   first click is not sent to the target.

## Type ASCII text

Use the local text or paste field to enter text, then choose **输入 ASCII 文本**. This is
an explicit simulated typing action; it does not forward SDL text input.
KVMux accepts only US-keyboard-layout printable ASCII plus Tab and Enter.
It rejects any other character before typing starts and offers a one-click
**移除不支持的字符** action that retains the supported US ASCII, Tab, and
Enter characters. Choose **输入 ASCII 文本** again after removing them. Keep the target
focused and using a US keyboard layout, because the target interprets the
simulated key presses.

Typing is paced and bounded. Cancel, a non-modifier key press or the Host key,
stale video, a lost link, and shutdown stop the rest and release keys held for
the paste. Pasting continues when you switch apps with Cmd+Tab or Alt+Tab, press a modifier other than the Host key, or minimize the window. Clipboard content stays local and
is neither persisted nor logged. **输入 ASCII 文本** rejects every non-ASCII
character. Wubi input is not implemented.

## Type Chinese text on a Windows target

Choose **输入 → 粘贴中文（Windows 十六进制）**. **输入 ASCII 文本** does not use
this path.

On the Windows computer that receives the keys, for the signed-in user, then
sign out and sign in:

```text
reg add "HKCU\Control Panel\Input Method" /v EnableHexNumpad /t REG_SZ /d 1 /f
```

Turn NumLock on. If the registry value has no effect, restart Windows. The
input method must pass these keys. KVMux does not edit the registry or press
NumLock. Focus Notepad++ or a plain Win32 edit. The Windows 11 Notepad with
the Markdown toolbar opens its insert-link window on this sequence.

Control must be **本地串口** and **已就绪** (ready). Relay control refuses this paste.
NumLock off, or not yet read, sends no keys. The character limit is 65536.

Tab, Enter, and printable US ASCII use the ASCII keys. Other characters in the
Basic Multilingual Plane use the Windows hex sequence. Invalid UTF-8, a
surrogate, a character above that plane, or a control other than Tab and Enter
rejects the whole paste. The dialog shows the counts and does not show the
text.

Focus loss and minimize do not cancel a running paste. Cancel, a non-modifier key press or the Host key,
stale video, a lost link, an ACK timeout, a device fault, shutdown, and sleep
still cancel it and release Left Alt. A lost link is not reported as a
confirmed release. Logs record counts, phase, and the cancel reason only.

## Capture screenshots and recordings

Open **媒体** in the menu bar or the floating KVMux logo menu.
A screenshot saves the native decoded video only—never menus, the mouse
pointer, or the status overlay—to your system **Downloads** folder as
`kvmux_YYYYMMDD_HHMMSS.jpeg`. If that name already exists, KVMux adds a suffix.

**全屏截图** saves the whole frame. **区域截图** saves
the saved region. **全屏录制** records the whole frame as an
H.264 MP4 in **Downloads**, with the same time-based name, and does not need a
region. **区域录制** records the saved region. Confirming a region
snaps each edge to an even pixel. A result under 2×2 pixels is not saved.
A disabled menu item explains what is missing. After a screenshot or recording is saved, its filename appears for four seconds.

Choose **选择区域**, then drag. Click **确认** or press Enter to save.
Escape or **取消** leaves without saving. Pointer events during selection stay
on this computer. The Host key stays local. The outline stays until **清除选区**.

**开始滚动截图** needs a saved region and only scrolls downward. When a
control connection is ready, KVMux activates control and samples fresh frames
for half a second after each downward wheel step. A brief video stall pauses sampling without discarding the image. After a new relay session starts, save the existing image before starting another scrolling screenshot.
The status bar shows the
stitched height. Press Host to release control and choose **完成** or **取消**.
When no control connection is available,
KVMux automatically enters passive scrolling mode: draw the region inside the
scrollable content area (avoiding full-width sticky headers/footers), scroll
on the target machine using its own input, and use **完成** / **取消** in
the status bar (or menu) when done; window focus loss does not cancel passive
scrolling. **Finish scrolling screenshot** saves one JPEG. Escape cancels.

**Pause**, **Resume**, and **Stop** remain. **Stop** waits for the file.
Screenshots and recordings stay on this computer.

H.264 MP4 recording needs FFmpeg H.264. KVMux shows the error if it is missing.
The writer keeps the latest frame and can drop frames under load.

## Connect over LAN

**Use a trusted LAN only.** The relay has no authentication or encryption.
Anyone who can reach the relay ports can attempt to control the target. Do not
expose these ports to the Internet.

The GUI chooses **视频源** and **控制目标** separately. A relay
with both devices accepts one client at a time for video, control, or both.
If the client requests a capability the relay lacks, the GUI shows
`角色不匹配`.

1. On the Windows or Linux computer attached to the hardware, build and start
   the relay using the [LAN quick start](docs/lan-relay.md). For a Linux Debug
   headless build with one capture card and one recognized serial adapter on
   the same computer:

   ```sh
   build/linux-debug-headless/kvmux-relay --serve
   ```

   If automatic selection fails, use the guide's device-list commands to select
   the capture mode and serial port explicitly.
2. Allow inbound UDP **17000** (control) and **17001** (video) on that relay,
   restricted to your intended LAN. A control-only relay listens on the control
   port only. A video-only relay still listens on both ports.
3. In the GUI, open **连接设置**. For this combined relay, set **视频源** and **控制目标** to **中继**. Select **视频与键鼠控制共用中继** and enter its LAN address in **中继地址**. The default
   **控制端口** is `17000` and **视频端口** is `17001`.
4. Select **连接中继**. Wait for fresh video and ready control, then click
   the video to capture input. Only one controller is supported.

After 10 seconds without a relay heartbeat, the GUI automatically tries to
establish a new session. Click the video again to take control. In **连接设置**,
choose **重新连接** to retry immediately or **断开中继** to stop retrying.

The capture card and the CH9329 can be on different computers. These three
GUI combinations have no recorded hardware run and no recorded manual GUI
session. `--no-capture` and `--no-serial` cannot be combined.

1. Local capture, remote CH9329. On the serial computer:

   ```sh
   build/linux-debug-headless/kvmux-relay --serve --no-capture --serial "/dev/ttyUSB0" --baud 9600
   ```

   GUI: **视频源** **本地设备**, **控制目标** **中继**.
2. Video from one relay and keyboard/mouse through another. On the capture
   computer, `--serve --no-serial`; on the serial computer, the `--no-capture`
   command above. GUI: both selectors **中继**, with a different host or a
   different control port.

   ```sh
   build/linux-debug-headless/kvmux-relay --serve --no-serial --device "/dev/video0" --mode-index 0
   ```

3. Video from a relay, CH9329 on the GUI computer. Use the `--no-serial`
   command above on the capture computer. GUI: **视频源** **中继**,
   **控制目标** **本地串口**.

A control-only relay trusts the GUI's picture-freshness claim. It does not see
the picture. A video-only relay still listens on the control port for the
handshake. See
[LAN relay setup](docs/lan-relay.md#put-the-capture-card-and-the-ch9329-on-different-computers)
for ports, role matching, and the same unverified status.

MJPEG pass-through is the default network video format. Raw capture supports four explicit profiles: `--encoding h264-quality|h264-size|h265-quality|h265-size`. See [LAN relay setup](docs/lan-relay.md#choose-h264h265-encoding)
for encoder requirements and the GUI's **视频解码** setting.

## Release input and open the menu

Press the **Host key** to return to Preview. It is never sent to the target.
The defaults are **Right Command** on macOS and **Right Control** on Windows/Linux.
In **输入 → 键盘与鼠标**, you can instead choose **右 Control** on macOS or
**右 GUI** on Windows/Linux.

The top menu hides while input is captured or recovering. Click the translucent
KVMux logo floating button to release input and open its menu. Drag the button
to move it without sending that drag to the target. In **相对移动** mouse mode,
press Host to unlock the pointer first. A stale second screen releases relative
control on that screen without interrupting a paste or control on the main screen.
Press **F11** in preview to toggle fullscreen. Move to the top edge
after release to show the top menu. **显示状态栏** toggles the bottom metrics;
the floating position and overlay visibility are not saved.

Open **工具 → 连接检查** to check video, control and sharing status, or
**实时诊断** for detailed counters. **编解码性能测试** runs a local 4K codec
test on synthetic frames. Closing the panel keeps it running. Use **取消测试** to stop it. The results exclude capture, network and display time.
**帮助** contains the quick guide and **关于 KVMux**.

System-reserved shortcuts may stay on your own computer. Use **发送 Ctrl+Alt+Del**
or **发送 Alt+Tab** in **输入** when needed. If input stays held after a
serial-link failure, software cannot confirm its release; reconnect the target's
USB HID cable if needed. For video, input or serial problems, see
[LAN troubleshooting](docs/lan-relay.md#troubleshooting-video-appears-but-input-does-not-work).

## Further reading

- [Build options and dependencies](docs/building.md)
- [LAN configuration and troubleshooting](docs/lan-relay.md)
- [Configure CH9329 baud rate on Linux](docs/ch9329-baud.md)
- [Hardware identification](docs/hardware-validation.md) and [verification status](docs/acceptance.md)
- [Technical design](docs/design/kvm-technical-design-v1.md) for contributors
