# Mu-XringO1 (Project Silicium UEFI for Xiaomi XRING O1)

本仓库为小米玄戒 **XRING O1** 平台基于 [Project Silicium](https://github.com/Project-Silicium/Mu-Silicium) 移植的 ARM64 UEFI 固件源码（包含芯片层 `O1Pkg`、板级 `jinghuPkg` / `dijunPkg` / `violinPkg`、`BootShim` 及配套 KernelSU 同步模块源码，需叠加在 Project Silicium 源码树上编译）。

## 机型支持与验证状态

| 机型 | 代号 | 内存 / 核心 | UEFI 版本 | 实机状态 |
| :--- | :--- | :--- | :--- | :--- |
| 小米 Pad 7 Ultra | `jinghu` | 12 GiB / 10-Core SMP | `v80-os234-univ` | ✅ **已实机验证通过**（三系统合并版 + HyperOS 2/3/4 通用安全内存映射） |
| 小米 15S Pro | `dijun` | 16 GiB / 10-Core SMP | `v80-os234-univ` | ✅ **已实机验证通过**（三系统合并版 + HyperOS 2/3/4 通用安全内存映射 + 完整 9-HID DSDT，Win11 25H2 触控/Wi-Fi 7/蓝牙/GPU/电池/按键/NPU 实测通过） |
| 小米 Pad 7S Pro | `violin` | 12 GiB / 10-Core SMP | `v80-os234-univ` | ✅ **已实机验证通过**（对齐 `jinghu` 架构：内置 UFS `QCOM24A5` + HyperOS 2/3/4 通用安全内存映射 + 5 项多系统选单，已实测进 Windows 11 桌面） |

## HyperOS 2 / 3 / 4 通用安全内存映射（`v80-os234-univ`）

为兼容不同版本 HyperOS ABL 的保留内存区间（包含 HyperOS 4 早期低地址保留区、Display Logo 帧缓冲前移至 `0x20000000` 及 HyperOS 2 的 88 MiB XHEE 保留区 `0x70010000..0x75810000`），`jinghu` / `dijun` / `violin` 三机型均已统一采用交集安全内存映射与对应的 EBS 安全 RAM 白名单：
- `Low RAM 1`：`0x011400000 .. 0x020000000`（236 MiB）
- `Display Reserved`：`0x020000000 .. 0x034200000`（`DPU_LOGO_MEM_MIN = 0x20000000`）
- `Low RAM 1B`：`0x04A400000 .. 0x05DC80000`（312.5 MiB）
- `Low RAM 2`：`0x075810000 .. 0x0A0000000`（679.94 MiB）
- `Low RAM 3`：`0x0A1100000 .. 0x0B4000000`（303 MiB）

## 三系统引导与双槽全 UEFI 机制（v80 合并版）

开机选单提供 5 项（默认 5 秒自动进 Windows，音量键上下选择、电源键确认）：
1. **WINDOWS 11 ARM64 (ESP)**：引导 ESP 分区中的 Windows Boot Manager（支持 Win11 25H2 与 Build 26300 双版本 EBS 补丁；三机型统一采用内置 UFS `UFS0 (ACPI\QCOM24A5)` + 延迟 xHCI 初始化架构，避免 DXE 阶段占用 xHCI 影响 Windows 启动）。
2. **ANDROID HYPEROS (AUTO SLOT)**：
   - **第一优先级（ESP 优先）**：先自动挂载 ESP 文件系统并查找 `\EFI\Android\boot.img`（兼容 `boot_a.img` / `boot_b.img` / `\Android\boot.img`），校验为合法 ARM64 Android 内核后配对 LUN2 上有效的 `vendor_boot_<slot>` / `init_boot_<slot>` / `vbmeta_<slot>` 直启 Android（支持**双槽全刷 UEFI**）。
   - **第二优先级（异槽回退）**：若 ESP 中未找到有效 `boot.img`，自动回退扫描对端槽位（及另一槽位）LUN2 上的 Android `boot_<slot>`。
3. **ANDROID RECOVERY**：支持**双槽全 UEFI 场景直启原厂 Android Recovery**！复用 ESP `\EFI\Android\boot.img`（或回退 `boot_<slot>`）内核，配对 `vendor_boot_<slot>` + `recovery_<slot>`（若无独立 `recovery` 分区则加载 `vendor_boot` 内 Recovery ramdisk），自动移除 `androidboot.force_normal_boot` 直接引导进入 Recovery。
4. **LINUX**：通过 `O1LinuxBoot.efi` 从 ESP 加载 `\LINUX\Image`（自动回退 `\STEAMOS\Image`）、可选 `initramfs.img` 与 `cmdline.txt` 直接启动 ARM64 Linux。
5. **POWER OFF**：干净关机。

## 配套 KernelSU 模块 (`tools/O1-ESP-Boot-Sync-KSU`)

用于在 Android 内自动识别当前槽位（`_a`/`_b`）与 ESP 分区，严格校验当前槽位 `boot` 为合法 Android ARM64 内核（防误把 UEFI 镜像覆盖到 ESP），并原子写入 ESP 的 `\EFI\Android\boot.img`：
- **一键自动部署**：在 KernelSU 中刷入 `O1-ESP-Boot-Sync-KSU.zip` 时自动执行一次同步。
- **手动同步**：在 KernelSU Manager 点击模块「操作 / Action」按钮一键重新同步，或在终端执行 `su -c o1-sync-boot`（支持 `--slot a|b` 与 `--esp /dev/block/...`）。

## 目录结构

- `Silicon/Xring/O1Pkg/`：玄戒 O1 芯片公共 DXE、应用与库
  - `O1GopDxe`：读取已初始化的 DPU Mixer 帧缓冲输出原生 GOP
  - `O1UfsDxe`：UFS LUN2 块设备与 GPT 只读/启动引导访问
  - `O1AcpiDxe`：10 核 SMP MADT/GTDT/PPTT/DSDT 生成、SC660X Type-C Host 支持、Windows 11 25H2 / Build 26300 双版本 ExitBootServices 内存安全裁剪补丁
  - `O1PmicKeyDxe`：音量键/电源键 SPMI 轮询输入
  - `O1FdtDxe`：设备树保留内存解析
  - `Applications/O1AndroidBoot` & `Applications/O1LinuxBoot` & `Library/O1MultiBootMenuLib`：三系统合并选单（ESP 优先 Android + 异槽回退 + Linux 直启）
- `Platforms/Xiaomi/jinghuPkg/`：小米 Pad 7 Ultra 内存映射（12 GiB）、SMBIOS 与 ACPI DSDT
- `Platforms/Xiaomi/dijunPkg/`：小米 15S Pro 内存映射（16 GiB）、SMBIOS 与 ACPI DSDT
- `Platforms/Xiaomi/violinPkg/`：小米 Pad 7S Pro 内存映射（12 GiB）、SMBIOS (`25053RP5CC`) 与对齐 `jinghu` 架构的 ACPI DSDT（含内置 `UFS0 (ACPI\QCOM24A5)` 与 `XRNG3653` Novatek 触控）
- `BootShim/`：Linux Image 头部垫片（`REQUIRES_KERNEL_HEADER=1` 输出标准 64B ARM64 Image 头并 4 KiB 对齐，兼容 `violin` ABL 校验）
- `tools/O1-ESP-Boot-Sync-KSU/`：KernelSU ESP Boot 自动/手动同步模块源码
- `scripts/`：WSL CLANGDWARF 编译打包参考脚本

## 安全提醒

- 玄戒 O1 机型**不支持 `fastboot boot`**，首次测试强烈建议仅刷入**非活动槽位**（保留另一槽位原厂 Android 保底）；若要双槽均刷 UEFI，请务必先通过 KSU 模块确认 ESP 已生成有效的 `\EFI\Android\boot.img`。
- **严禁刷写 `uefi_a`、`uefi_b` 分区**。
- 刷机与分区前务必先阅读配套文档与驱动仓：[ayyy7128/O1-WoA-Drivers](https://github.com/ayyy7128/O1-WoA-Drivers)。

## 致谢

- 感谢 [@ChaYeWuu](https://github.com/ChaYeWuu) 贡献小米平板 7S Pro（`violin` / `O81A`）完整板级支持、SC660X Type-C USB Host（C-C 线强制 Rp Host 与 Android 切槽恢复 DRP）、ARM64 Image 头 BootShim 适配，以及 Windows 11 Build 26300 ExitBootServices 内核补丁（PR [#1](https://github.com/ayyy7128/Mu-XringO1/pull/1)）。
- 感谢 [Project Silicium](https://github.com/Project-Silicium/Mu-Silicium) 与 EDK2 / Project Mu 上游社区提供的 ARM64 UEFI 基础设施。

## 开源协议与免责声明

- **开源协议**：本项目基于 `BSD-2-Clause-Patent` 协议开源（与 EDK2 / Project Silicium 保持一致），详见 [LICENSE](LICENSE)。
- **免责声明**：本仓库提供的 UEFI 固件源码、预编译镜像及模块均为**早期实验性质**的社区移植成果，**不提供任何形式的明示或暗示担保**。刷写固件、修改分区表或引导第三方操作系统存在导致数据丢失、系统无法启动、硬件损坏乃至设备变砖的高风险。继续使用即表示你已充分了解风险并自愿承担全部后果，作者及贡献者不对任何直接或间接损失负责。本项目与小米集团、ARM、Microsoft 无任何官方关联。
