# iDroid 自定义二开维护清单 (`yuz19990106-ship-it/iDroid`)

本仓库长期跟踪上游 `tiann/iDroid`（`upstream/main`），并在此基础上维护自定义二开功能。

## 分支与远端规范

| 名称 | 指向 / 作用 | 规则 |
| :--- | :--- | :--- |
| `origin` | `https://github.com/yuz19990106-ship-it/iDroid.git` | 个人主仓 |
| `upstream` | `https://github.com/tiann/iDroid.git`（已禁用 push） | 上游只读源 |
| `upstream-main` | 纯净上游 `tiann/iDroid:main` 镜像 | **禁止提交二开代码**，仅快进同步 |
| `main` | 二开主分支 | 合并 `upstream-main` 并承载所有二开 |

## 标准同步上游流程

1. 合并前给当前稳定版打标签：`git tag v0.12-custom-YYYYMMDD main`
2. 同步上游镜像：`git fetch upstream && git branch -f upstream-main upstream/main && git push origin upstream-main`
3. 合并到 `main`：`git checkout main && git merge upstream-main`
4. 如有冲突，优先搜索 `// [idroid-custom:` 锚点核对二开钩子是否完好保留
5. 本地编 `ikernel` + 跑通测试，推送后由 GitHub Actions 或本地打包同签名覆盖安装（`adb install -r`）

---

## 二开模块与钩子索引

### 1. 内核级隐根（Stealth）
- **独立核心文件**：`kernel/stealth_impl.h`（包含 `idroid-hide.conf` 解析、路径隐藏列表、写权限拦截）
- **上游钩子位置**（搜索 `// [idroid-custom:stealth]`）：
  - `kernel/path.h` / `kernel/path.cpp`：路径解析与 `#include "stealth_impl.h"`
  - `kernel/bsd.cpp`：`__mac_syscall("Sandbox", 2, ...)` 对 `file-test-existence` / `file-read*` / `file-write*` 拦截隐藏路径
  - `kernel/bsd_fs.cpp`：隐根写拦截、`Cryptexes/OS` `MNT_RDONLY`、真实感 APFS SSV 根快照哈希
  - `kernel/bsd_net.cpp`：回环敏感端口隔离（`10770`、`27042`、`22`、`2222` 等）
  - `kernel/bsd_sysctl.cpp`：隐根屏蔽 `net.idroid.*` 私有 sysctl
  - `kernel/ipc.cpp`：对隐根沙盒 App 拒绝 `HOST_PRIV_PORT`
  - `kernel/proc.cpp`：按 `stealth_would_hide_exe()` 控制 `TweakInject` / `ElleKit` 注入与激活隐根

### 2. 机型硬件画像与仿真一致性
- **核心定义**：`kernel/identity.h` / `kernel/identity.cpp`（`identity::hardware_profile()`）
- **对齐位置**（搜索 `// [idroid-custom:hw-profile]`）：
  - `kernel/bsd_sysctl.cpp`：CPU 核数/大小核/缓存、`hw.memsize` / `hw.memsize_usable` / `hw.packages`、iOS 下移除 `machdep.cpu.brand_string`
  - `kernel/commpage.cpp`：核心拓扑、内存大小、`128B` 缓存行对齐
  - `kernel/mig.cpp`：`HOST_BASIC_INFO` / `MIG_host_processor_info` 与 W^X `max_protection`
  - `kernel/signals.cpp`：线程 `TPIDR_EL0` (`cpu_register`) 与硬件画像核数对齐
  - `kernel/gpu.cpp` & `kernel/iokit.cpp`：向 guest Metal 展示苹果 GPU 名称（如 `Apple A15 GPU`）
  - `kernel/codesign.cpp`：`csops` 返回 AppStore 校验类别

### 3. App Store / iCloud / FairPlay (`sapd` & `guest/store`)
- **独立目录**：`guest/store/`、`tools/sapd/`、`scripts/build-sapd.sh`、`scripts/build-store.sh`、`app/src/dev/idroid/panel/Sapd.java`
- **钩子位置**：`tools/fwprep/launchd.go`（注册 `redwood_anisetted`）、`kernel/proc.cpp`（`idroid-inject.conf` 规则）、`app/src/dev/idroid/panel/SettingsActivity.java`、`scripts/build-apk.sh`

### 4. GitHub Actions 与固定签名
- `.github/workflows/sync-upstream.yml`：每日定时 / 手动同步 `tiann/iDroid:main` → `upstream-main`，自动检测冲突并在无冲突时提同步 PR
- `.github/workflows/build-custom-apk.yml`：纯 `ubuntu-24.04` 完整自动出包流（免 `xcode-27` 自托管 Mac）：实时编译 `libikernel.so`、`libfwprep.so`、`libsapd.so` 与最新 Android App 代码，自动拉取上游 `tiann/iDroid` `beta` APK 的最新 GPU 库/驱动与基础 iOS 组件，并叠加 `prebuilt-store` Release 中的自研 App Store 守护进程，用仓库 Secret `ANDROID_KEYSTORE` 同签名打包并发布至 `custom-beta` Pre-release（支持手机 `adb install -r` 无损覆盖升级）
- 上游专属工作流（`APK`、`Issues`、`Mac retry`、`PR hygiene`、`PR Review`、`Site`、`Docker`）已在 GitHub 仓库层面直接禁用（零文件改动，不引入后续合并冲突）
