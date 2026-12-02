# 游戏启动管理器

Windows x64 · WinUI 3 · Windows App SDK 1.7

添加配置并选择游戏程序；如需官方启动器，在启动程序与参数中选择相应可执行文件并填写参数。配置名称、游戏路径、启动参数、ReShade 和自动等待分别保存。配置切换不会停止其他配置的等待状态。

每个配置可使用独立的本地 OpenHoYoShade 框架，也可选择外部注入器。第三方图形组件应符合对应游戏的使用规则。启用自动等待后，等待框架就绪再启动游戏。

## 目录

```
GameLauncher.exe
resources.pri
data/
  configs/
  logs/
  updates/
  settings.json
OpenHoYoShade/
  {配置 ID}/
```

软件启动时和每小时检查更新，可在设置中手动检查并选择 GitHub 或 GitCode。发行包使用 SHA-256 校验，安装失败自动回滚。

## 构建

使用 Visual Studio 2022、Windows App SDK 1.7 和 C++/WinRT，构建 `src/GameLauncherNative.sln` 的 Release x64 配置。
