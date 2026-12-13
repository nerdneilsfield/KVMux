# Windows.Media.Ocr (OcrEngine)
- 引用：Microsoft Learn, OcrEngine https://learn.microsoft.com/en-us/uwp/api/windows.media.ocr.ocrengine (updated 2025-11-21) ；OcrResult；MaxImageDimension；AvailableRecognizerLanguages；Windows.Media.Ocr Namespace https://learn.microsoft.com/en-us/uwp/api/windows.media.ocr ；Language FOD https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/features-on-demand-language-fod 。2026-12-13。
- 阅读程度：部分页面（API 页全文级，FOD 页）
- 主张：Windows 10 起的内置 OCR；结果为 行→词，词带包围盒；需安装对应语言的 OCR 语言包；无版面/Markdown。
- 证据：
  - OcrResult.Lines → OcrLine.Words → OcrWord（文本、尺寸、位置）；OcrResult.Text、TextAngle（顺时针旋转角度）。
  - 静态属性 OcrEngine.MaxImageDimension 存在，页面不给数值（未查到具体数字）。
  - AvailableRecognizerLanguages 页注：“A language pack must be installed on the device to be used. A user can install new OCR language packs through Windows Settings.”
  - FOD 页：OCR 为语言 FOD 之一，能力名示例 Language.OCR~~~fr-FR~0.0.1.0，依赖同语言 Basic 包。zh-CN 的 OCR 包是否存在、具体语言列表：该页未列（指向 xlsx，未打开）。
  - 命名空间页：Windows.Media.Ocr 只支持“有包标识（package identity）的桌面应用”，即 MSIX 打包。
  - 方法：TryCreateFromLanguage、TryCreateFromUserProfileLanguages、RecognizeAsync(SoftwareBitmap)、IsLanguageSupported。C++/WinRT 声明在页面中均有。
- 局限：包标识要求对非打包的 CMake/Ninja 桌面程序是个障碍，是否可用“稀疏包”或未打包调用本次未验证；MaxImageDimension 数值、中文识别质量、速度均未查到；没有 Windows 之外的用途。
- 可信度：高（官方文档），但支持语言与最大尺寸未查到。
- 与 KVMux 相关的点：零额外依赖，输出为行/词/框，适合给 KVMux 拼文本；中文需用户装 OCR 语言包（Windows 设置），KVMux 需要检测并提示；要确认非 MSIX 应用能否调用，否则要打包或另寻路。

- 主线程核验（2026-12-13）：命名空间页 Remarks 原文 "APIs in the Windows.Media.Ocr namespace are only supported for desktop apps with package identity." "This means that the app is installed and run from an MSIX package." OcrEngine 页 Requirements：Windows 10 (10.0.10240.0)，UniversalApiContract v1.0；MaxImageDimension 无数值。未打包程序实际能否调用未验证。
