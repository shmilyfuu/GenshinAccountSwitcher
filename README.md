# 游戏启动管理器

<p align="left">
  <img src="game-launcher/src/Assets/AppIcon.png" alt="游戏启动管理器" width="96" height="96" />
</p>

面向 Windows 的通用游戏启动及 ReShade 框架管理工具，采用 C++20、C++/WinRT 和 WinUI 3 开发。

[Windows x64 正式版本](https://github.com/shmilyfuu/GenshinAccountSwitcher/releases?q=game-launcher&expanded=true) · [v0.3.2](https://github.com/shmilyfuu/GenshinAccountSwitcher/releases/tag/game-launcher-v0.3.2)

## 功能

- 手动添加任意游戏配置，自定义名称并自动提取游戏程序图标。
- 独立保存游戏程序、启动程序、启动参数、ReShade 和自动等待设置。
- 可展开或收起的游戏配置导航栏，支持拖动排序、重命名、删除及配置切换，自动保存配置顺序。
- 每个游戏拥有独立的 OpenHoYoShade 框架目录，亦可手动选择已有框架。
- 按版本下载、更新和修复框架，复用经 SHA-256 校验的公共发行包缓存。
- 检查游戏目录中的 ReShade.ini，按当前框架路径初始化或更新相关设置，并备份已有配置。
- 支持插件、着色器、纹理、预设和框架目录的快捷访问。
- 启动时自动检查更新，支持手动检查、GitHub 与 GitCode 下载来源、校验、安装及失败回滚。

## 使用

1. 下载 `GameLauncher-Windows-x64.zip`，解压到独立的可写目录。
2. 运行 `GameLauncher.exe`，确认 Windows 管理员权限请求。
3. 点击「添加配置」，输入名称并选择游戏本体 EXE。
4. 如需通过官方启动器启动，在「启动程序与参数」中选择启动器并填写所需参数。
5. 按需启用 ReShade，下载框架或选择已有的 `inject.exe`。
6. 点击「启动游戏」。启用自动等待的配置也可通过游戏官方启动方式进入游戏。

各游戏独立保存自动等待状态。同名游戏进程或共用框架可能发生冲突，管理器会限制冲突的等待任务。框架兼容性取决于游戏、图形接口及插件版本。

## 目录结构

```text
GameLauncher/
├── GameLauncher.exe
├── resources.pri
├── OpenHoYoShade/
│   └── <游戏EXE名称>/
├── components/
└── data/
    ├── configs/
    ├── logs/
    ├── recovery/
    ├── updates/
    └── settings.json
```

`OpenHoYoShade` 保存独立框架及其资源，`components` 保存发行包缓存，`data` 保存配置、日志、备份及更新文件。软件更新保留游戏配置及框架资源。

## 更新

软件启动时及每小时自动检查版本，也可以在设置中手动检查更新。发行包采用 SHA-256 校验，安装完成后自动重新启动程序。

游戏启动管理器使用独立的 `game-launcher-v*` 发行标签和 `GameLauncher-Windows-x64.zip` 安装包。请与 [原神账号管理器](https://github.com/shmilyfuu/GenshinAccountSwitcher/tree/main) 分别解压到独立目录。

## 构建

- Visual Studio 2022，C++20，C++/WinRT。
- Windows App SDK 1.7，Windows SDK。
- 解决方案：`game-launcher/src/GameLauncherNative.sln`。
- 构建配置：Release | x64。

GitHub Actions 负责 Windows x64 构建、发行包及 SHA-256 校验文件生成，并支持 GitHub 与 GitCode 发行。

## 组件与风险

图形框架来源：[OpenHoYoShade](https://github.com/DuolaD/HoYoShade)。相关组件许可证由上游发行包提供。

本项目为非官方工具。第三方图形组件的使用可能受到游戏服务条款及反作弊机制限制，兼容性和账号风险取决于具体游戏。
