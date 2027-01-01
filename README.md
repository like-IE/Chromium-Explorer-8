# Chromium Explorer 8

**项目已恢复开发。** CE8 用原生 Win32 绘制 IE8 风格的外壳，目标内核是 [Supermium 144.0.7559.256](https://github.com/win32ss/supermium/tree/82756ad44eee3166e8ac4fa7605632690ac70bc9)。窗口先绘制，内核稍后加载。下载窗口使用 AB Download Manager 核心和私有 Java 运行时。

Development has resumed. CE8 pairs a native Win32 shell with a pinned Supermium engine. The Windows x64 offline installer and Windows 7 SP1 compatibility are still being tested. No production installer is published by this workflow.

## 源码

- [engine/supermium](engine/supermium) 固定了上游内核的 Git 提交。可直接点进源码，无需将整棵 Chromium 树复制到本仓库。
- [CE8/src](CE8/src) 和 [CE8/icons](CE8/icons) 包含窗口、地址栏、标签、菜单和 Aero 图标。
- [CE8/supermium](CE8/supermium) 包含 GN 构建目标、沙箱入口、页面嵌入和下载窗口。
- [CE8/abdm](CE8/abdm) 提供下载引擎的构建脚本和 Worker。
- [CE8/setup](CE8/setup) 包含单文件离线安装程序、运行文件清单和验证步骤。

## GitHub Actions

在 [CE8 Windows x64](https://github.com/like-IE/Chromium-Explorer-8/actions/workflows/ce8-windows.yml) 选择 main 分支，点击 **Run workflow**。工作流只允许手动触发，仓库内容权限为只读。构建结果和磁盘预检见任务日志与摘要。

| 选项 | 运行环境 | 验证范围 |
| --- | --- | --- |
| `auto` | GitHub 标准 Windows 2022 | 先编译组件。临时盘起始可用空间达到 105 GiB 时，进一步尝试完整内核构建 |
| `components` | GitHub 标准 Windows 2022 | 编译外壳、安装向导、下载窗口、ABDM 核心和 Worker，运行原生测试、回环下载和构建脚本测试 |
| `dedicated` | 带有 `self-hosted`、`Windows`、`X64`、`ce8-supermium` 标签的专用机 | 编译组件及 Supermium，生成第三方声明，制作并验证离线安装 EXE |

完整构建会依次显示工具链准备、依赖同步、GN 生成与清单检查、Ninja 编译、打包和离线验证。编译阶段由 [ninja_progress.py](CE8/ninja_progress.py) 调用 GitHub CLI，在当前提交下创建一个名为 **CE8 Ninja progress** 的中性检查项。工作流为此申请 `checks: write`。专用机需在 PATH 中提供 `gh` 才能上报。缺少工具、权限不足或网络失败时，编译继续，最终结果以 **build** 作业为准。

完整编译前，工作流先单独调用 Ninja 串行生成 DevTools Recorder 的 injected.generated.js。此步骤使用内核自带的 Node、Rollup WASM 和 Terser，启用显式 WASM 边界检查，检查生成文件的入口和 JavaScript 语法。失败时如已有输入，会在临时目录单独运行 Rollup 以记录退出码，原步骤仍然失败。后续 Ninja 复用成功生成的文件，进度以剩余任务数为准。

首次收到计数后立即上报，有新进度时约每 30 秒更新一次，编译退出时再尝试报告最后一条。检查项按运行编号和重跑次数区分，仅包含构建标识、时间和任务计数。Ninja 任务包含生成文件、编译和链接，达到总数之后还要等待后续验证。编译器输出仍在原作业日志中。

标准任务有[时间和资源限制](https://docs.github.com/en/actions/reference/limits)。组件测试会读取固定提交的内核版本和 PE 解析工具，使用模拟内核检查外壳启动。只有完整任务才会链接 ce8_engine.dll。工作流不自动发布或上传二进制文件。

完整构建需要隔离的 Windows x64 环境、短且无空格的 NTFS 临时目录、Visual Studio 2022 C++ x86/x64 与 ATL、Windows SDK 10.0.26100.0 和调试工具。请参考[内核的 Windows 构建要求](https://github.com/win32ss/supermium/blob/82756ad44eee3166e8ac4fa7605632690ac70bc9/docs/windows_build_instructions.md)。专用机应当是只运行受信任代码的临时机器。未配置时请选择标准任务。内核构建前会再次检查是否有 100 GiB 空间。

## 本地开发

使用 VS 2022 x64 工具链，设置 `CE8_VCVARS` 指向 vcvars64.bat，进入 CE8 目录执行 `build.bat shell` 可以单独编译外壳。旧的 CEF 119 适配器仅供隔离回归，不能作为正式浏览器使用。

完整构建需要 Python 3.11、独立的 `CE8_DOWNLOADS` 目录及其中的 toolcache。使用标准 VS 安装时还需设置 `CE8_VS_ROOT` 和 `CE8_WINDOWS_SDK`。按 [ci.py](CE8/ci.py) 固定的版本准备 supermium/depot_tools 和 supermium/src 两个检出，按 [下载组件说明](CE8/abdm/README.md) 准备运行库。首次执行 `supermium\build.bat sync -j 2`，再执行 `supermium\build.bat build -j 4`。后续源码变更可复用已有构建输出。打包和断网验收步骤见[安装说明](CE8/setup/README.md)。

## License

The CE8 project is licensed under the [MIT License](LICENSE). Its icons are original project artwork. Supermium, Chromium, the download engine, the JDK and their dependencies retain their respective licenses. Review their distribution terms before release.
