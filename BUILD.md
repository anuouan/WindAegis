# WindTerm 开源子集：构建与运行说明

## 1. 背景

上游 [kingToolbox/WindTerm](https://github.com/kingToolbox/WindTerm) 只公开了部分组件源码
（`src/Utility`、`src/Pty`、`src/Protocols`、`src/Widgets`、`src/libssh`、`src/Onigmo`
等），**没有**完整应用源码和构建脚本，因此原仓库本身无法直接编译运行。

本仓库在此基础上补充了：

- 根目录 `CMakeLists.txt`：把上述组件构建成静态库；
- `demo/`：一个可运行的 Qt Widgets 演示程序，串起所有组件；
- `src/Pty/ConPtyApi.h/.cpp`：ConPTY 的动态加载兼容层；
- 若干针对 Qt 5、MinGW、新版 Windows 的编译/运行修复（见第 7 节）。

当前状态：Demo 可独立运行（Qt 运行时已复制到输出目录），自检 10 项全部通过。

## 2. 已验证的环境

| 项目 | 版本 / 路径 |
| --- | --- |
| 操作系统 | Windows 10 Pro 19045（x64） |
| 编译器 | MinGW-w64 GCC 8.1.0，`C:/Qt/Tools/bin/gcc.exe` / `g++.exe` |
| Qt | 5.15.2 MinGW 64-bit，`C:/Qt/5.15.2/mingw81_64` |
| CMake | 4.5.1，生成器 `MinGW Makefiles` |
| 依赖安装前缀 | `C:/Users/yanguoquan/code/WindTerm-build/install` |

> 换机器时只需修改 `WT_DEPS_ROOT`、`WT_LIBSSH_BUILD_DIR`、`WT_ONIGMO_BUILD_DIR`
> 三个 CMake 缓存变量（或重新 configure）。

## 3. 第三方依赖及构建方式

依赖源码放在 `C:/Users/yanguoquan/code/WindTerm-build/` 下，与原仓库分离，
避免污染 `src/`。

最终目录结构：

```
C:/Users/yanguoquan/code/WindTerm-build/
├── deps/
│   ├── mbedtls-2.28.8/   mbedTLS 源码
│   ├── zlib-1.3.1/       zlib 源码
│   ├── build-mbedtls/    mbedTLS 构建目录
│   └── build-zlib/       zlib 构建目录
├── build-libssh/         WindTerm 修改版 libssh 构建目录（含生成的 include/）
├── build-onigmo/         WindTerm 修改版 Onigmo 构建目录
└── install/              mbedTLS + zlib 安装前缀
    ├── include/          mbedtls/、everest/、psa/、zlib.h、zconf.h
    └── lib/              libmbedcrypto.a、libmbedtls.a、libmbedx509.a、
                          libzlibstatic.a、libzlib.dll.a
```

### 3.1 mbedTLS 2.28.8

```bash
cd C:/Users/yanguoquan/code/WindTerm-build
cmake -S deps/mbedtls-2.28.8 -B deps/build-mbedtls -G "MinGW Makefiles" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=C:/Users/yanguoquan/code/WindTerm-build/install \
  -DCMAKE_C_COMPILER=C:/Qt/Tools/bin/gcc.exe \
  -DCMAKE_CXX_COMPILER=C:/Qt/Tools/bin/g++.exe \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
  -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF
cmake --build deps/build-mbedtls -j4
cmake --install deps/build-mbedtls
```

注意：**未启用** `MBEDTLS_THREADING_C`。WindTerm 修改版 libssh 的 mbedTLS
线程后端需要能接受这种配置（见 7.2）。

### 3.2 zlib 1.3.1

同样的 configure/build/install 流程，生成 `libzlibstatic.a`（本项目使用静态库）。

### 3.3 libssh 0.9.5（WindTerm 修改版，源码在 `src/libssh`）

先应用 7.2 的线程后端修复，再构建静态库：

```bash
cd C:/Users/yanguoquan/code/WindTerm
cmake -S src/libssh -B C:/Users/yanguoquan/code/WindTerm-build/build-libssh \
  -G "MinGW Makefiles" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_FLAGS=-DLIBSSH_STATIC \
  -DWITH_MBEDTLS=ON -DWITH_ZLIB=ON \
  -DMBEDTLS_ROOT_DIR=C:/Users/yanguoquan/code/WindTerm-build/install \
  -DCMAKE_C_COMPILER=C:/Qt/Tools/bin/gcc.exe \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build C:/Users/yanguoquan/code/WindTerm-build/build-libssh -j4
```

产物：`build-libssh/src/libssh.a`，生成头文件在 `build-libssh/include/`。

> 关键点：库和调用方都必须定义 `LIBSSH_STATIC`。缺少时头文件按 dllimport
> 声明，链接会出现大量 `undefined reference to '__imp_...'`。

### 3.4 Onigmo 5.13.5（WindTerm 修改版，源码在 `src/Onigmo`）

```bash
cd C:/Users/yanguoquan/code/WindTerm
cmake -S src/Onigmo -B C:/Users/yanguoquan/code/WindTerm-build/build-onigmo \
  -G "MinGW Makefiles" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=C:/Qt/Tools/bin/gcc.exe \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build C:/Users/yanguoquan/code/WindTerm-build/build-onigmo -j4
```

产物：`build-onigmo/libonig.a`。

## 4. 构建本项目

```bash
cd C:/Users/yanguoquan/code/WindTerm

cmake -S . -B build-demo -G "MinGW Makefiles" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=C:/Qt/5.15.2/mingw81_64 \
  -DCMAKE_C_COMPILER=C:/Qt/Tools/bin/gcc.exe \
  -DCMAKE_CXX_COMPILER=C:/Qt/Tools/bin/g++.exe \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5

cmake --build build-demo -j4
```

如果依赖目录不在默认位置，追加：

```bash
  -DWT_DEPS_ROOT=<mbedTLS/zlib 安装前缀> \
  -DWT_LIBSSH_BUILD_DIR=<libssh 构建目录> \
  -DWT_ONIGMO_BUILD_DIR=<Onigmo 构建目录>
```

构建目标：

| 目标 | 内容 |
| --- | --- |
| `windterm_utility` | `Cryptographic`、`ThreadLocal`、`CircularBuffer`、`MemoryPointer`、`ScopeGuard`、`Spin` |
| `windterm_protocols` | `TelnetProtocol` |
| `windterm_pty` | `Pty` + Windows `ConPty` + `ConPtyApi` 兼容层 |
| `windterm_widgets` | `ScrollBar`、`Splitter`、`PopupWidget` |
| `windterm_demo` | 可运行的 Qt Widgets 演示程序 |

构建完成后，CMake 会把 Qt DLL、MinGW 运行时和 `platforms/`、`styles/` 插件
复制到 `build-demo/`，因此**无需把 Qt 加入 PATH** 即可直接运行。

## 5. 运行

```bash
cd C:/Users/yanguoquan/code/WindTerm/build-demo

./windterm_demo.exe                        # 启动 GUI
./windterm_demo.exe --self-test            # 无界面自检，全部通过返回 0
./windterm_demo.exe --screenshot out.png   # 启动 GUI、截图后退出
```

Demo 界面包含 5 个标签页：

1. **Local Shell (ConPTY)**：启动 `cmd.exe`，实时显示输出，可输入命令并发送，
   窗口尺寸变化会同步 `ResizePseudoConsole`。
2. **Telnet Inspector**：Telnet 协议协商数据的解析/组包演示。
3. **SSH (libssh)**：在独立线程中用 libssh + mbedTLS 连接 SSH 服务器。
4. **Crypto Utilities**：PBKDF2、AES-256-CBC 等基于 mbedTLS 的实现。
5. **Widgets**：`ScrollBar` / `Splitter` / `PopupWidget` 组件展示。

自检覆盖：Cryptographic、CircularBuffer、MemoryPointer、ScopeGuard、
ThreadLocal、TelnetProtocol、Onigmo、libssh、ConPTY、Widgets。

## 6. 编译选项要点

- C++17、`AUTOMOC`；
- 公共宏：`WIN32_LEAN_AND_MEAN`、`NOMINMAX`、`UNICODE`、`_UNICODE`
  （Qt5 的 CMake 目标不会自动定义 `UNICODE`，导致 Win32 宽字符 API 不匹配）；
- PTY 相关：`_WIN32_WINNT=0x0A00`、`COMPILE_CONPTY_ENABLED=1`；
- libssh 调用方：`LIBSSH_STATIC`；
- 链接：`ws2_32 advapi32 bcrypt userenv`。

## 7. 已应用的修复

### 7.1 ConPTY 子进程 stdin 为 EOF / `cmd.exe` 立即退出（关键）

**现象**：`ConPty::createProcess("cmd.exe", "/k", ...)` 只收到约 59 字节初始画面，
进程随即退出（退出码 0），提示符打印到宿主进程的 stdout。

**根因**：ConPTY 只在 `CreateProcess` 使用 `STARTF_USESTDHANDLES` 且标准句柄为
`NULL` 时，才把伪控制台自己的控制台句柄分配给子进程。否则子进程继承父进程的
标准句柄；本程序是 GUI/无控制台进程，子进程拿到的 stdin 不是控制台，`cmd.exe`
读到 EOF 后立即退出。

**修复**（`src/Pty/ConPty.cpp`，`initStartupInfoAttachedToPseudoConsole`）：

```cpp
pStartupInfo->StartupInfo.dwFlags = STARTF_USESTDHANDLES;
pStartupInfo->StartupInfo.hStdInput = NULL;
pStartupInfo->StartupInfo.hStdOutput = NULL;
pStartupInfo->StartupInfo.hStdError = NULL;
```

该问题通过独立探针程序 + 诊断子进程定位并验证：默认方式下子进程 stdin 是父进程
的管道句柄、`GetConsoleMode(stdout)` 失败；加上上述标志后，三个标准句柄均变为
控制台句柄，命令回显、`echo` 输出、窗口 resize 全部正常。

### 7.2 libssh 初始化失败（mbedTLS 未启用线程）

`ssh_init()` 因 `crypto_thread_init()` 在 `user_callbacks == NULL` 或
`!defined(MBEDTLS_THREADING_C)` 时返回 `SSH_ERROR` 而失败。

修复 `src/libssh/src/threads/mbedtls.c`：

- `"threads_noop"`、无回调、未启用 `MBEDTLS_THREADING_C` 时返回 `SSH_OK`；
- `mbedtls_threading_set_alt()` 分支正确返回 `SSH_OK`；
- pthread 后端返回 `SSH_OK`，其余才报错。

同时用 `-DLIBSSH_STATIC` 重新构建 libssh，解决 `__imp_*` 未定义符号。

### 7.3 ConPTY 动态加载兼容层

MinGW-w64 6.0 的 `windows.h` 没有 `HPCON`、`CreatePseudoConsole`、
`ResizePseudoConsole`、`ClosePseudoConsole`、`PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE`，
导致 moc 与编译失败。

新增 `src/Pty/ConPtyApi.h/.cpp`：用 `GetProcAddress` 从 `kernel32.dll` 动态解析；
自定义 `HPCON`（`HANDLE`）；`PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE` 使用
`ProcThreadAttributeValue(22, FALSE, TRUE, FALSE)`（0x20016）。

### 7.4 ConPTY 其他修复（`src/Pty/ConPty.cpp`）

- 仅当 `CreateProcess` 真正失败时才用 `HRESULT_FROM_WIN32(GetLastError())`，
  避免成功路径上的错误码污染；
- `resizeWindow` 不再交换行列；
- `INVALID_HANDLE_VALUE` 转 `HPCON` 判空；
- `ReadFile` 的 `bytesRead` 初始化；
- 读取线程用 `CancelSynchronousIo` + `CancelIoEx` 正常退出；
- 仅当环境块非空时才设置 `lpEnvironment`；
- `Pty` 析构用 `delete` 代替 `deleteLater()`，避免事件循环退出后泄漏。

### 7.5 Utility 组件

- `Cryptographic.cpp`：OpenSSL → mbedTLS 的 AES-256-CBC；
  `QPasswordDigestor` 在 Qt 5.15 不可用，改为基于 `QCryptographicHash`
  显式实现 HMAC-SHA3-512（72 字节块）的 PBKDF2；
- `CircularBuffer.h`：`ROUND_UP_POW2` 重写（原实现 UB）、容量断言、
  缓冲区改为 `T*`、用 `std::fill` 代替 `memset`；
- `MemoryPointer.h`：去掉 packed union 技巧，改为普通指针 + 分配标志，
  补 `reset()`/`release()`；
- `ScopeGuard.h`：补 `<functional>`、`<utility>`，修正 `public:`；
- `Spin.h`：补 `<chrono>`；
- `ThreadLocal.h/.cpp`：boost::thread → `std::thread`。

### 7.6 Widgets 组件

`PopupWidget.cpp`、`ScrollBar.cpp/.h` 的 Qt 5.15 编译修复
（透明度效果、头文件、信号槽签名）。

### 7.7 构建系统

- 根 `CMakeLists.txt`（新增）：静态库 + demo 目标、依赖检查、公共宏；
- Qt 运行时部署：优先 `windeployqt`，找不到时由 CMake 手动复制
  `Qt5Core/Gui/Widgets.dll`、MinGW 运行时和 `platforms/`、`styles/` 插件，
  保证 `windterm_demo.exe` 可直接双击运行。

## 8. 验证结果

```
$ ./windterm_demo.exe --self-test
[PASS] Cryptographic (PBKDF2/AES-256-CBC)
[PASS] CircularBuffer
[PASS] MemoryPointer
[PASS] ScopeGuard
[PASS] ThreadLocal
[PASS] TelnetProtocol
[PASS] Onigmo regular expressions
[PASS] libssh (mbedTLS backend)
[PASS] ConPTY (cmd.exe)
[PASS] Widgets (ScrollBar/Splitter/PopupWidget)
SELF-TEST RESULT: ALL PASSED
```

GUI 截图：`build-demo/screenshot.png`，可见 ConPTY 标签页中 `cmd.exe` 正常输出
`C:\Users\yanguoquan\code\WindTerm\build-demo>` 提示符，状态栏显示
"Running (ConPTY 24x80)"。

## 9. 已知限制

- 本仓库的 demo 是**组件级**演示程序，不是完整的 WindTerm 终端应用；完整应用
  源码未开源，因此无法在本仓库内复现。
- ConPTY 需要 Windows 10 1809（build 18309）及以上；旧系统上
  `ConPty::isAvailable()` 返回 false，Local Shell 标签页不可用。
- 当前 Qt 安装未包含 `windeployqt` 组件，因此由 CMake 手动复制最小运行时；
  若安装了该组件，可 `-DWT_WINDEPLOYQT=<path>` 使用官方部署。
- SSH 标签页需要用户填写真实的服务器地址/账号；自检只验证 libssh 后端能正常
  初始化（版本 `0.9.5/mbedtls/zlib`）。
