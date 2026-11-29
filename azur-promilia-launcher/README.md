# 蓝色星原启动工具

Windows x64 便携式启动工具。使用现有的 OpenHoYoShade 注入器和 ReShade 配置。

## 使用

1. 解压启动工具到可写目录，运行 AzurPromiliaLauncher.exe。
2. 选择游戏目录的 AzurPromilia.exe。
3. 选择官方启动器程序（也可选择游戏程序；直接启动游戏时自动添加 `-start=azurpromilia_launcher`；其他启动参数按需填写）。
4. 选择已经配置完成的 OpenHoYoShade inject.exe；其同目录应有 ReShade64.dll。已有 NyaRu HoYoShade 安装目录会自动识别。
5. 启用 ReShade 注入后点击启动游戏。如果出现官方启动器，点击其中的开始游戏。

直接启动游戏时，必需参数自动添加，无需手动填写；官方启动器仅接收手动输入的参数。

启动器等待注入器就绪后启动所选程序，并通过游戏进程及新的 ReShade.log 检查初始化。设置与启动日志存放在工具自身目录。NR、FG 及其运行库由现有 ReShade 组件管理。第三方图形插件可能受到游戏反作弊规则限制，请确认游戏允许使用。

## 构建

在 Windows Visual Studio 2022 C++ 环境执行：

```powershell
cmake -S azur-promilia-launcher -B build-azur -A x64
cmake --build build-azur --config Release
```

输出：build-azur/Release/AzurPromiliaLauncher.exe。
