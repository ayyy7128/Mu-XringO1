# Mu-XringO1 (Project Silicium UEFI for Xiaomi XRING O1)

本仓库为小米玄戒 **XRING O1** 平台基于 [Project Silicium](https://github.com/Project-Silicium/Mu-Silicium) 移植的 ARM64 UEFI 固件源码（仅包含芯片层 `O1Pkg`、板级 `jinghuPkg` / `dijunPkg` / `violinPkg` 及 `BootShim` 增量文件，需叠加在 Project Silicium 源码树上编译）。

## 已验证机型与状态

| 机型 | 代号 | 内存 / 核心 | UEFI 版本 | 实机状态 |
| :--- | :--- | :--- | :--- | :--- |
| 小米 Pad 7 Ultra | `jinghu` | 12 GiB / 10-Core SMP | `v79-multiboot` | ✅ 已实机验证：10 核 SMP + 12G RAM 进 Windows 11 25H2 桌面；UEFI 3 项双系统菜单（Win11 / Android `_a` / Power Off）实机切回 Android 成功 |
| 小米 15S Pro | `dijun` | 16 GiB / 10-Core SMP | `v7-multiboot` | ✅ 已实机验证：10 核 SMP + 16G RAM 进 Windows 11 25H2 桌面；UEFI 多系统选单处于验证收尾阶段 |
| 小米 Pad 7S Pro | `violin` | 12 GiB / 10-Core SMP | `v1-usb-boot` | ✅ 已实机验证：ARM64 Image 头 BootShim + SC660X Type-C Host + UEFI 外置 USB 启动进 Windows 11 Build 26300 桌面（3200×2136 GOP，当前 DSDT 为纯外置 USB 安全版，未暴露内置 `UFS0`） |

## 目录结构

- `Silicon/Xring/O1Pkg/`：玄戒 O1 芯片公共 DXE 与库
  - `O1GopDxe`：读取已初始化的 DPU Mixer 帧缓冲输出原生 GOP
  - `O1UfsDxe`：UFS LUN2 块设备与 GPT 只读/启动引导访问
  - `O1AcpiDxe`：10 核 SMP MADT/GTDT/PPTT/DSDT 生成、SC660X Type-C Host 支持、Windows 11 25H2 / Build 26300 双版本 ExitBootServices 内存安全裁剪补丁
  - `O1PmicKeyDxe`：音量键/电源键 SPMI 轮询输入
  - `O1FdtDxe`：设备树保留内存解析
  - `Applications/O1AndroidBoot` & `Library/O1MultiBootMenuLib`：免切槽双系统引导选单（支持通过 `PcdO1AndroidSlotSuffix` / `PcdO1MenuTitle` 板级覆盖）
- `Platforms/Xiaomi/jinghuPkg/`：小米 Pad 7 Ultra 内存映射（12 GiB 安全布局，避开 `rsv_mem_wifi_dma@5dc80000` 与 `border_prot_mem1@2ffffe000`）、SMBIOS 与 ACPI DSDT
- `Platforms/Xiaomi/dijunPkg/`：小米 15S Pro 内存映射（16 GiB 安全布局）、SMBIOS 与 ACPI DSDT
- `Platforms/Xiaomi/violinPkg/`：小米 Pad 7S Pro 内存映射（12 GiB 安全布局）、SMBIOS (`25053RP5CC`)、UEFI 外置 USB 引导配置与纯外置 USB 安全版 ACPI DSDT（含 `XRNG3653` 触控，暂不暴露内置 `UFS0` 以保护原厂 GPT）
- `BootShim/`：Linux Image 头部垫片（`REQUIRES_KERNEL_HEADER=1` 输出标准 64B ARM64 Image 头并 4 KiB 对齐，兼容 `violin` ABL 校验）
- `scripts/`：WSL CLANGDWARF 编译打包参考脚本

## 安全提醒

- 玄戒 O1 机型**不支持 `fastboot boot`**，必须刷入非活动槽位 `boot_b` 测试，**严禁触碰 `boot_a`、`uefi_a`、`uefi_b`**。
- 刷机与分区前务必先阅读配套文档仓 [ayyy7128/O1-WoA-Guides](https://github.com/ayyy7128/O1-WoA-Guides) 中的《玄戒 O1 GPT 双重校验与 WinPE 分区防砖指南》。

## 关联仓库

- 驱动源码与适配矩阵：[ayyy7128/O1-WoA-Drivers](https://github.com/ayyy7128/O1-WoA-Drivers)
- GPT 防砖护栏、安装与双系统指南：[ayyy7128/O1-WoA-Guides](https://github.com/ayyy7128/O1-WoA-Guides)

## 致谢

- 感谢 [@ChaYeWuu](https://github.com/ChaYeWuu) 贡献小米平板 7S Pro（`violin` / `O81A`）完整板级支持、SC660X Type-C USB Host（C-C 线强制 Rp Host 与 Android 切槽恢复 DRP）、ARM64 Image 头 BootShim 适配，以及 Windows 11 Build 26300 ExitBootServices 内核补丁（PR [#1](https://github.com/ayyy7128/Mu-XringO1/pull/1)）。
- 感谢 [Project Silicium](https://github.com/Project-Silicium/Mu-Silicium) 与 EDK2 / Project Mu 上游社区提供的 ARM64 UEFI 基础设施。

## 开源协议与免责声明

- **开源协议**：本项目基于 `BSD-2-Clause-Patent` 协议开源（与 EDK2 / Project Silicium 保持一致），详见 [LICENSE](LICENSE)。
- **免责声明**：本仓库提供的 UEFI 固件源码与构建产物均为**早期实验性质**的社区移植成果，**不提供任何形式的明示或暗示担保**。刷写固件、修改分区表或引导第三方操作系统存在导致数据丢失、系统无法启动、硬件损坏乃至设备变砖的高风险。继续使用即表示你已充分了解风险并自愿承担全部后果，作者及贡献者不对任何直接或间接损失负责。本项目与小米集团、ARM、Microsoft 无任何官方关联。
