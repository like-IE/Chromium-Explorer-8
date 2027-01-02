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
| `split` | 六个 Windows 2022 分片作业和一个汇总作业 | 分摊 C/C++ 编译，由汇总作业执行原有组件测试、链接、打包和离线验证。每台机器预检都要有 105 GiB 可用空间 |

### 用标准机分段编译

希望降低单作业超时风险时，在 **Run workflow** 里手动选 `split`。默认仍是 `auto`。各标准作业分别限时 355 分钟，分片能同时运行多少个取决于可用并发配额。每片都要准备独立的固定版本源码和工具链，并生成所需的公共依赖。因此总机器用时和下载量会增加，排队和传输也会影响整次耗时。

1. 六个 `objects` 作业分别从 `ce8:cexplore` 的 Ninja 命令中选取对象。相同路径始终分到同一片。每片按原图执行前置任务，预编译头、工具和生成文件留在本机。可在提交的检查项里查看各分片进度，详细输出保留在各作业日志。
2. 每片通过 Actions artifact 临时传递一个 `objects.zip`，仅包含分配给它的 x64 `.obj` 和校验清单，保留 1 天。有权下载该运行产物的人在此期间可读取这些中间文件。其余三个模式不上传产物。
3. 六片全部成功后，`build` 在干净环境中重新生成构建图，核对本次运行和尝试编号、提交、运行器镜像版本、编译器、GN 参数、编译命令、对象清单和文件摘要。它在单独的 Ninja 图中复用这些对象，再构建剩余任务。缺片、内容不符或预检空间不足会失败。重试请选择 **Re-run all jobs** 或重新发起完整运行，单独重跑失败作业不能复用上一次尝试的分片。

### 查看构建结果

工作流在长编译前做三项检查。

1. `split` 的第 0 片先运行五组构建脚本测试，其他分片可同时准备环境。所有模式的 `build` 仍运行这五组测试。
2. GN 生成后，从 `paint_vector_icon.obj` 的实际 Ninja 依赖中检查 Extensions 和 Widevine 两个生成头。Recorder 使用内核自带的 Node、Rollup WASM 和 Terser，先串行构建，再验证入口和 JavaScript 语法。失败时如已有输入，会在临时目录单独运行 Rollup 以记录退出码，原步骤仍然失败。
3. 先编译 CE8 外壳、内核接入代码、图标、DirectWrite 字体测试替身和 Blink 的 LayoutWorkletGlobalScope 绑定，并检查 x64 对象头。分片仅试编自己分到的对象，后续 Ninja 复用已有输出。汇总作业直接导入已校验的对象。其他源码、最终链接、打包和离线验收仍需通过。

生成 GN 文件前，构建脚本会核对固定提交中的源码，补齐字体测试替身缺少的 Mojo 接口和回调，保留正式字体代理和协议。Blink 调度器的观察者列表改用该版本支持的布尔参数 `allow_reentrancy=false`，保留禁止重入和只通知已有观察者的设置。如果待修改的文件有其他改动，构建会停止并提示文件名。

### 进度上报

[进度脚本](CE8/ninja_progress.py) 用 GitHub CLI 生成中性检查项。各作业只有仓库内容读取和 `checks: write` 权限。上报凭据只交给独立的上报进程，构建子进程不继承它。上报工具、权限或网络不可用时，原命令继续运行并保留退出码。专用机需在 PATH 中提供 `gh` 才能上报。

- 名为 **CE8 progress / objects-0 / shard** 的检查项表示第 0 片的 Ninja 编译。分片编号为 0 至 5。常规编译和汇总编译沿用 **CE8 Ninja progress**。
- 脚本测试、下载组件、工具链准备、依赖同步、GN 生成和离线验收记录完成的子步骤。PE 读取器和打包按文件计数，归档与导入按对象计数。Recorder、优先试编、各片编译和最后编译各自记录 Ninja 任务数。公共依赖可能重复，不能把六片相加计算内核总进度。
- 检查项区分提交、运行、重跑次数、作业和阶段，只发布固定标识、时间和数字。首次计数立即尝试上报，之后有变化时约每 30 秒更新一次，步骤退出时再尝试发送末次计数。检查项达到 100% 不代表整次构建成功。
- 单次上报最多等 15 秒。连续失败时先等 60 秒，再以 120 秒为上限重试，恢复后按正常间隔上报最新计数。旧计数可能来自上报中断，需结合对应作业的步骤和 Ninja 时间戳判断编译进展。

标准任务有[时间和资源限制](https://docs.github.com/en/actions/reference/limits)。组件测试会读取固定提交的内核版本和 PE 解析工具，使用模拟内核检查外壳启动。完整构建的验收以实际作业和测试结果为准。`split` 需要六个分片和 `build` 全部成功。所有模式都不上传浏览器、安装包或源码，也不发布版本。

完整构建需要隔离的 Windows x64 环境、短且无空格的 NTFS 临时目录、Visual Studio 2022 C++ x86/x64 与 ATL、Windows SDK 10.0.26100.0 和调试工具。请参考[内核的 Windows 构建要求](https://github.com/win32ss/supermium/blob/82756ad44eee3166e8ac4fa7605632690ac70bc9/docs/windows_build_instructions.md)。专用机应当是只运行受信任代码的临时机器。未配置时请选择标准任务。内核构建前会再次检查是否有 100 GiB 空间。

## 本地开发

使用 VS 2022 x64 工具链，设置 `CE8_VCVARS` 指向 vcvars64.bat，进入 CE8 目录执行 `build.bat shell` 可以单独编译外壳。旧的 CEF 119 适配器仅供隔离回归，不能作为正式浏览器使用。

完整构建需要 Python 3.11、独立的 `CE8_DOWNLOADS` 目录及其中的 toolcache。使用标准 VS 安装时还需设置 `CE8_VS_ROOT` 和 `CE8_WINDOWS_SDK`。按 [ci.py](CE8/ci.py) 固定的版本准备 supermium/depot_tools 和 supermium/src 两个检出，按 [下载组件说明](CE8/abdm/README.md) 准备运行库。首次执行 `supermium\build.bat sync -j 2`，再执行 `supermium\build.bat build -j 4`。后续源码变更可复用已有构建输出。打包和断网验收步骤见[安装说明](CE8/setup/README.md)。

## License

The CE8 project is licensed under the [MIT License](LICENSE). Its icons are original project artwork. Supermium, Chromium, the download engine, the JDK and their dependencies retain their respective licenses. Review their distribution terms before release.
