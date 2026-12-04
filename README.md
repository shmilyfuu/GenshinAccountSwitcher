# 原神账号管理

面向《原神》国服 Windows 客户端的本地账号管理和游戏启动工具，使用 C++20、WinUI 3 和 C++/WinRT 实现。

[下载 Windows x64 版本](https://github.com/shmilyfuu/GenshinAccountSwitcher/releases/latest)

## 界面预览

![原神账号管理界面](docs/screenshot.png)

## 功能

- 保存、识别、切换、更新及删除多个本地账号。
- 通过 UID 识别当前账号，游戏退出后自动同步登录态。
- 切换前保存恢复快照，登录凭据使用 Windows DPAPI CurrentUser 加密。
- 自动识别或手动选择游戏目录，独立启动游戏。
- 托盘菜单、单实例运行、游戏进程检测、窗口位置记忆。
- 帧率解锁和 ReShade 可选组件，支持组件检测、下载及修复。
- ReShade 插件、着色器、纹理、预设和框架目录快捷入口。
- ReShade 自动等待游戏启动，支持托盘常驻及游戏退出后自动恢复等待。

## 使用

1. 下载 Windows x64 ZIP，解压到普通可写目录。
2. 运行 `GenshinAccountSwitcher.exe`，在当前账号区域添加已登录的账号。
3. 在账号列表选择目标账号，点击「切换账号」。点击「启动游戏」启动当前账号。
4. 游戏目录可以在右侧选择；帧率解锁与 ReShade 可按需启用。
5. 缺少组件时，可使用对应区域的下载或修复按钮。ReShade 资源可通过「管理 ReShade」打开。

游戏运行期间禁止切换或修改登录凭据。退出游戏后自动读取最终登录态。

启用 ReShade 后可勾选「自动等待游戏启动」。状态显示「等待游戏启动」后可通过官方启动器或本工具启动原神。上游注入器启动时会结束已存在的同名进程，请避免在注入器准备期间同时启动游戏。

## 更新

启动时检查本地组件及可用更新，运行期间每小时检查一次。可通过右上角菜单手动检查。软件与组件默认使用 GitHub，可在右上角菜单选择 GitHub 或 GitCode，版本检测及网络下载统一使用当前来源。GitCode 使用固定发行附件版本清单及发行包直链，已知版本的组件可直接按版本下载。更新检查和下载阶段支持取消，临时文件在下载取消、安装完成或成功回滚后清理；发行包通过 SHA-256 校验。管理器更新在游戏退出后执行，保留本地账号与 OpenHoYoShade 用户资源。测试版本可检测测试发行版，正式版本仅检测正式发行版。

## 可选组件

| 组件 | 来源 | 说明 |
| --- | --- | --- |
| 帧率解锁 | [genshin-fps-unlock](https://github.com/34736384/genshin-fps-unlock) | 基于上游源码构建，适配本管理器的后台运行模式。上游采用 MIT 许可证，后台程序及依赖随版本发布。 |
| ReShade | [OpenHoYoShade](https://github.com/DuolaD/HoYoShade) | 基于上游 V3.0.0-Beta.9 框架集成，独立管理 ReShade 资源；由管理器从上游发行页获取。 |

组件下载进行 SHA256 校验。ReShade 框架修复保留已有插件、着色器、纹理、预设及截图。帧率组件需要 Windows 管理员权限确认。OpenHoYoShade 与 ReShade 的许可证随上游组件提供。

## 目录结构

```text
GenshinAccountSwitcher.exe
data/
├── accounts.json
├── settings.json
├── window-position.json
├── fps-settings.json
├── accounts/
├── recovery/
└── logs/
fps-worker/
components/
OpenHoYoShade/
├── InjectResource/
├── LauncherResource/
├── reshade-shaders/
│   ├── Addons/
│   ├── Shaders/
│   └── Textures/
├── Presets/
└── ScreenShot/
```

更新软件时保留原有 `data` 和 `OpenHoYoShade` 目录。登录凭据仅可由创建数据的同一 Windows 用户解密。

## 历史版本

- [FPS 解锁集成前的账号管理器](https://github.com/shmilyfuu/GenshinAccountSwitcher/tree/a30d7e9753d54c07a8c4ce9aa872ea15e4e7d608)
- [第三方程序联动集成前的账号管理器](https://github.com/shmilyfuu/GenshinAccountSwitcher/tree/66328dea9abee7fc46c0bdb3c0eaecf7d089545a)

## 构建

主程序：`native-winui3/src/`，C++20、Windows App SDK 1.7、C++/WinRT、Windows SDK、Visual Studio 2022。

帧率后台：`fps-worker/`，.NET 10，Windows x64 自包含发布。

GitHub Actions 构建主程序和配套帧率组件，并生成 Windows x64 ZIP 及 SHA256 校验文件。

## 隐私与风险

账号数据保存在本机，不上传账号凭据，不包含遥测。联网功能用于打开项目来源及下载组件。

本项目为非官方工具，与米哈游 / HoYoverse 无隶属或授权关系。第三方游戏修改组件可能受到游戏服务条款及反作弊机制限制，并可能带来账号处罚风险。请自行判断是否启用。
