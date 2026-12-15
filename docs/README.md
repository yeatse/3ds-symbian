# 文档索引

| 主题 | 文档 |
| --- | --- |
| 开发主线：现状、下一步、里程碑、环境、工具、配置项、打包 | [development.md](development.md) |
| Bring-up 专题：重定位与补丁、HLE、渲染、音频、存档、真机启动 | [bring-up.md](bring-up.md) |
| 性能优化专题：真机数据、成本模型、已采用和已否决的优化 | [performance.md](performance.md) |
| 参考：目标版本的二进制事实 | [reference/title-aqew.md](reference/title-aqew.md) |
| 参考：808 的 BCM2763 GPU 驱动实测 | [reference/bcm2763.md](reference/bcm2763.md) |
| 参考：立项时的原始规格（历史文件） | [reference/SPEC.md](reference/SPEC.md) |
| 参考：CTR2Belle 可行性方案（历史文件） | [reference/CTR2Belle-feasibility.md](reference/CTR2Belle-feasibility.md) |
| 安装和使用试用包 | [../DEPLOY.md](../DEPLOY.md) |

2026-12-15 之前的逐条决策（D1–D112）、逐日进度和逐版实验记录已归纳进上面的文档。需要原文时从 git 取：

```sh
git show 0d9fbc6:docs/decisions.md      # D 编号
git show 0d9fbc6:docs/status.md         # 逐日证据和哈希
git show 0d9fbc6:docs/performance-808.md
git show 0d9fbc6:docs/engine-hle.md
```
