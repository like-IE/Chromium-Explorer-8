# CE8 下载运行库

原生窗口测试需要交互式 Windows 桌面。test_real_picker_shutdown 短暂打开系统“另存为”窗口，确认其可见后请求退出，不选择文件。下载提示和完成页参考[富士通 IE8 下载图解](https://www.fmworld.net/cs/azbyclub/qanavi/jsp/qacontents.jsp?PID=2408-1955)中的 022、029 和 032 图。客户区按 96 DPI 近似为 368 × 172 和 381 × 170，标题栏与边框由当前系统绘制。

每个下载独占 Worker。DONE 和 CANCELLED 的进程退出码为 0，ERROR 为 1。原生测试分别核对终态、进程等待结果和退出码。wait 258 表示等待超过 5 秒，即使窗口已关闭也判定测试失败。test_exit_waiting_for_headers 和 test_exit_blocked_range_reads 分别在等待响应头和读取分段时模拟服务器停滞。回环测试不覆盖实际浏览器点击、代理环境或 Win7 实机兼容性。

在系统带有 Java 21 和 Python 3.11 以上版本时，从 CE8 目录运行。将 CE8_DOWNLOADS、TEMP、TMP、TMPDIR 和 HOME 指向本地专用目录。首次获取 JDK 使用 `python -B abdm/jre.py --fetch`，以后去掉 --fetch 即可离线重建。现有镜像会先做版本和模块校验，不覆盖已有运行库。

`CE8_DOWNLOADS/toolcache/ce8-abdm` 需要包含以下输入。

- src 是 AB Download Manager v1.12.0 的干净源码检出。提交号见 THIRD-PARTY.txt。
- ABDownloadManager_1.12.0_windows_x64.zip 来自对应 GitHub Release。
- kotlin-compiler-2.5.0.zip 和解压得到的 kotlinc 来自 JetBrains Kotlin 2.5.0。
- BellSoft Liberica JDK 21.0.13.1+5 由 jre.py 在校验 SHA-256 后解压。模块集合和摘要见脚本。厂商的[桌面支持表](https://bell-sw.com/pages/supported-configurations/)列出 Windows 7 SP1+。仍须在目标系统上验证。

运行 `python -B abdm/build.py --win7`，程序核验两个发行包和源代码提交，从发行包提取固定的 14 个库，再编译核心和 Worker。若只改 Worker，可附加 --worker-only。构建输出为 win7/abdm/lib，jlink 输出为 win7/abdm/jre。旧的测试环境独立保留。

将 CE8_ABDM 设置为上述 win7 的绝对路径，CE8_JAVA_HOME 设置为其下的 abdm/jre，然后执行 `tests\download_window.bat` 和 `python -B tests/download_window.py -v`。测试只访问本机回环地址。正式构建时 stage_abdm 校验库的名称、声明与输出目录，生成 FILES.sha256。安装程序打包时再次核对内容和文件集合。此清单用于检测文件变动，无法证明发布者身份。
