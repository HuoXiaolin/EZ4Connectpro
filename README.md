# EZ4Connectpro

EZ4Connectpro 是面向深信服 aTrust 和 EasyConnect 的轻量 VPN 工作台。Windows x64 版集成为一个 **27.4 MiB 的便携 EXE**，比上游发布包小 **81.8%**。常用 VPN 配置可以集中管理，也可以按需同时连接。

[项目主页](https://github.com/HuoXiaolin/EZ4Connectpro) · [发布页](https://github.com/HuoXiaolin/EZ4Connectpro/releases) · [使用说明](docs/VPN_WORKSPACE.md)

## Windows x64 体积对比

| 版本 | 发布文件 | 展开后的运行文件 |
| --- | ---: | ---: |
| EZ4Connect v1.9.1 | ZIP，150.9 MiB | 354.4 MiB |
| EZ4Connectpro 当前版 | 单文件 EXE，27.4 MiB | 57.0 MiB |

同为 Windows x64，发布文件减少约 **123.5 MiB**。Pro 版改用外部浏览器完成单点登录，移除了内置的 Qt WebEngine。便携 EXE 仍包含 Qt 运行库、zju-connect 和 Wintun。连接核心保存在固定的应用数据目录，避免每次启动都因路径变化触发新的防火墙询问；界面运行文件展开到临时目录，正常退出后清理。 [上游 v1.9.1 发布附件](https://github.com/chenx-dust/EZ4Connect/releases/expanded_assets/v1.9.1)

### 与深信服官方 aTrust 对比

深信服 aTrust **2.5.16.50 标准版**的 Windows 安装包约 **201.2 MiB**。与它相比，EZ4Connectpro 的便携 EXE 小 **86.4%**。 [深信服官方下载页](https://atrustcdn.sangfor.com/tools/clientVersion/index.html)

运行时，Pro 的 EXE 与展开的程序文件合计约 **84.4 MiB**。以官方客户端安装后占用 **300 MiB** 或 **1 GiB** 的部署为例，Pro 的程序文件分别少约 **72%** 和 **92%**。官方客户端的实际安装占用随版本和部署组件变化。

## 主要功能

- **多配置工作台**。集中管理 aTrust 和 EasyConnect，按名称、协议或网关查找配置。支持键盘切换线路、按关键字筛选日志以及一键复制 HTTP 和 SOCKS5 代理地址。
- **配置备份和开机连接**。在「文件」导入或导出 INI，在「设置 → 启动设置」统一管理静默启动，可勾选多条线路在登录系统后自动连接。 [工作台使用说明](docs/VPN_WORKSPACE.md)
- **托盘查看和管理连接**。图标右上角黄点表示连接或重连中，绿点表示已连接。鼠标悬停可查看线路和通道状态，右键可为指定线路继续认证、打开资源页或断开连接。
- **外部浏览器登录与恢复**。手动连接 aTrust 时，需要 CAS 或 HTTPS OAuth2 认证就直接打开浏览器。Windows 上的临时 Chrome / Edge 会复用本线路加密保存的登录记录，可用时自动继续。开机自连和后台重连优先静默恢复。也可选择系统默认浏览器及回传扩展。 [浏览器登录说明](docs/VPN_WORKSPACE.md#单点登录的两种浏览器方式)
- **aTrust 授信设备管理**。连接中也能查看设备、添加本机和解绑旧设备。本机未授信且名额已满时，选择旧设备，通过「解绑并添加本机」完成换绑。操作受服务器自助管理策略约束。 [设备管理说明](docs/VPN_WORKSPACE.md#atrust-授信设备管理)
- **按需查看官方资源页**。已有会话时，点「连接」就能直接使用 VPN。需要网页登录时，认证成功后在原标签页进入官方资源页。已连接时也可以点「打开资源页」，关掉页面后 VPN 继续运行。
- **内网分流和本机代理**。Windows 为开启 TUN 的配置分配独立虚拟网卡，按网关路由访问内网。遇到虚拟 IP、下发网段或 DNS 劫持冲突时，会阻止新连接并显示原因。关闭 TUN 后可使用该配置的 HTTP 或 SOCKS5 代理。 [高级使用方式](docs/ADVANCED_USAGE.md)

官方 aTrust 的持久免登录令牌恢复仍在核对，目前的浏览器会话复用不等同于“授信后重启一定免认证”。[原生免登录核对记录](docs/ATRUST_RESTORE.md)

## 界面截图

### 连接工作台

左侧按名称、协议或网关查找线路。按 Ctrl+F 搜索，回车选中第一条结果。右侧能查看当前线路的认证方式、访问方式和代理地址。「打开资源页」「授信设备管理」与「编辑配置」在同一行。下图使用隔离测试环境中的两条活动线路。

![两条线路同时运行，右侧显示所选线路的代理地址和活动日志](docs/main.png)

### 新建线路与登录

按 Ctrl+N 新建线路。粘贴带端口的网关地址后，端口自动填入对应字段。aTrust 可从网关获取认证方式，也可手动选择。需要网页登录时，默认打开临时浏览器，无需安装扩展。

![新建线路时选择网关、认证方式、登录浏览器和访问方式](docs/new-line.png)

在「编辑配置 → 网关与认证」调整当前线路的登录方式。短信、密码、CAS、OAuth2 和 EasyConnect 各自显示需要的输入项。

![aTrust 的 CAS 登录和临时浏览器设置](docs/browser-login.png)

### 内网访问

「编辑配置 → 访问方式」集中管理 TUN、自动路由、DNS 接管与两个本地代理端口。端口重复时，保存会定位到冲突字段。

![访问方式与本地代理端口设置](docs/access.png)

### 授信设备管理

已连接时可以直接打开「授信设备管理」。本机尚未授信且名额已满时，可选中不再使用的设备，点击「解绑并添加本机」并核对设备信息。结果以网关返回的状态为准。截图使用示例设备。

![选择旧设备换绑到本机](docs/devices.png)

### 托盘连接状态

右键菜单同步显示所有线路，展开线路可查看协议、网关和本机代理端口。图中为隔离测试数据，一条线路已连接，另一条正在重连。

![托盘菜单显示办公线路已连接、备用线路重连中及配置文件和启动设置入口](docs/tray.png)

### 多线路开机连接

在「设置 → 启动设置」勾选需要开机连接的线路。可以同时选择多条，也可以全部取消、仅启动软件；各线路仍独立检查端口和网络冲突。图中勾选了两条示例线路。

![启动设置中同时勾选办公线路和备用线路，选择静默启动到托盘](docs/startup.png)

## 快速开始

1. 双击 `EZ4Connectpro-windows-x64.exe`。从源码构建时，默认成品在 `out` 目录。
2. 首次启动可点「配置网关」或「导入配置文件」。需要多条线路时，点「新建线路」。
3. 点击「连接 VPN」，按网关要求完成认证。首次启动 TUN 时按提示授予 Windows 管理员权限。

配置和日志保存在 EZ4Connectpro 的应用数据目录。系统代理由其他软件管理时，浏览器的内网流量需要直连，才能进入本机 VPN 路由。 [浏览器访问内网页面](docs/VPN_WORKSPACE.md#浏览器访问内网页面)

## 开发

项目的分层、依赖方向和新增代码归属规则见
[架构说明](docs/ARCHITECTURE.md)。

### 构建 Windows x64 便携版

便携包使用 Qt 6.10.3、对应的 C++ 编译器、CMake、Ninja 和 Go 构建。将 Qt 的 `bin`、编译器、Go 和 Git 加入 `PATH`，Qt 需包含 `qt5compat` 和 `qtwebsockets` 模块。便携启动器使用 `windres.exe` 写入图标和版本信息。Windows 打包使用固定的 zju-connect v1.3.1 源码，自动应用 [多网卡补丁](scripts/windows-core/zju-connect-v1.3.1-tun.patch) 和 [设备管理入口补丁](scripts/windows-core/zju-connect-v1.3.1-devices.patch)，加入同目录下的设备管理实现，并复用 Go 模块缓存。也可用 `-CoreArchive` 指定已经包含这些功能的核心包。

```powershell
cmake -S . -B build/windows-x64 -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/windows-x64 --parallel
.\scripts\package-windows-single-file.ps1 -BuildDir build/windows-x64
```

本机已有工具和依赖集中保存在 `D:\Agant\toolchain\EZ4Connectpro`。可运行 `.\scripts\build-windows.ps1 -Test -Package`，复用工具离线构建、在独立 Windows 桌面验证并输出单文件。工具目录可通过 `-ToolsRoot`、`-SdkRoot`、`-GoModules` 指定。该脚本不自动下载缺失依赖。

正式本地发布运行 `.\scripts\build-windows.ps1 -Release`。北京时间当天首次正式交付时，第三段版本号加一，满 9 时向第二段进位，例如 `2.1.9 → 2.2.0`。同日重打沿用当天版本，交付通过校验后才记录版本和日期。 [项目版本记录](version.json)

完成交付后，可用 `.\scripts\clean-workspace.ps1` 预览可重建产物，核对后加 `-Apply` 清理。保留 `out` 最新单文件、源码、测试和脚本，共享工具与离线依赖不在清理范围内。

## 许可证

本项目遵循 [GNU General Public License Version 3](LICENSE) 开源。

## 致谢

- [chenx-dust/EZ4Connect](https://github.com/chenx-dust/EZ4Connect)
- [Mythologyli/ZJU-Connect-for-Windows](https://github.com/Mythologyli/ZJU-Connect-for-Windows)
- [Mythologyli/zju-connect](https://github.com/Mythologyli/zju-connect)
- [lyc8503/EasierConnect](https://github.com/lyc8503/EasierConnect)

> 欢迎加入 HITSZ 开源技术协会 [@hitszosa](https://github.com/hitszosa)
