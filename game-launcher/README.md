# 游戏启动管理器

Windows x64 · WinUI 3 · Windows App SDK 1.7

原神支持本地账号管理、UID 识别、切换、登录态同步、凭据恢复及帧率解锁。其他游戏支持独立的启动程序、参数、ReShade 框架和自动等待。应用使用统一侧边导航及系统托盘，关闭窗口后保留后台会话。

## 使用

1. 解压到独立可写目录，以当前 Windows 用户运行 GameLauncher.exe。
2. 选择原神或添加游戏配置。原神游戏目录会自动识别，也可以手动选择。
3. 原神页面可保存当前账号、切换账号、切换并启动。游戏运行期间禁止修改登录凭据。
4. ReShade 和帧率解锁可按需开启；关闭窗口后可在系统托盘恢复主窗口或退出。

## 数据迁移

迁移前退出两个旧版应用及所有游戏，并备份原始目录。旧游戏启动管理器的 data/configs、data/settings.json 和 OpenHoYoShade 下的独立框架可以复制到新目录。旧原神账号管理器的 data/accounts.json、data/accounts、data/recovery 和 data/fps-settings.json 可以复制到新目录；账号凭据继续使用原 Windows 用户的 DPAPI 加密。若从旧原神账号管理器迁移且新目录尚无设置，可复制 data/settings.json。原神独立框架可以复制到 OpenHoYoShade/YuanShen；已有通用启动配置时应以配置实际框架路径为准。合并两个来源时，请先确认目标目录不存在同名文件，不直接覆盖不同配置。

## 更新

软件及组件使用 SHA-256 校验。测试版本通过独立的 GitHub Actions 构建包分发；组件下载来源可选择 GitHub 或 GitCode。第三方组件可能受到游戏服务条款及反作弊机制限制。

## 构建

Visual Studio 2022、Windows App SDK 1.7、C++/WinRT、.NET 10。构建 src/GameLauncherNative.sln 的 Release x64 配置，配套帧率后台由 fps-worker 构建。
