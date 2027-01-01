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

## REDMI Watch 6 3.100.043 独立构建

沿用以上工具链，使用包含 P65 revision 3 的 Canopus SDK。单独的 manifest 只绑定 AP SHA-256 `a19b601477569765103eaf468b937bd8026b4d68ffa5c896bde222a79e475858` 对应的目标。POSIX 驱动布局参照 [Corona P65 静态证据](https://github.com/AstralSightStudios/Canopus-Module-Corona/blob/5a933a701dd0dea8a66c5ad4efe0a21204bfc5c8/targets/redmi-watch-6-3.100.043/core-evidence.json)，只匹配 `/` 驱动传入的相对只读卡图路径。原 6 目标仍使用 `host/build.sh`。

```sh
out=downloads/bandkit_pack-0.3.6-RW6-3.100.043.canopus
canopus package --build --manifest host/Canopus.rw6.toml --output "$out"
canopus package verify "$out"
clang -std=c11 -DCANOPUS_HOST=1 -I"$CANOPUS_ROOT/sdk/c" -fsanitize=address,undefined host/tests/redirect.c host/src/icon_bin.c -o host/build/test-redirect
host/build/test-redirect
```

## Android 与资源包

JDK 17、Android SDK Platform 35+、Build Tools 36.0.0。设置 `ANDROID_HOME`，可用 `PLATFORM=android-37.1`、`BUILD_TOOLS=36.0.0` 指定本地版本。脚本生成本地测试签名，仅用于侧载，密钥不提交。

```sh
sh android/build.sh  # android/build/CardStudio-1.0.apk
python3 host/tests/check_rw6.py
```

可选：设置 `CANOPUS_RW6_043_OTA` 为本地完整 OTA，核对哈希、17 个文件名和 LVGL 尺寸。设置 `SAMPLE_OUT` 导出单张门卡 01 测试图包。格式对应 BandKit 助手 `b5e3461`：`BPPK1\n` + 4 字节小端 JSON 字节数 + UTF-8 JSON（id/name/version/files，每项 n 为文件名、s 为字节数）+ 各文件顺序拼接。输出为 368×226 LVGL v9 I8，透明圆角，抖动量化为 252 色。
