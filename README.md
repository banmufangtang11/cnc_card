# CNC 控制卡 FPGA 设计

> 基于 **Altera Cyclone IV GX** 的 PCIe 数控（CNC）运动控制卡。采用「PCIe 主机接口 + FPGA 运动控制 + Nios II 软核辅助」三层架构，实现 4 轴（X/Y/Z/A）运动控制、编码器反馈、手轮输入、回零定位与刀具管理等完整数控功能。

[English](README.en.md) | 默认语言：中文

---

## 目录

- [1. 项目概述](#1-项目概述)
- [2. 系统架构与层次划分](#2-系统架构与层次划分)
- [3. 目录结构](#3-目录结构)
- [4. 核心工作流](#4-核心工作流)
- [5. 模块功能详解](#5-模块功能详解)
- [6. 时钟域](#6-时钟域)
- [7. 构建与使用](#7-构建与使用)
- [8. 技术指标](#8-技术指标)

---

## 1. 项目概述

本设计是一张基于 FPGA 的 CNC 运动控制卡，通过 **PCIe Gen1 x4** 接口与上位机通信，由 Linux 侧 PCIe 字符设备驱动完成寄存器读写、中断响应与数据收发。FPGA 内部实现完整的运动控制流水线：从上位机下发的运动指令经 PCIe 事务层解析、FIFO 缓冲，最终由 DDA 插补器转化为脉冲序列，驱动步进/伺服电机完成插补、JOG、手轮与回零等运动。

### 1.1 关键特性

- **接口**：PCIe Gen1 x4，Avalon-ST 事务层，支持 MSI 中断
- **器件**：Altera Cyclone IV GX（`EP4CGX75CF23I7`）
- **轴数**：4 轴（X/Y/Z/A），支持 8 路脉冲输出（p1–p8，第 8 轴可被换刀机构复用）
- **运动模式**：DDA 直线插补、JOG 手动、手轮（MPG）、自动回零四种模式无缝切换
- **编码器**：A/B 相 4 倍频计数，支持增量（delta）与绝对（count）位置回传
- **辅助功能**：刀具测量、刀库换刀、辅助功能反馈（含中断上报）
- **软核**：Nios II 处理器 + Avalon 总线，承担 EtherCAT 从站（SSC）等外设任务

---

## 2. 系统架构与层次划分

系统自顶向下划分为 **5 个功能层次**，各层职责单一、边界清晰：

```
┌──────────────────────────────────────────────────────────────┐
│                       上位机（PC / Linux）                     │
│              cnc_card 驱动（drv/，PCIe 字符设备）              │
└──────────────────────────────┬───────────────────────────────┘
                               │  PCIe Gen1 x4
┌──────────────────────────────▼───────────────────────────────┐
│  L1  PCIe 接口层（rtl/PCIECORE.v 及子模块）                    │
│       物理/链路层 → 事务层(TX/RX) → 配置空间 → FIFO 缓冲        │
├──────────────────────────────────────────────────────────────┤
│  L2  数据缓冲与搬运层（fifo31/fifo33/test_fifo/ext_inf）       │
│       指令缓冲、跨时钟域搬运、寄存器映射                        │
├──────────────────────────────────────────────────────────────┤
│  L3  运动控制层（dda/jog/hand_wheel/motor_ctrl/sel_assign 等） │
│       插补、手动控制、回零、模式选择                            │
├──────────────────────────────────────────────────────────────┤
│  L4  编码器与反馈层（filter_encode/encode_pd/pctocard_count）  │
│       信号滤波、位置计数、卡位置回传                            │
├──────────────────────────────────────────────────────────────┤
│  L5  辅助控制层（tool_* / aux_fbac / co_assign）               │
│       刀具测量、换刀、轴信号分配、辅助反馈                       │
└──────────────────────────────────────────────────────────────┘
```

| 层次 | 名称 | 核心模块 | 职责 |
|------|------|---------|------|
| **L1** | PCIe 接口层 | `PCIECORE`、`PCIEbot`、`txproc`、`rxproc`、`rsstinf`、`cfgspace` | 完成 PCIe 物理层/数据链路层/事务层协议，TLP 收发、配置空间管理、中断产生 |
| **L2** | 数据缓冲与搬运层 | `fifo31`、`fifo33`、`test_fifo`、`ext_inf` | 缓冲上位机指令与待回传数据，隔离时钟域，统一数据通路 |
| **L3** | 运动控制层 | `dda`、`interpolation`、`jog`、`hand_wheel`、`motor_ctrl`、`motor_ctrl_xy`、`sel_assign`、`jog_sel`、`zero_sel`、`check`、`clk_2ms` | 产生运动脉冲，实现插补/手动/回零等运动逻辑与模式仲裁 |
| **L4** | 编码器与反馈层 | `filter_encode`、`encode_pd`、`encode_pd_a`、`pctocard_count` | 编码器信号滤波、4 倍频计数、卡位置统计 |
| **L5** | 辅助控制层 | `tool_set_ctrl`、`tool_mag_ctrl`、`aux_fbac`、`co_assign`、`key_hold`、`key_gen` | 刀具测量/换刀、辅助状态反馈、轴输出分配、按钮消抖 |

### 2.1 Nios II 软核子系统（`qsys/`）

除 FPGA 逻辑外，系统还包含一个 Qsys 生成的 **Nios II 软核处理器系统**：

- **处理器**：Nios II（含 JTAG 调试模块、指令主端口）
- **总线**：Avalon MM 互连，挂接片上内存、RAM、JTAG UART、EPCS Flash 控制器
- **外设**：SPI 接口、EPCS 串行 Flash、PIO
- **软件**：`qsys/software/ssc-io` 为 EtherCAT 从站协议栈（SSC，含 `ec_def.h`、`main.c`），`qsys/software/main.c` 为独立应用程序

---

## 3. 目录结构

```
cnc_card/
├── rtl/                  # 顶层 RTL 源码（Verilog + 少量 VHDL）
│   ├── CNC_CARD.v        #   系统顶层模块
│   ├── PCIECORE.v        #   PCIe 核心接口
│   ├── *.v               #   各功能模块（运动控制/编码器/刀具等）
│   ├── bsf/              #   Block Symbol File（原理图符号）
│   └── other/            #   VHDL 辅助源文件
├── ip/                   # Quartus IP 核
│   ├── fifo/             #   FIFO 核（fifo1/fifo3/fifo31/fifo33/queue）
│   ├── pcie_hard/        #   PCIe 硬核（含 SerDes、示例 DMA）
│   ├── pll/              #   系统 PLL（altpll0）
│   ├── ram/              #   双端口 RAM
│   ├── rom/              #   S 曲线 ROM（line_rom_ip）
│   ├── lpm_counter/      #   LPM 计数器
│   └── test/             #   测试 PLL
├── qsys/                 # Qsys / Nios II 软核系统
│   ├── hardware/         #   Qsys 硬件定义与生成文件（qsys.qsys、qsys.sopcinfo 等）
│   └── software/         #   Nios II 软件（ssc-io EtherCAT 从站、main.c）
├── drv/                  # Linux PCIe 字符设备驱动
│   ├── src/cnc_card.c    #   驱动主实现
│   ├── inc/              #   头文件（cnc.h、cncdrive_cmd.h）
│   ├── Makefile          #   编译脚本
│   ├── install_driver.sh #   安装脚本
│   └── remove_driver.sh  #   卸载脚本
├── par/                  # Quartus 项目主目录
│   ├── CNC_CARD.qpf      #   Quartus 项目文件
│   ├── CNC_CARD.qsf      #   Quartus 设置文件（引脚/时序/文件列表）
│   └── s_rom.mif         #   ROM 初始化数据（步进电机细分查找表，源文件）
├── test/                 # 仿真与调试配置
│   └── stp.stp           #   SignalTap II 逻辑分析仪配置
├── doc/                  # 文档（文件说明.txt、说明.txt）
├── output/               # 编译输出（.sof/.pof/.rpt，可重新生成）
└── module_hierarchy.md   # 模块层级与功能详细文档
```

---

## 4. 核心工作流

### 4.1 指令下发与插补流程（数据接收）

上位机通过 PCIe 下发的运动指令，经以下链路最终转化为电机脉冲：

```
上位机 ──PCIe──▶ PCIe 物理层(RX)
                    └▶ PCIEbot ─▶ rsstinf（Avalon-ST→FIFO 格式转换）
                                     └▶ fifo31（接收缓冲，64 位）
                                           └▶ test_fifo / rxproc / ext_inf
                                                 └▶ fifo33（运动指令缓冲，32 位）
                                                       └▶ sel_assign（模式仲裁）
                                                             └▶ dda（DDA 插补）
                                                                   └▶ interpolation ×4
                                                                         └▶ co_assign ─▶ 脉冲 p1–p8
```

- `clk_2ms` 产生 2 ms 节拍，控制 FIFO 读使能，统一指令读取速率。
- `check` 模块根据 start/stop 信号控制插补 valid 输出，实现启动/停止逻辑。

### 4.2 数据回传流程（数据发送）

FPGA 采集到的位置与状态信息，经事务层打包为 TLP 回传上位机：

```
编码器位置(count_x/y/z/a) ──┐
卡位置(card_count_x/y/z/a) ──┼──▶ txproc（生成 TX TLP / 管理中断）
辅助状态(aux_back) ──────────┘        └▶ PCIEbot ─▶ PCIe 物理层(TX) ──▶ 上位机
```

### 4.3 运动模式仲裁流程

四种运动模式通过多级选择器统一仲裁后进入插补/输出：

```
上位机指令 ─▶ fifo33 ─▶ sel_assign ─▶ dda ─▶ co_assign ─▶ 脉冲输出
                                ▲
        JOG ─▶ jog_sel ────────┤
   手轮(MPG) ─▶ jog_sel ───────┤
       回零 ─▶ zero_sel ───────┘
```

### 4.4 编码器反馈流程

```
编码器 A/B 相 ─▶ filter_encode（滤波/去抖）
                    └▶ encode_pd / encode_pd_a（4 倍频计数）
                          ├▶ count_x/y/z/a ─▶ txproc（绝对位置回传）
                          └▶ delta_x/y/z/a ─▶ txproc（增量回传）
```

### 4.5 回零控制流程

```
szero(回零按钮) ─▶ key_hold(消抖) ─▶ motor_ctrl ─▶ key_gen(消抖)
                                                └▶ state_ctrl(回零状态机)
                                                      └▶ line_rom_ip(S 曲线速度规划)
                                                            └▶ zero_sel ─▶ sel_assign ─▶ 脉冲输出
```

> 回零状态机流程：`IDLE → FAST（快速接近）→ SLOW（慢速）→ LIMIT（限位）→ BACK（回退）→ FAST（重新逼近）→ IDLE`。X/Y 轴回零由 Z 轴完成信号（`z_finished`）触发启动。

### 4.6 手轮（MPG）控制流程

```
手轮 A/B 相 ─▶ filter_encode ─▶ fsm_hw（鉴相/周期测量）
                                      └▶ queue（周期缓存 FIFO）
                                            └▶ puls_hw（X1/X10/X100 倍频）
                                                  └▶ axis_sel（X/Y/Z/A 轴选择）
                                                        └▶ jog_sel ─▶ zero_sel ─▶ sel_assign ─▶ 脉冲输出
```

### 4.7 刀具控制流程

```
辅助控制寄存器(aux_ctl) ─▶ tool_set_ctrl（刀具测量使能）
                         └▶ tool_mag_ctrl（换刀：前进/后退/旋转/松刀）
                                  └▶ aux_fbac（状态收集 → 中断 aux_intrupt）
                                        └▶ txproc ─▶ 上位机
```

---

## 5. 模块功能详解

### 5.1 顶层模块

| 模块 | 文件 | 功能 |
|------|------|------|
| **CNC_CARD** | `rtl/CNC_CARD.v` | 系统顶层，集成全部子模块，协调数据流与控制信号 |

### 5.2 PCIe 接口层（L1）

| 模块 | 文件 | 功能 |
|------|------|------|
| **PCIECORE** | `rtl/PCIECORE.v` | PCIe 核心接口，集成物理/链路/事务层、配置空间与 FIFO 接口 |
| **PCIEbot** | `rtl/PCIEbot.v` | 物理层 + 数据链路层，集成 PCIe 硬核与 PLL |
| **txproc** | `rtl/txproc.v` | 发送事务处理：生成 TX TLP、管理中断、控制运动寄存器 |
| **rxproc** | `rtl/rxproc.v` | 接收事务处理：解析 RX TLP，处理内存读写/IO/配置事务 |
| **rsstinf** | `rtl/rsstinf.v` | Avalon-ST 64 位流 → 96 位 FIFO 格式转换 |
| **cfgspace** | `rtl/cfgspace.v` | PCIe 配置空间读写管理 |
| **PCIe_hard_plus** | `ip/pcie_hard/` | PCIe 硬核（SerDes 物理层 + 数据链路层协议） |
| **altpcierd_reconfig_clk_pll** | `ip/pcie_hard/` | 产生 reconfig_clk 与 tlpclk(100MHz) |

### 5.3 数据缓冲与搬运层（L2）

| 模块 | 文件 | 功能 |
|------|------|------|
| **fifo31** | `ip/fifo/` | PCIe 接收数据缓冲（64 位宽） |
| **fifo33** | `ip/fifo/` | 运动指令缓冲（32 位宽），存储上位机指令 |
| **test_fifo** | `rtl/test_fifo.v` | PCIe FIFO → fifo31 的数据搬运控制 |
| **ext_inf** | `rtl/ext_inf.v` | PCIe 与运动控制间数据交换，控制 fifo33 写入 |

### 5.4 运动控制层（L3）

| 模块 | 文件 | 功能 |
|------|------|------|
| **dda** | `rtl/dda.v` | DDA 插补，将 32 位指令分解为 4 轴插补参数 |
| **interpolation** | `rtl/interpolation.v` | 插补器，基于累加器生成脉冲 |
| **jog** | `rtl/jog.v` | JOG 手动控制，支持 6 档速度（s1–s6） |
| **hand_wheel** | `rtl/hand_wheel.v` | 手轮输入，支持 X1/X10/X100 倍率与轴选择 |
| **motor_ctrl** | `rtl/motor_ctrl.v` | Z 轴回零控制 |
| **motor_ctrl_xy** | `rtl/motor_ctrl_xy.v` | X/Y 轴回零控制 |
| **state_ctrl** | `rtl/state_ctrl.v` | Z 轴回零状态机 |
| **state_ctrl_xy** | `rtl/state_ctrl_xy.v` | X/Y 轴回零状态机 |
| **sel_assign** | `rtl/sel_assign.v` | 运动模式仲裁（DDA / 手动） |
| **jog_sel** | `rtl/jog_sel.v` | 手轮/JOG 选择 |
| **zero_sel** | `rtl/zero_sel.v` | 回零/JOG 选择 |
| **check** | `rtl/check.v` | 运行状态检测，启动/停止逻辑 |
| **clk_2ms** | `rtl/clk_2ms.v` | 2 ms 时钟与 FIFO 读使能 |

### 5.5 编码器与反馈层（L4）

| 模块 | 文件 | 功能 |
|------|------|------|
| **filter_encode** | `rtl/filter_encode.v` | 编码器 A/B 相 RC 滤波与去抖 |
| **encode_pd** | `rtl/encode_pd.v` | X/Y/Z 轴 4 倍频计数，输出 delta 与 count |
| **encode_pd_a** | `rtl/encode_pd_a.v` | A 轴计数，支持正/负方向 |
| **pctocard_count** | `rtl/pctocard_count.v` | DDA 脉冲计数（卡位置），用于回传 |

### 5.6 辅助控制层（L5）

| 模块 | 文件 | 功能 |
|------|------|------|
| **tool_set_ctrl** | `rtl/tool_set_ctrl.v` | 刀具测量控制 |
| **tool_mag_ctrl** | `rtl/tool_mag_ctrl.v` | 换刀机构控制（前进/后退/旋转/松刀） |
| **aux_fbac** | `rtl/aux_fbac.v` | 辅助功能状态反馈与中断产生 |
| **co_assign** | `rtl/co_assign.v` | 轴信号分配（co1–co8，第 8 轴可复用换刀机构） |
| **key_hold** | `rtl/key_hold.v` | set_ref / renew_count 按钮消抖 |
| **key_gen** | `rtl/key_gen.v` | 零位/接近/限位开关消抖 |

---

## 6. 时钟域

| 时钟 | 频率 | 来源 | 用途 |
|------|------|------|------|
| `refclk` | 100 MHz | 外部晶振 | PCIe 参考时钟 |
| `free100m` | 100 MHz | 外部晶振 | 系统自由运行时钟 |
| `tlpclk` | 100 MHz | PCIEbot PLL | PCIe 事务层 / 运动控制主时钟 |
| `clk_40m` | 40 MHz | altpll0 | 回零控制模块 |
| `clk_50m` | 50 MHz | altpll0 | 手轮输入模块 |

---

## 7. 构建与使用

### 7.1 FPGA 工程（Quartus II）

1. 使用 Quartus II 打开 `par/CNC_CARD.qpf`。
2. 确认 `CNC_CARD.qsf` 中器件为 Cyclone IV GX（`EP4CGX75CF23I7`）。
3. 执行全编译（`Processing → Start Compilation`）。
4. 编译产物位于 `output/`：`CNC_CARD.sof`（SRAM 在线配置）、`CNC_CARD.pof`（Flash 烧写）。

> 注意：`par/s_rom.mif` 是 `line_rom_ip` 的初始化源数据，删除将导致编译失败。

### 7.2 Qsys / Nios II 软件

1. 打开 `qsys/hardware/qsys.qsys` 可查看/修改系统架构。
2. 软件工程位于 `qsys/software/`，使用 Nios II SBT / Eclipse 编译 `ssc-io` 应用。

### 7.3 Linux 驱动

```bash
cd drv
make                 # 编译驱动
sudo ./install_driver.sh   # 安装并加载模块
sudo ./remove_driver.sh    # 卸载模块
```

驱动识别 PCIe 设备（Vendor ID `0x1172`，Device ID `0x4258`），注册字符设备 `/dev/cnc_card`，供上位机读写寄存器与收发数据。

---

## 8. 技术指标

| 项目 | 规格 |
|------|------|
| 器件 | Altera Cyclone IV GX，`EP4CGX75CF23I7` |
| 主机接口 | PCIe Gen1 x4，MSI 中断 |
| 运动轴 | 4 轴（X/Y/Z/A），8 路脉冲输出 |
| 运动模式 | DDA 插补 / JOG / 手轮 / 回零 |
| 编码器 | A/B 相 4 倍频，增量 + 绝对位置回传 |
| 辅助功能 | 刀具测量、刀库换刀、辅助反馈中断 |
| 软核 | Nios II + Avalon，EtherCAT 从站（SSC） |
| 驱动 | Linux PCIe 字符设备驱动 |
| 开发工具 | Quartus II / Qsys / Nios II SBT / ModelSim |

---

## 附：模块层级总览

```
CNC_CARD（顶层）
├── PCIECORE（PCIe 接口层）
│   ├── PCIEbot（物理/链路层）
│   │   ├── PCIe_hard_plus（PCIe 硬核）
│   │   └── altpcierd_reconfig_clk_pll（PLL）
│   ├── rsstinf（Avalon-ST→FIFO）
│   ├── txproc / rxproc（事务层收发）
│   └── cfgspace（配置空间）
├── altpll0（系统 PLL）
├── fifo31 / fifo33 / test_fifo / ext_inf（缓冲搬运层）
├── dda ─ interpolation ×4（插补）
├── jog / hand_wheel / jog_sel / zero_sel / sel_assign（手动/仲裁）
├── check / clk_2ms（运行控制）
├── motor_ctrl / motor_ctrl_xy（回零，含 key_gen / state_ctrl / line_rom_ip）
├── tool_set_ctrl / tool_mag_ctrl / aux_fbac / co_assign（刀具控制）
├── filter_encode ×8 / encode_pd ×3 / encode_pd_a / pctocard_count ×4（编码器）
└── key_hold（按钮消抖）
```

---

## English Version

> 完整英文说明见 [README.en.md](README.en.md)。

### Summary

FPGA-based CNC motion control card on Altera **Cyclone IV GX**, connected to the host via **PCIe Gen1 x4**. It implements a five-layer architecture: PCIe interface (L1), data buffering (L2), motion control (L3), encoder feedback (L4), and auxiliary/tool control (L5), supporting 4-axis motion, encoder feedback, MPG, homing, and tool management.

### Core Workflows

1. **Command & interpolation** — host → PCIe RX → `PCIEbot` → `rsstinf` → `fifo31` → `test_fifo`/`rxproc` → `fifo33` → `sel_assign` → `dda` → `interpolation ×4` → `co_assign` → pulses p1–p8.
2. **Data return** — encoder/card position & aux status → `txproc` → `PCIEbot` → PCIe TX → host.
3. **Motion arbitration** — DDA / JOG / MPG / homing selected via `sel_assign`/`jog_sel`/`zero_sel`.
4. **Encoder feedback** — A/B phase → `filter_encode` → `encode_pd` (4× count) → `count`/`delta` → host.
5. **Homing** — `motor_ctrl` → `state_ctrl` (IDLE→FAST→SLOW→LIMIT→BACK) → `line_rom_ip` (S-curve).
6. **MPG** — A/B → `fsm_hw` → `queue` → `puls_hw` (X1/X10/X100) → `axis_sel`.
7. **Tool control** — `tool_set_ctrl` / `tool_mag_ctrl` → `aux_fbac` → interrupt → host.

### Clock Domains

`refclk` 100 MHz (PCIe ref) · `free100m` 100 MHz · `tlpclk` 100 MHz (motion) · `clk_40m` 40 MHz (homing) · `clk_50m` 50 MHz (MPG).
