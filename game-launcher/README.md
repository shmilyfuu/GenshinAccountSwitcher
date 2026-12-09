# 游戏启动管理器

Windows x64 · WinUI 3 · Windows App SDK 1.7

原神支持本地账号管理、UID 识别、切换、登录态同步、凭据恢复及帧率解锁。其他游戏支持独立的启动程序、参数、ReShade 框架和自动等待。应用使用统一侧边导航及系统托盘，支持退出程序或收至系统托盘并保留后台会话。

## 使用

1. 解压到独立可写目录，以当前 Windows 用户运行 GameLauncher.exe。
2. 选择原神或添加游戏配置。原神游戏目录会自动识别，也可以手动选择。
3. 原神页面可保存当前账号，通过账号卡片中的“切换”按钮切换登录态；“启动游戏”启动实际登录的账号。游戏运行期间禁止修改登录凭据。
4. ReShade 和帧率解锁可按需开启；可在设置中选择关闭窗口时的行为；收至托盘后可恢复主窗口或退出。标题栏锁形按钮用于锁定窗口尺寸，导航栏仍可展开和收起。

## 目录结构

- `app/`：管理器程序、运行库及资源。
- `packages/FPSUnlocker/`、`packages/OpenHoYoShade/`：组件安装包及校验文件。
- `plugins/FPSUnlocker/`、`plugins/OpenHoYoShade/`：组件运行文件及各游戏的独立框架。
- `data/`：配置、账号凭据、日志、恢复与更新数据。

## 数据迁移

迁移前退出两个旧版应用及所有游戏，并备份原始目录。旧游戏启动管理器的 data/configs、data/settings.json 和 OpenHoYoShade 下的独立框架可以复制到新目录。旧原神账号管理器的 data/accounts.json、data/accounts、data/recovery 和 data/fps-settings.json 可以复制到新目录；账号凭据继续使用原 Windows 用户的 DPAPI 加密。若从旧原神账号管理器迁移且新目录尚无设置，可复制 data/settings.json。原神独立框架可以复制到 plugins/OpenHoYoShade/YuanShen；已有通用启动配置时应以配置实际框架路径为准。合并两个来源时，请先确认目标目录不存在同名文件，不直接覆盖不同配置。旧版组件目录在首次启动时自动迁移，组件载荷校验并部署后清理。遇到不同内容的框架同名文件时保留原文件并停止迁移；其他缓存或旧组件冲突文件保留在 data/recovery/component-layout。

## 更新

软件及组件使用 SHA-256 校验。管理器更新包缓存于 data/updates/downloads，安装失败后可复用已校验的发行包，成功安装并启动后清理已完成版本的缓存。软件更新来源可选择 GitHub 或 CNB，并可设置是否接收测试版更新。测试版本通过 GitHub Actions 构建发布。第三方组件可能受到游戏服务条款及反作弊机制限制。

## 构建

Visual Studio 2022、Windows App SDK 1.7、C++/WinRT、.NET 10。构建 src/GameLauncherNative.sln 的 Release x64 配置，配套帧率后台由 fps-worker 构建。

帧率组件修复优先使用与当前管理器版本匹配的本地安装包，缺失或校验失败时从同版本发行包下载并恢复安装资源。
