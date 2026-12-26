# 编译说明（供审核复现）

本仓库是 Canopus 原生模块「BandKit 卡包」的发布仓库，`host/` 下为完整 C 源码，不含任何卡图素材。

## 环境

| 项 | 要求 |
| --- | --- |
| 编译器 | LLVM 17（`clang` / `ld.lld` / `llvm-ar`），目标 `thumbv8m.main-none-eabi` |
| Canopus | 官方仓库 + `canopus` CLI（`cargo build --release` 产物） |
| Python | 3.x（`build.sh` 里的逐目标切分） |

```sh
rustup target add thumbv8m.main-none-eabi
# 在 Canopus 仓库根目录
cargo build --release
```

## 构建

```sh
export PATH="<llvm-17>/bin:<canopus 仓库>/target/release:$PATH"
export CANOPUS_ROOT=<canopus 仓库路径>
export CC=clang LD=ld.lld AR=llvm-ar
sh host/build.sh
```

`host/build.sh` 会按 6 个固件目标逐目标生成临时 manifest（各自注入对应的符号常量与 `BP_T*` 宏）后编译，再打成单个 `.canopus`：

```
xiaomi-band-10-3.1.28      xiaomi-band-11-4.100.139
xiaomi-band-10-3.1.33      xiaomi-band-11-4.100.155
                           xiaomi-band-11-4.100.179
                           xiaomi-band-11-4.100.230
```

产物：`host/dist/bandkit_pack-0.3.5.canopus`（versionCode 11）。

## 校验

```sh
canopus package verify host/dist/bandkit_pack-0.3.5.canopus
# 期望输出：package OK
```

`downloads/bandkit_pack-0.3.5.canopus` 即上述产物，可由审核人员自行编译后替换。

## 源码要点（便于审计）

- `src/bandhost.c`：模块主体。激活时 `set_entry` + `ctx->launcher->register_app` 登记应用列表入口；UI 三页（主页面 / 资源包列表 / 卸载确认）；hook 链挂在固件 LVGL POSIX 驱动 open 指针槽，按 basename 匹配卡图名，命中则改写到 `/data/bandkit_pack/themes/<id>/`。
- `src/mem_compat.c`：交叉编译环境缺失的 mem 系列兜底实现。
- `src/icon_bin.c`：模块图标（117×117 ARGB8888），由 `tools/gen_icon_zako_card.py` 生成后内嵌。
- 不写系统分区、不申请额外权限、不联网；仅在 `PACK_ROOT` 下读写自身资源包目录。

## 说明

模块本身**不含卡面图片**。卡面以独立资源包（`.bpack`）形式存在，由配套 AstroBox 插件「BandKit 助手」通过 CanopusConnect 协议写入手环，因此本模块的包体很小，且换卡面不需要重新审计模块。
