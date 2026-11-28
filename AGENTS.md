# AGENTS.md

This file provides guidance to Qoder (qoder.com) when working with code in this repository.

## 项目概览

HachimoDock（哈基米机）是由桌面客户端与 ESP32-P4 设备协作的 AI Agent 桌面终端：

- PC 负责 Agent 状态监听、桌面输入自动化、ASR/TTS、素材预处理、组件管理、OTA 和局域网协同。
- 设备负责显示、按键/摇杆/触控、麦克风采集、本地组件运行、素材播放和受限联网。
- 桌面端为 Tauri 2 + React + Rust；固件为 ESP-IDF/PlatformIO C；Agent bridge 为受管 Node.js sidecar。
- 应用逻辑画布为 640×480，物理面板为 480×640，由固件旋转输出。设备不执行任意 JavaScript，ASR/TTS 不在设备本地运行。

## 代码架构

### 桌面客户端

- `pc/src/`：React UI。`App.jsx` 负责页面组合，`shell/DeviceContext.jsx` 是设备、Agent、外观、USB/Wi-Fi 与实时对话状态的中心，通过 Tauri `invoke`/`listen` 与原生层通信。
- `pc/src-tauri/src/lib.rs`：Tauri 命令与运行时服务编排，包括 bridge 生命周期、Agent 跟随、语音、桌面自动化、组件和系统权限。
- `pc/src-tauri/src/usb_serial.rs`：USB-UART/原生 USB 连接、握手、状态转发和传输编排。`usb_serial/` 下的 `appearance_transaction.rs`、`widget_transaction.rs`、`firmware_transaction.rs`、`transaction_waiters.rs` 等分别承载素材、组件、OTA 和 ACK 匹配策略。
- `pc/src-tauri/src/usb_audio.rs`：设备麦克风 PCM 的 scope、owner、序号、字节数和校验和验证；语音识别、草稿与确认发送由相关 Rust 服务及 UI 状态机共同完成。
- `pc/src-tauri/bridge/`：由 Rust 管理的 Node sidecar。`clawd-backend-service` 挂载 `agent-session-bus`，各 adapter 将不同 Agent 的会话、状态和注入能力统一到本地 HTTP/SSE 接口。
- `pc/builtin-clawpkgs/`：内置组件源码；固件构建和桌面打包都会消费这些资源。

### 固件

- `firmware/main/pet_p4_main.c`：启动顺序、任务协调和主循环。
- `firmware/main/pet_p4_protocol.c`：JSON Lines 协议分发、能力握手和请求校验。
- 显示、输入、音频、组件、素材、OTA、LAN 等分别由 `pet_p4_renderer*`、`pet_p4_input*`、`pet_p4_audio*`、`pet_p4_miniapp*`、`pet_p4_assets*`、`pet_p4_ota*`、`pet_p4_lan*` 等模块承担。
- `firmware/protocol.md` 是跨 PC/设备协议契约；`firmware/tests/protocol_contract_test.py` 会静态核对 PC、固件、组件清单和协议文档是否一致。
- 四个正式目标为 `esp32_p4_wifi6_system_settings_v1`、`esp32_p4_wifi6_system_settings_v3`、`esp32_p4_pico_v1`、`esp32_p4_pico_v3`。WiFi6/Pico 与 v1/v3 的 SDK、分区和镜像不可混用。

### 其他目录

- `integrations/dsh-hachimodock/`：DeepSeek Harness 的 Cordis 插件，提供 owner-only 本地 HTTP/SSE、会话状态和审批中继；与桌面 bridge 共享 DSH adapter 契约。
- `server/community/web/`：社区 Web 静态资源，不是独立云端后端。
- `firmware/factory-config.json`：出厂形象与内置组件配置；完整出厂镜像会重置设备数据。

## 常用命令

每个代码块独立从仓库根目录开始；`pc/` 内的命令用子 shell 执行。桌面文档要求 Node.js 22+，当前 desktop CI 固定 Node 26.13.1，firmware-host 使用 Node 22；复现 CI 时以 workflow 和锁文件为准。

### 桌面开发与构建

```sh
(cd pc && npm ci)
# 完整桌面测试和打包前，按 CI 准备四份 OTA 镜像
python pc/scripts/stage-release-firmware.py
(cd pc && npm test)
(cd pc && npm run test:bridge)
(cd pc && npm run build:web)
```

完整原生开发需要先准备 Node、FFmpeg、bridge、许可证和固件等打包资源：

```sh
(cd pc && npm run prepare:desktop && npm run dev)
```

macOS 需要显式允许开发网页来源：

```sh
(cd pc && PET_MANAGER_ALLOW_DEV_ORIGIN=1 npm run dev)
```

Windows PowerShell：

```powershell
Set-Location pc
$env:PET_MANAGER_ALLOW_DEV_ORIGIN="1"
npm run dev
```

`npm run dev:web` 只预览 React UI，不提供 Tauri IPC、设备连接、系统权限或本机 Agent 功能。正式发布不要设置 `PET_MANAGER_ALLOW_DEV_ORIGIN`。

```sh
# macOS arm64
(cd pc && npm run build:mac)
# Windows x64，在 Windows 开发终端执行
(cd pc && npm run build:win)
```

准备完整桌面资源后再运行 Rust 测试：

```sh
(cd pc && npm run prepare:desktop && cargo test --locked --manifest-path src-tauri/Cargo.toml --lib)
```

仓库没有独立的 `lint` 脚本；桌面 CI 主要执行来源安全检查、Node 测试、bridge 测试、Web 构建和平台相关 Rust 测试：

```sh
node pc/scripts/check-source-safety.mjs
```

### 单个测试

```sh
# React/前端单文件
(cd pc && node --test src/realtime-chat.test.js)

# bridge 单文件
node --test pc/src-tauri/bridge/test/dsh-status-monitor.test.js

# Rust 按测试名过滤
(cd pc && cargo test --locked --manifest-path src-tauri/Cargo.toml --lib widget_v2_recovers_missing_chunk_and_commit_ack_using_device_progress)

# 固件主机单文件
python -m pytest firmware/tests/protocol_contract_test.py -q

# DSH 单文件
node --test integrations/dsh-hachimodock/test/approval.test.js
```

### 固件测试与构建

需要 Python 3.10+、PlatformIO Core 6.1.19、Node.js 22、pytest、Pillow，以及构建目标对应的锁定 SDK。WAMR 构建还需 `WAMR_ROOT` 指向含 `build-scripts/runtime_lib.cmake` 的源码根目录。

```sh
python -m pip install platformio==6.1.19 pytest Pillow
python firmware/tools/build_builtin_bundle.py --check
python -m pytest firmware/tests -q
python firmware/tests/protocol_contract_test.py

(cd firmware && python -m platformio run -e esp32_p4_wifi6_system_settings_v1)
(cd firmware && python -m platformio run -e esp32_p4_wifi6_system_settings_v3)
(cd firmware && python -m platformio run -e esp32_p4_pico_v1)
(cd firmware && python -m platformio run -e esp32_p4_pico_v3)
```

完整固件主机测试还要求真实的 v1/v3 编译数据库和 SDK 输入；CI 通过 `firmware/tools/prepare_ci_sdk.py` 准备，并使用 LLVM/LLD 20.1.8 校验 WASM 产物。不要用手写数据库或空 SDK 替代。

应用镜像输出到 `firmware/.pio/build/<环境名>/firmware.bin`。桌面 OTA 资源可用发布脚本准备：

```sh
python pc/scripts/stage-release-firmware.py
```

### DSH 与 PetUI

```sh
node --test integrations/dsh-hachimodock/test/*.test.js
node --test pc/src-tauri/bridge/packages/agent-session-bus/test/dsh-adapter.test.js
python -m pytest -q pc/skills/petui/scripts pc/tests/test_petui_package_traversal.py
```

## 跨层修改要点

- 协议行为以 `hello` 上报的实际能力和 `firmware/protocol.md` 为准，不能只按版本号推断。修改 topic、payload、错误码或能力字段时，同时检查 PC Rust、固件 C、React 状态机和跨层契约测试。
- USB/LAN 事件必须绑定设备身份、连接代次和 boot；旧连接的迟到 ACK、录音结束或审批事件不能作用于新连接。
- 素材、组件和 OTA 是事务性写入。明确拒绝与结果未知必须区分；超时或丢失 ACK 不代表未写入，不得盲目重放变更。先通过只读 status 和精确进度证据决定下一步。
- 语音识别完成只产生草稿；发送必须由用户显式确认。桌面输入还需冻结目标应用/窗口/编辑器，目标不明或写入结果未知时停止，不猜选历史会话。
- bridge 只允许回环监听，并通过 owner-private capability descriptor 鉴权。不要暴露端口、把 token 放入 URL/设置/命令参数，或削弱 Windows ACL/POSIX 权限检查。
- 组件安装与升级保持组件 ID 稳定；设备能力、WASM/媒体预算和包内路径校验不能绕过。当前交付格式为 `.hachiapp`，历史 `.clawpkg` 仍需兼容读取。
- `prepare:desktop` 会生成运行时并校验打包输入；生成的 Node/FFmpeg、bridge 和固件镜像由脚本准备，不要提交生成二进制或本地缓存。
- 许多源码文件头部包含 `[Input]`、`[Output]`、`[Pos]`、`[Sync]` 元数据；修改行为时保持这些说明与实现同步。

## 验证边界

Node、Rust 和固件主机测试不等于实机验收。涉及 USB/Wi-Fi、触控、显示帧率、录音/播放、AEC、OTA 回滚或长稳的修改，需要按 `firmware/BUILD.md` 和 `firmware/docs/board-soak.md` 另行进行硬件验证；ignored 实机测试不会自动运行。

关键文档：`README.md`、`pc/README.md`、`pc/docs/runtime-dependencies.md`、`firmware/BUILD.md`、`firmware/protocol.md`、`integrations/dsh-hachimodock/README.md`、`.github/workflows/source-checks.yml`。
