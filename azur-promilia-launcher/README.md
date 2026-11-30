# 蓝色星原启动工具

Windows x64 便携式启动器。

## 使用

1. 解压到可写目录，运行 AzurPromiliaLauncher.exe。
2. 选择游戏目录的 AzurPromilia.exe。启动程序可选择游戏或官方启动器。
3. 在 ReShade 区域点击「下载 / 修复」安装 OpenHoYoShade V3.0.0-Beta.9，或选择已有 inject.exe。
4. 在「管理 ReShade」中打开插件、着色器、纹理、预设及框架目录，或切换至本地框架。
5. 启用 ReShade 注入并点击启动游戏。

直接启动游戏时自动添加 `-start=azurpromilia_launcher`，额外参数按需填写。官方启动器使用填写的参数。

本地框架存放于工具目录下的 OpenHoYoShade；下载包校验 SHA-256，重新安装时保留现有插件、着色器、预设及 ReShade.ini。现有外部框架路径可继续使用。NR、FG 及运行库由所选框架的插件管理。第三方图形插件可能受到游戏反作弊规则限制，请确认游戏允许使用。

## 自动等待

启用 ReShade 注入，并勾选「自动等待游戏启动」。状态显示等待游戏启动后，可从官方启动器或本工具进入游戏。游戏退出后工具恢复等待；窗口最小化时继续运行。已运行的游戏不会触发新的注入器启动。关闭自动等待可停止尚未使用的注入器；退出工具结束等待。

OpenHoYoShade Beta.9 启动时会检查并结束同名进程，因此请在工具显示等待游戏启动之后启动游戏，避免与注入器初始化同时启动。第三方组件是否成功初始化以本次 ReShade.log 为准。

## 构建

```powershell
cmake -S azur-promilia-launcher -B build-azur -A x64
cmake --build build-azur --config Release
```

输出：build-azur/Release/AzurPromiliaLauncher.exe。
