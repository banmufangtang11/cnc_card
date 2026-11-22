# CNC Motion Control Card — FPGA Design

> A PCIe-based CNC (Computer Numerical Control) motion control card built on **Altera Cyclone IV GX**. It adopts a three-tier architecture — PCIe host interface + FPGA motion control + Nios II soft-core assistance — to deliver 4-axis (X/Y/Z/A) motion control, encoder feedback, MPG (handwheel) input, homing, and tool management.

[中文](README.md) | English version

---

## Table of Contents

- [1. Overview](#1-overview)
- [2. Architecture & Layer Division](#2-architecture--layer-division)
- [3. Directory Structure](#3-directory-structure)
- [4. Core Workflows](#4-core-workflows)
- [5. Module Reference](#5-module-reference)
- [6. Clock Domains](#6-clock-domains)
- [7. Build & Usage](#7-build--usage)
- [8. Specifications](#8-specifications)

---

## 1. Overview

This design is an FPGA-based CNC motion control card that communicates with the host through a **PCIe Gen1 x4** interface. A Linux PCIe character-device driver handles register read/write, interrupt service, and data transfer. The FPGA implements a complete motion-control pipeline: motion commands issued by the host are parsed by the PCIe transaction layer, buffered in FIFOs, and finally converted into pulse trains by DDA interpolators to drive stepper/servo motors for interpolation, JOG, MPG, and homing.

### 1.1 Key Features

- **Interface**: PCIe Gen1 x4, Avalon-ST transaction layer, MSI interrupts
- **Device**: Altera Cyclone IV GX (`EP4CGX75CF23I7`)
- **Axes**: 4 axes (X/Y/Z/A), 8 pulse outputs (p1–p8; axis 8 can be shared with the tool changer)
- **Motion modes**: DDA linear interpolation, JOG, MPG, automatic homing — seamless switching
- **Encoder**: A/B phase 4× counting, incremental (delta) and absolute (count) position feedback
- **Auxiliary**: tool measurement, tool-magazine changer, auxiliary feedback (with interrupt)
- **Soft core**: Nios II processor + Avalon bus, handling EtherCAT slave (SSC) and other peripherals

---

## 2. Architecture & Layer Division

The system is divided top-down into **5 functional layers**, each with a single responsibility and clear boundary:

```
┌──────────────────────────────────────────────────────────────┐
│                       Host (PC / Linux)                      │
│           cnc_card driver (drv/, PCIe char device)           │
└──────────────────────────────┬───────────────────────────────┘
                               │  PCIe Gen1 x4
┌──────────────────────────────▼───────────────────────────────┐
│  L1  PCIe Interface Layer (rtl/PCIECORE.v & submodules)      │
│       Physical/Data-Link → Transaction(TX/RX) → Config → FIFO│
├──────────────────────────────────────────────────────────────┤
│  L2  Buffering & Transfer Layer (fifo31/fifo33/test_fifo/ext_inf)
│       Command buffering, clock-domain crossing, register map  │
├──────────────────────────────────────────────────────────────┤
│  L3  Motion Control Layer (dda/jog/hand_wheel/motor_ctrl/...) │
│       Interpolation, manual control, homing, mode arbitration │
├──────────────────────────────────────────────────────────────┤
│  L4  Encoder & Feedback Layer (filter_encode/encode_pd/...)   │
│       Signal filtering, position counting, card-position fb  │
├──────────────────────────────────────────────────────────────┤
│  L5  Auxiliary Control Layer (tool_* / aux_fbac / co_assign) │
│       Tool measurement, changer, axis assignment, aux fb      │
└──────────────────────────────────────────────────────────────┘
```

| Layer | Name | Core Modules | Responsibility |
|-------|------|--------------|----------------|
| **L1** | PCIe Interface | `PCIECORE`, `PCIEbot`, `txproc`, `rxproc`, `rsstinf`, `cfgspace` | PCIe PHY/data-link/transaction protocol, TLP RX/TX, config space, interrupt |
| **L2** | Buffering & Transfer | `fifo31`, `fifo33`, `test_fifo`, `ext_inf` | Buffer host commands & return data, isolate clock domains |
| **L3** | Motion Control | `dda`, `interpolation`, `jog`, `hand_wheel`, `motor_ctrl`, `motor_ctrl_xy`, `sel_assign`, `jog_sel`, `zero_sel`, `check`, `clk_2ms` | Generate motion pulses; interpolation/manual/homing logic & arbitration |
| **L4** | Encoder & Feedback | `filter_encode`, `encode_pd`, `encode_pd_a`, `pctocard_count` | Encoder filtering, 4× counting, card-position tracking |
| **L5** | Auxiliary Control | `tool_set_ctrl`, `tool_mag_ctrl`, `aux_fbac`, `co_assign`, `key_hold`, `key_gen` | Tool measurement/changer, aux feedback, axis output, debounce |

### 2.1 Nios II Soft-Core Subsystem (`qsys/`)

In addition to the FPGA logic, the system includes a Qsys-generated **Nios II** processor subsystem:

- **Processor**: Nios II (with JTAG debug module, instruction master)
- **Bus**: Avalon MM interconnect, on-chip memory, RAM, JTAG UART, EPCS Flash controller
- **Peripherals**: SPI, EPCS serial Flash, PIO
- **Software**: `qsys/software/ssc-io` is an EtherCAT slave protocol stack (SSC, with `ec_def.h`, `main.c`); `qsys/software/main.c` is a standalone application

---

## 3. Directory Structure

```
cnc_card/
├── rtl/                  # Top-level RTL (Verilog + some VHDL)
│   ├── CNC_CARD.v        #   System top-level module
│   ├── PCIECORE.v        #   PCIe core interface
│   ├── *.v               #   Functional modules (motion/encoder/tool ...)
│   ├── bsf/              #   Block Symbol Files (schematic symbols)
│   └── other/            #   Auxiliary VHDL sources
├── ip/                   # Quartus IP cores
│   ├── fifo/             #   FIFO cores (fifo1/fifo3/fifo31/fifo33/queue)
│   ├── pcie_hard/        #   PCIe hard IP (SerDes, DMA examples)
│   ├── pll/              #   System PLL (altpll0)
│   ├── ram/              #   Dual-port RAM
│   ├── rom/              #   S-curve ROM (line_rom_ip)
│   ├── lpm_counter/      #   LPM counter
│   └── test/             #   Test PLL
├── qsys/                 # Qsys / Nios II soft-core system
│   ├── hardware/         #   Qsys definition & generated files (qsys.qsys, qsys.sopcinfo ...)
│   └── software/         #   Nios II software (ssc-io EtherCAT slave, main.c)
├── drv/                  # Linux PCIe character-device driver
│   ├── src/cnc_card.c    #   Driver implementation
│   ├── inc/              #   Headers (cnc.h, cncdrive_cmd.h)
│   ├── Makefile          #   Build script
│   ├── install_driver.sh #   Install script
│   └── remove_driver.sh  #   Uninstall script
├── par/                  # Quartus project directory
│   ├── CNC_CARD.qpf      #   Quartus project file
│   ├── CNC_CARD.qsf      #   Quartus settings (pins/timing/file list)
│   └── s_rom.mif         #   ROM init data (stepper micro-step LUT; source file)
├── test/                 # Simulation & debug config
│   └── stp.stp           #   SignalTap II logic analyzer config
├── doc/                  # Documentation (文件说明.txt, 说明.txt)
├── output/               # Build outputs (.sof/.pof/.rpt, regenerable)
└── module_hierarchy.md   # Detailed module hierarchy & function doc
```

---

## 4. Core Workflows

### 4.1 Command Dispatch & Interpolation (RX Path)

```
Host ──PCIe──▶ PCIe PHY (RX)
                 └▶ PCIEbot ─▶ rsstinf (Avalon-ST→FIFO conversion)
                                └▶ fifo31 (RX buffer, 64-bit)
                                     └▶ test_fifo / rxproc / ext_inf
                                           └▶ fifo33 (command buffer, 32-bit)
                                                 └▶ sel_assign (arbitration)
                                                       └▶ dda (DDA interpolation)
                                                             └▶ interpolation ×4
                                                                   └▶ co_assign ─▶ pulses p1–p8
```

- `clk_2ms` generates a 2 ms beat to control the FIFO read-enable, unifying the command read rate.
- `check` controls the interpolation `valid` output based on start/stop, implementing run/stop logic.

### 4.2 Data Return (TX Path)

```
Encoder position (count_x/y/z/a) ──┐
Card position (card_count_x/y/z/a) ─┼──▶ txproc (TX TLP / interrupt mgmt)
Aux status (aux_back) ──────────────┘        └▶ PCIEbot ─▶ PCIe PHY (TX) ─▶ Host
```

### 4.3 Motion-Mode Arbitration

```
Host command ─▶ fifo33 ─▶ sel_assign ─▶ dda ─▶ co_assign ─▶ pulse output
                                ▲
        JOG ─▶ jog_sel ────────┤
        MPG ─▶ jog_sel ────────┤
     Homing ─▶ zero_sel ───────┘
```

### 4.4 Encoder Feedback

```
Encoder A/B ─▶ filter_encode (filter/debounce)
                 └▶ encode_pd / encode_pd_a (4× count)
                       ├▶ count_x/y/z/a ─▶ txproc (absolute position)
                       └▶ delta_x/y/z/a ─▶ txproc (incremental)
```

### 4.5 Homing Control

```
szero (home button) ─▶ key_hold (debounce) ─▶ motor_ctrl ─▶ key_gen (debounce)
                                                          └▶ state_ctrl (homing FSM)
                                                                └▶ line_rom_ip (S-curve)
                                                                      └▶ zero_sel ─▶ sel_assign ─▶ pulses
```

> Homing FSM: `IDLE → FAST (approach) → SLOW → LIMIT → BACK → FAST (re-approach) → IDLE`. X/Y homing is triggered by the Z-axis done signal (`z_finished`).

### 4.6 MPG (Handwheel) Control

```
MPG A/B ─▶ filter_encode ─▶ fsm_hw (phase detect / period measure)
                                  └▶ queue (period FIFO)
                                        └▶ puls_hw (X1/X10/X100)
                                              └▶ axis_sel (X/Y/Z/A select)
                                                    └▶ jog_sel ─▶ zero_sel ─▶ sel_assign ─▶ pulses
```

### 4.7 Tool Control

```
aux_ctl register ─▶ tool_set_ctrl (tool measurement enable)
                 └▶ tool_mag_ctrl (changer: fw/bw/rotate/loose)
                          └▶ aux_fbac (status → interrupt aux_intrupt)
                                └▶ txproc ─▶ Host
```

---

## 5. Module Reference

### 5.1 Top Level

| Module | File | Function |
|--------|------|----------|
| **CNC_CARD** | `rtl/CNC_CARD.v` | System top level; integrates all submodules |

### 5.2 PCIe Interface Layer (L1)

| Module | File | Function |
|--------|------|----------|
| **PCIECORE** | `rtl/PCIECORE.v` | PCIe core interface; PHY/data-link/transaction, config space, FIFO |
| **PCIEbot** | `rtl/PCIEbot.v` | PHY + data-link; integrates PCIe hard IP and PLL |
| **txproc** | `rtl/txproc.v` | TX transaction: TX TLP generation, interrupt, motion registers |
| **rxproc** | `rtl/rxproc.v` | RX transaction: parse RX TLP, mem/IO/config transactions |
| **rsstinf** | `rtl/rsstinf.v` | Avalon-ST 64-bit → 96-bit FIFO conversion |
| **cfgspace** | `rtl/cfgspace.v` | PCIe configuration space read/write |
| **PCIe_hard_plus** | `ip/pcie_hard/` | PCIe hard IP (SerDes PHY + data-link protocol) |
| **altpcierd_reconfig_clk_pll** | `ip/pcie_hard/` | Generates reconfig_clk and tlpclk (100 MHz) |

### 5.3 Buffering & Transfer Layer (L2)

| Module | File | Function |
|--------|------|----------|
| **fifo31** | `ip/fifo/` | PCIe RX data buffer (64-bit) |
| **fifo33** | `ip/fifo/` | Motion command buffer (32-bit) |
| **test_fifo** | `rtl/test_fifo.v` | PCIe FIFO → fifo31 data transfer control |
| **ext_inf** | `rtl/ext_inf.v` | PCIe ↔ motion data exchange; controls fifo33 write |

### 5.4 Motion Control Layer (L3)

| Module | File | Function |
|--------|------|----------|
| **dda** | `rtl/dda.v` | DDA interpolation; splits 32-bit command into 4-axis params |
| **interpolation** | `rtl/interpolation.v` | Accumulator-based pulse generator |
| **jog** | `rtl/jog.v` | JOG manual control; 6 speed levels (s1–s6) |
| **hand_wheel** | `rtl/hand_wheel.v` | MPG input; X1/X10/X100 and axis select |
| **motor_ctrl** | `rtl/motor_ctrl.v` | Z-axis homing control |
| **motor_ctrl_xy** | `rtl/motor_ctrl_xy.v` | X/Y-axis homing control |
| **state_ctrl** | `rtl/state_ctrl.v` | Z-axis homing FSM |
| **state_ctrl_xy** | `rtl/state_ctrl_xy.v` | X/Y-axis homing FSM |
| **sel_assign** | `rtl/sel_assign.v` | Motion-mode arbitration (DDA / manual) |
| **jog_sel** | `rtl/jog_sel.v` | MPG / JOG selection |
| **zero_sel** | `rtl/zero_sel.v` | Homing / JOG selection |
| **check** | `rtl/check.v` | Run-state detection; start/stop logic |
| **clk_2ms** | `rtl/clk_2ms.v` | 2 ms clock and FIFO read-enable |

### 5.5 Encoder & Feedback Layer (L4)

| Module | File | Function |
|--------|------|----------|
| **filter_encode** | `rtl/filter_encode.v` | A/B phase RC filter and debounce |
| **encode_pd** | `rtl/encode_pd.v` | X/Y/Z 4× counting; delta + count output |
| **encode_pd_a** | `rtl/encode_pd_a.v` | A-axis counting; signed direction |
| **pctocard_count** | `rtl/pctocard_count.v` | DDA pulse count (card position) for feedback |

### 5.6 Auxiliary Control Layer (L5)

| Module | File | Function |
|--------|------|----------|
| **tool_set_ctrl** | `rtl/tool_set_ctrl.v` | Tool measurement control |
| **tool_mag_ctrl** | `rtl/tool_mag_ctrl.v` | Tool changer (fw/bw/rotate/loose) |
| **aux_fbac** | `rtl/aux_fbac.v` | Aux status feedback and interrupt generation |
| **co_assign** | `rtl/co_assign.v` | Axis assignment (co1–co8; axis 8 reusable by changer) |
| **key_hold** | `rtl/key_hold.v` | set_ref / renew_count button debounce |
| **key_gen** | `rtl/key_gen.v` | Home / proximity / limit switch debounce |

---

## 6. Clock Domains

| Clock | Frequency | Source | Use |
|-------|-----------|--------|-----|
| `refclk` | 100 MHz | External crystal | PCIe reference clock |
| `free100m` | 100 MHz | External crystal | Free-running system clock |
| `tlpclk` | 100 MHz | PCIEbot PLL | PCIe transaction / motion master clock |
| `clk_40m` | 40 MHz | altpll0 | Homing control modules |
| `clk_50m` | 50 MHz | altpll0 | MPG input modules |

---

## 7. Build & Usage

### 7.1 FPGA Project (Quartus II)

1. Open `par/CNC_CARD.qpf` in Quartus II.
2. Verify the device in `CNC_CARD.qsf` is Cyclone IV GX (`EP4CGX75CF23I7`).
3. Run full compilation (`Processing → Start Compilation`).
4. Outputs are in `output/`: `CNC_CARD.sof` (SRAM config), `CNC_CARD.pof` (Flash programming).

> Note: `par/s_rom.mif` is the source init data for `line_rom_ip`; deleting it breaks compilation.

### 7.2 Qsys / Nios II Software

1. Open `qsys/hardware/qsys.qsys` to view/edit the system architecture.
2. Software projects live in `qsys/software/`; build the `ssc-io` app with Nios II SBT / Eclipse.

### 7.3 Linux Driver

```bash
cd drv
make                      # build the driver
sudo ./install_driver.sh  # install & load the module
sudo ./remove_driver.sh   # unload the module
```

The driver probes the PCIe device (Vendor ID `0x1172`, Device ID `0x4258`) and registers a character device `/dev/cnc_card` for host register access and data transfer.

---

## 8. Specifications

| Item | Specification |
|------|---------------|
| Device | Altera Cyclone IV GX, `EP4CGX75CF23I7` |
| Host interface | PCIe Gen1 x4, MSI interrupts |
| Axes | 4 (X/Y/Z/A), 8 pulse outputs |
| Motion modes | DDA interpolation / JOG / MPG / Homing |
| Encoder | A/B phase 4×, incremental + absolute feedback |
| Auxiliary | Tool measurement, magazine changer, aux interrupt |
| Soft core | Nios II + Avalon, EtherCAT slave (SSC) |
| Driver | Linux PCIe character-device driver |
| Toolchain | Quartus II / Qsys / Nios II SBT / ModelSim |

---

## Appendix: Module Hierarchy Overview

```
CNC_CARD (top)
├── PCIECORE (PCIe interface layer)
│   ├── PCIEbot (PHY/data-link)
│   │   ├── PCIe_hard_plus (PCIe hard IP)
│   │   └── altpcierd_reconfig_clk_pll (PLL)
│   ├── rsstinf (Avalon-ST→FIFO)
│   ├── txproc / rxproc (transaction TX/RX)
│   └── cfgspace (config space)
├── altpll0 (system PLL)
├── fifo31 / fifo33 / test_fifo / ext_inf (buffering & transfer)
├── dda ─ interpolation ×4 (interpolation)
├── jog / hand_wheel / jog_sel / zero_sel / sel_assign (manual/arbitration)
├── check / clk_2ms (run control)
├── motor_ctrl / motor_ctrl_xy (homing; key_gen / state_ctrl / line_rom_ip)
├── tool_set_ctrl / tool_mag_ctrl / aux_fbac / co_assign (tool control)
├── filter_encode ×8 / encode_pd ×3 / encode_pd_a / pctocard_count ×4 (encoder)
└── key_hold (button debounce)
```
