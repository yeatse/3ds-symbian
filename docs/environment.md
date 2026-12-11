# 开发环境

服务器 `evoxt`（`ssh root@evoxt.yeatse.com`）：Ubuntu 26.04，x86_64，1 核，2GB 内存，
没有 swap。磁盘 20GB，环境搭好后剩余约 10GB。

## 目录

| 路径 | 内容 |
| --- | --- |
| `/root/oot3d-symbian` | 本仓库 |
| `/root/oot3d-local/input/` | 原始 CIA |
| `/root/oot3d-local/game/` | `extract_cia.py` 的输出：`code.bin`、`exheader.bin`、`romfs/`、`title.json` |
| `/root/oot3d-local/generated/` | 分析器生成的 `oot3d.reloc`、`oot3d.patch`、审计报告 |
| `/root/.venvs/oot3d` | 分析工具用的 Python 3.14 环境 |
| `/root/symbian-sdk` | symbian-platform 0.3.3 原生 SDK |
| `/root/.venvs/symbian` | symbian CLI（含 `eka2l1-attached` 补丁） |
| `/root/symbian-platform` | symbian-platform 源码，`eka2l1-attached` 分支 |
| `/root/EKA2L1` | EKA2L1 源码（ios-next），Release 构建在 `build/` |
| `/.local/share/EKA2L1` | EKA2L1 数据目录：ROM、各盘、`config.yml`、`EKA2L1.log` |

`scripts/bootstrap.sh` 负责整机准备（系统依赖、SDK、CLI、配置、EKA2L1 服务），内部会调用 `setup.sh`。
`scripts/setup.sh` 可以重复执行：创建 `local_assets` 软链接，按 `requirements.txt` 补装
Python 依赖。`source scripts/env.sh` 导出以下变量：`OOT3D_ROOT`、`OOT3D_LOCAL`、
`OOT3D_GAME`、`EKA2L1_SRC`、`EKA2L1_CONTROL`，并把两个虚拟环境和 `tools/` 加进 PATH。

## Git

- `origin` 是 `git@github-oot3d:yeatse/oot3d-symbian.git`。`github-oot3d` 是 `/root/.ssh/config`
  里的别名，指向本机专属的 deploy key `/root/.ssh/oot3d_deploy`。
- 提交身份已经在仓库级配置为 `Yang Chao <iyeatse@gmail.com>`。

## EKA2L1

- 以 systemd 临时单元运行，带 `--debug-control-port 8767`，显示输出到 Xvfb `:99`（单元
  `eka2l1-xvfb`）。前端的标准输出写到 `/root/eka2l1-release.log`，模拟器日志写到
  `/.local/share/EKA2L1/EKA2L1.log`。
- `scripts/eka2l1_restart.sh [NAME=VALUE...]` 停掉当前的前端，重新启动为单元 `eka2l1-oot3d`，
  并把参数作为环境变量传给新进程，例如 `OOT3D_TRAP_ENABLE=1`。它会等控制 API 恢复响应后才返回。
  临时单元在服务器重启后不会自动恢复，重启后重新执行这个脚本即可。
- 不要给 EKA2L1 进程设置 `HOME`，否则数据目录会换到别处，已经装好的设备会"消失"。
- 增量重编：`cmake --build /root/EKA2L1/build --target eka2l1_qt`。服务器只有 1 核，改动只涉及几个
  源文件时需要几分钟，改公共头文件可能要一个小时以上。
- 当前设备是 RM-807（808 PureView），CPU 后端为 dyncom（陷阱 PC 精确）。切换后端用
  `PATCH /v1/config {"cpuBackend":"dynarmic"}`，重启前端后生效。
- 服务器 2 核 2GB，另有 2GB swap；重编用 `ninja -j2`。构建要用 `systemd-run` 跑，
  ssh 断开会杀掉直接启动的编译，留下 0 字节的 `.o`，导致链接时报未定义符号。

### 控制 API 常用端点

```sh
B=http://127.0.0.1:8767/v1
curl -s $B/status                       # 设备、会话、帧数
curl -s $B/session                      # 当前应用状态，lastExit.fatal 记录 panic
curl -s -o shot.png $B/screenshot       # 客体画面
curl -s "$B/log?tail=200"               # 日志末尾
curl -s -X POST $B/input/sequence -H 'Content-Type: application/json' \
     -d '{"steps":[{"key":"center","holdMs":100}]}'
curl -s -X PUT --data-binary @f "$B/files?path=E:/oot3d/x"   # 往客体 E: 盘写文件
```

`GET /v1` 列出全部端点。完整说明见 EKA2L1 源码 `src/emu/control/README.md`。

## runtime 构建与运行

```sh
cd runtime
symbian app build --project .                            # 构建两遍并校验可复现性，输出在 .symbian/build/
SYMBIAN_ATTACHED_TIMEOUT=60 symbian app run --project .  # 构建、打 SIS、安装、启动、截图，等退出或超时
```

- `symbian app run` 连接常驻的 EKA2L1（全局设置 `control`，见 `~/.symbian/config/emulator.json`），
  不会再启动新的模拟器实例。
- 不设 `SYMBIAN_ATTACHED_TIMEOUT` 时，会一直等到应用自己退出。设了的话，超时还没退出的应用会被
  关掉，这种情况算通过。客体 panic 时退出码非零。
- 每次运行的证据放在 `runtime/.symbian/runs/attached-*/`。
- 客体 `RDebug::Printf` 的输出属于日志类别 `Emulated.Stdout`，默认过滤器把它关了。
  `scripts/selftest.sh` 会通过 `PATCH /v1/config {"logFilter": ...}` 打开它（立即生效并写回配置）。

## M0 自检

```sh
scripts/eka2l1_restart.sh OOT3D_TRAP_ENABLE=1   # 不带参数则陷阱关闭
scripts/selftest.sh --expect-trap               # 陷阱关闭时不带 --expect-trap
```

切换 CPU 后端：`PATCH /v1/config {"cpuBackend":"dyncom"}`，然后重启前端。

## 用 GDB 停在陷阱处

1. 把 `config.yml` 里的 `enable-gdb-stub` 改成 `true`。打开后前端启动时会阻塞，直到 gdb 连上。
2. 后台运行 `scripts/eka2l1_restart.sh OOT3D_TRAP_ENABLE=1 OOT3D_TRAP_BREAK=1`，等 `127.0.0.1:24689` 开始监听。
3. `gdb-multiarch -ex 'set architecture arm' -ex 'target remote 127.0.0.1:24689' -ex continue`，然后启动客体程序。
4. 命中陷阱时 gdb 收到 SIGTRAP，停在出错指令上。这个 gdbstub 不支持 `detach`，用完直接退出 gdb，
   把 `enable-gdb-stub` 改回 `false`，再重启前端。

## 着色器校验

`tools/validate_shaders.py DIR`：用 glslangValidator 以 `#version 100` ES 编译，并检查 SPEC 2.4
禁止的写法（带参数宏、`texelFetch`、`gl_VertexID`、MRT、整数采样器、扩展指令、片元着色器
默认 `highp`）。
