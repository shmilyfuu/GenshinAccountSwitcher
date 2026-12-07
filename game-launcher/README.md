# 游戏启动管理器

Windows x64 · WinUI 3 · Windows App SDK 1.7

以管理员身份运行。添加配置并选择游戏程序；如需官方启动器，在启动程序与参数中选择相应可执行文件并填写参数。各游戏配置分别保存名称、路径、启动参数、ReShade 和自动等待状态。

左侧游戏配置支持拖动排序，排序、窗口位置和尺寸会自动保存。

每个配置拥有独立的 OpenHoYoShade 框架目录，名称根据游戏程序文件名分配。同名程序的配置使用数字后缀。亦可手动选择已有框架。安装、更新、修复和资源管理针对当前框架路径。第三方图形组件应符合对应游戏的使用规则。

安装时查询发行版本，优先复用通过 SHA-256 校验的本地发行包。框架设置完成及启动前检查游戏目录中的 ReShade.ini；修改已有配置前保存备份。

## 目录

```
GameLauncher.exe
app/
  GameLauncher.exe
  resources.pri
  Windows App SDK 运行时文件
data/
  configs/
  logs/
  recovery/
  updates/
  settings.json
components/
  OpenHoYoShade-<version>.zip
  OpenHoYoShade-<version>.zip.sha256
OpenHoYoShade/
  <game-executable-stem>/
```

软件启动时和每小时检查更新，可在设置中手动检查并选择 GitHub 或 GitCode。设置中的“接收测试版更新”控制是否接收测试版，选项保存在用户设置中。首次运行时默认由当前版本类型决定；升级后沿用已保存的选择。发行包使用 SHA-256 校验，更新时整体替换 app 目录及启动入口，安装失败自动回滚。正式发行包兼容 v0.3.2 的更新包布局校验；首次启动根据旧版发行包的文件路径和 SHA-256 清理已确认的旧程序文件及空资源目录。用户数据、框架和组件缓存保留。

## 构建

使用 Visual Studio 2022、Windows App SDK 1.7 和 C++/WinRT，构建 `src/GameLauncherNative.sln` 和 `src/GameLauncherBootstrap.vcxproj` 的 Release x64 配置。将主程序输出目录完整复制至 `app/`，入口程序放在根目录。
