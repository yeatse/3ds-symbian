# 迁移到新服务器

开发默认在 `evoxt` 上进行。要换服务器时，在 Mac 上执行一条命令：

```sh
OLD=root@evoxt.yeatse.com NEW=root@NEW_HOST
M=$(ssh $OLD cat /root/oot3d-symbian/scripts/migrate.sh)
sh -c "$M" migrate.sh --dry-run $OLD $NEW   # 先预演
sh -c "$M" migrate.sh $OLD $NEW
```

脚本直接从旧服务器读取，Mac 上不需要仓库的克隆。

前提：

- Mac 能用 ssh 免密登录两台服务器，并且 `gh` 已登录到拥有 `yeatse/oot3d-symbian` 的账号。
- 新服务器建议和旧的同一个发行版（目前是 Ubuntu 26.04）和同一个 CPU 架构。EKA2L1 的构建目录是
  整个复制过去的，编译器或 Qt 版本不同的话，增量编译会失效，需要全量重编（见下文）。
- 新服务器的磁盘剩余空间要比复制的数据量（目前约 4.2GB）多出 6GB 以上，脚本会先检查。

## 各部分怎么到新服务器

| 内容 | 方式 |
| --- | --- |
| 本仓库 | 给新服务器生成一把新的 deploy key（只对本仓库可写），用 `gh` 登记后从 GitHub 克隆 |
| `/root/oot3d-local`（游戏文件） | 从旧服务器经 Mac 用 `tar \| zstd` 中转，**不经过 GitHub** |
| `/.local/share/EKA2L1`（ROM、各盘、安装的应用、`config.yml`） | 同上 |
| `/root/EKA2L1`（源码、未提交的诊断补丁、Release 构建） | 同上，保留增量编译能力 |
| Symbian SDK 0.3.3 和 symbian CLI | `bootstrap.sh` 从 `yeatse/symbian-platform` 的 v0.3.3 release 下载 |
| `eka2l1-attached` 补丁 | `bootstrap.sh` 克隆 `yeatse/symbian-platform` 的同名分支，覆盖进 CLI 的虚拟环境 |
| 系统依赖、Python 环境、配置、EKA2L1 服务 | `bootstrap.sh` |

迁移开始前，脚本会提醒旧服务器上还没提交、或者还没推送的仓库改动。这些改动不会跟着迁移，
需要先提交并推送。

## 迁移之后

- `ssh root@NEW_HOST`，`cd /root/oot3d-symbian`，`source scripts/env.sh` 即可继续开发。
- `bootstrap.sh` 最后会跑一遍工具测试、构建 runtime，并显示 EKA2L1 的状态。
- 旧服务器的 deploy key 在 GitHub 仓库的 Settings → Deploy keys 里，不用了就删掉。
- 记得同步更新 `AGENTS.md`、`docs/environment.md` 里的主机名。

## 只在新服务器上重建（不依赖旧服务器）

旧服务器不可用时：

1. 手动生成 deploy key 并克隆仓库（步骤参照 `migrate.sh` 的"Target deploy key and clone"一节），
   然后执行 `scripts/bootstrap.sh`。
2. 游戏文件：把已解密的 CIA 放到 `/root/oot3d-local/input/`，执行
   `tools/extract_cia.py /root/oot3d-local/input/b-zeldaoot3dc.cia /root/oot3d-local/game`。
   用 `docs/title-aqew.md` 里的哈希核对结果。
3. EKA2L1：
   `git clone --recursive -b ios-next https://github.com/yeatse/EKA2L1 /root/EKA2L1`，
   再 `cmake -S /root/EKA2L1 -B /root/EKA2L1/build -G Ninja -DCMAKE_BUILD_TYPE=Release`，
   然后 `cmake --build /root/EKA2L1/build --target eka2l1_qt`。单核机器上要好几个小时。
   最后用 `git apply` 打上 `eka2l1-patch/` 里的补丁。
4. 808 固件：要重新安装 RM-807 设备，固件需要你另外提供。可以用控制 API 的
   `POST /v1/devices` 安装。
