# Chromium Explorer 8 原生安装向导

界面参考[富士通的 Windows XP 版 IE8 安装图解](https://www.fmworld.net/cs/azbyclub/qanavi/jsp/qacontents.jsp?PID=3007-7813)中第 133、135、136、137 张图。使用 CE8 的矢量图标和程序生成的浅蓝背景。客户区在 96 DPI 下为 539 × 292，随系统 DPI 缩放。标题栏、边框、关闭按钮和控件由 Windows 绘制。最后一页允许用户立即启动或稍后手动启动，无需重启系统。

## 本地预览和测试

从 CE8 目录调用以下命令。使用已配置的 Visual Studio 2022 x64 环境，或用 CE8_VCVARS 指向 vcvars64.bat。Python 需要 3.11 或更高版本。

~~~bat
setup\build.bat test
python -B tests\setup.py -v
build\setup\CE8SetupPreview.exe
~~~

保留预览程序的文件名。预览版明确标出示例进度，所有页面均可浏览，不安装文件。测试在 build\setup 内生成临时测试包和 0.png 至 4.png 五张客户区快照。测试数据没有可运行的浏览器。

## 制作 Supermium 单文件离线安装包

目标电脑只需要复制一个安装 EXE。内核、浏览器资源、图标、AB Download Manager、私有 Java 和许可随包提供。安装向导从自身文件读取内容，在本地校验、解包和安装，无需安装服务器、在线更新接口、系统 Java 或 Python。首次获取构建依赖属于开发机准备工作。安装后访问网页和从网页下载文件仍然需要相应的网络连接。

先完成 Supermium 的 CE8 构建。构建脚本会根据 GN 的 CE8 依赖图生成 THIRD-PARTY-Chromium.txt。若仅需在补齐许可后重试这一步，可在已有构建图的目录上执行 `supermium\build.bat notices`。打包前请确保构建目录干净，输出 EXE 尚不存在。

打包器按固定版 GN 的 cexplore.runtime_deps 检查 17 个必需文件，包括两份 V8 快照、Crashpad、图形和调试支持库。同名条目只打包一次。DevTools 资源已由 content/shell/BUILD.gn 合入 content_shell.pak，单独生成的前端源码、调试符号、测试字体、模拟驱动和网络测试目录不会打包。额外的 DLL、整个 locales 目录或未审核的外部路径会阻止打包。升级内核时需要重新核对清单和分发许可。

~~~bat
setup\build.bat test
python -B setup\package.py ..\..\downloads\supermium\src\out\CE8 build\setup\CE8-Offline-Supermium144-x64.exe
python -B tests\verify_offline.py ..\..\downloads\supermium\src\out\CE8 build\setup\CE8-Offline-Supermium144-x64.exe
~~~

打包和验收都使用开发机 Supermium 源码树中的 third_party/pefile_py3，默认在 CE8_DOWNLOADS 下的 supermium/src 查找。脚本只读检查 Windows x64 文件类型、启动程序与内核的导出接口、CEF 导入和常见 VC、UCRT、Java 运行库依赖。向导独立运行，浏览器和私有 Java 分开核对。这些静态检查无法验证运行时动态加载的全部组件或特定系统版本的兼容性。目标电脑无需安装 PE 解析工具。

第三条命令需使用打包时的向导和测试程序，请勿在两步之间重新编译。它会将 EXE 改名复制到只有这一个文件的临时目录，确认向导与包尾标识，使用隐藏的原生向导测试入口安装，逐文件比对 SHA-256，检查拒绝重复安装、私有 Java 版本和下载组件启动。下载组件收到空地址后必须返回预期错误，不发起请求。测试环境只保留系统工具路径，不修改本机网络设置。

默认在 F 盘临时目录验收并清理。可在第三条命令末尾附加 `--keep "F:\CE8-Verified"`，只在全部检查通过后保留安装结果，目标目录必须尚不存在。验收脚本不会启动浏览器。仍须在断网的目标机上单独双击 EXE，检查实际安装、浏览器启动、页面显示与子进程沙箱。

安装包将运行文件附加到向导程序中。程序使用安装包所在目录或用户选择的父目录，在其中创建 Chromium Explorer 8 子目录。它会拒绝已有的目标目录。取消或校验失败时仅清理本次创建的暂存文件。默认进行写后复读校验，即使关闭复读也会在解包时校验 SHA-256。包内校验用于发现文件损坏，无法证明发布者身份。发布前仍需检查第三方分发条件、核实完整运行时、签名并在目标系统上实测。

安装程序不注册为默认浏览器，不改系统设置，不创建桌面快捷方式。安装后可从安装目录启动 cexplore.exe。浏览器首次启动后可能在安装目录内创建用户配置，更新或清理时请保留这些数据。

## 本地离线安装回归

仅在已有 CEF 119 x64 回归环境的开发机上使用。此测试包与正式包的文件标记、向导标题、安装子目录和完成页均不同。它不启用浏览器沙箱，不能用于上网或公开分发。内置下载组件用于安装验证，没有接入 CEF。测试不代表 Supermium 构建或 Windows 7 实机验收通过。

~~~bat
setup\build.bat test
python -B tests\setup.py -v
setup\build.bat regression
python -B tests\offline_install.py "%CEF_DIR%" "%CE8_CRT_DIR%"
~~~

CEF_DIR 指向已有的 CEF 119 x64 发行目录。CE8_CRT_DIR 指向本地 VS 2022 x64 的 Microsoft.VC143.CRT 目录。需要预先准备好本地 CE8 的 CEF 测试输出和 abdm/README.md 中的运行库。测试从仅包含一个 EXE 的目录安装到新的临时位置，逐项复核名称及 SHA-256，使用包内 Java 验证启动，再检查重复安装会被拒绝。通过后保留 build/setup/CE8-Offline-CEF119-Test-x64.exe，不覆盖同名文件。
