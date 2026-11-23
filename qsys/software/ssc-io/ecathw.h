/*
 * This source file is part of the EtherCAT Slave Stack Code licensed by Beckhoff Automation GmbH & Co KG, 33415 Verl,
 * Germany. The corresponding license agreement applies. This hint shall not be removed.
 */

/**
\file ecathw.h
\brief Nios II 平台（Qsys）EtherCAT 从站硬件访问层
       SPI 访问 EtherCAT 从站控制芯片（ESC），由 STM32 版 ecathw.h(el9800hw) 移植

\version 5.12 (Nios II 移植版)
 */

#ifndef _ECATHW_H_
#define _ECATHW_H_

/*-----------------------------------------------------------------------------------------
------
------    Includes
------
-----------------------------------------------------------------------------------------*/
#include "esc.h"
#include "ecat_def.h"

/* Nios II / Qsys 平台头文件 */
#include "system.h"                     /* 硬件信息（外设基地址/中断号） */
#include "alt_types.h"                  /* Altera 宏定义数据类型 */
#include "sys/alt_irq.h"                /* 中断服务函数相关配置 */
#include "io.h"                         /* IORD/IOWR 宏 */
#include "altera_avalon_spi_regs.h"     /* Avalon SPI 寄存器访问 */
#include "altera_avalon_pio_regs.h"     /* Avalon PIO 寄存器访问 */
#include "altera_avalon_timer_regs.h"   /* Avalon 定时器寄存器访问 */

/*-----------------------------------------------------------------------------------------
------
------    Defines and Types
------
-----------------------------------------------------------------------------------------*/
#define ESC_RD 0x02 /**< \brief 读访问 ESC（SPI 命令字）*/
#define ESC_WR 0x04 /**< \brief 写访问 ESC（SPI 命令字）*/

/*---------------------------------------------
-    硬件定时器设置（Qsys: ecat_timer）
-----------------------------------------------*/
/* 1ms 周期定时器，100MHz 主频，1 tick = 1ms */
#define ECAT_TIMER_INC_P_MS 1000

/*---------------------------------------------
-    PDI 中断开关（Qsys: pio_esc_irq，ESC IRQ 引脚）
-----------------------------------------------*/
#ifndef DISABLE_ESC_INT
#define DISABLE_ESC_INT() IOWR_ALTERA_AVALON_PIO_IRQ_MASK(PIO_ESC_IRQ_BASE, 0x0) /* PDI 中断源关 */
#endif
#ifndef ENABLE_ESC_INT
#define ENABLE_ESC_INT()  IOWR_ALTERA_AVALON_PIO_IRQ_MASK(PIO_ESC_IRQ_BASE, 0x1) /* PDI 中断源开 */
#endif

/*---------------------------------------------
-    SYNC0 中断开关（Qsys: pio_sync0，ESC SYNC0 引脚，DC 同步）
-----------------------------------------------*/
#ifndef DISABLE_SYNC0_INT
#define DISABLE_SYNC0_INT() IOWR_ALTERA_AVALON_PIO_IRQ_MASK(PIO_SYNC0_BASE, 0x0) /* SYNC0 中断源关 */
#endif
#ifndef ENABLE_SYNC0_INT
#define ENABLE_SYNC0_INT()  IOWR_ALTERA_AVALON_PIO_IRQ_MASK(PIO_SYNC0_BASE, 0x1) /* SYNC0 中断源开 */
#endif

/*---------------------------------------------
-    SYNC1 中断开关（Qsys: pio_sync1，ESC SYNC1 引脚，DC 同步）
-----------------------------------------------*/
#ifndef DISABLE_SYNC1_INT
#define DISABLE_SYNC1_INT() IOWR_ALTERA_AVALON_PIO_IRQ_MASK(PIO_SYNC1_BASE, 0x0) /* SYNC1 中断源关 */
#endif
#ifndef ENABLE_SYNC1_INT
#define ENABLE_SYNC1_INT()  IOWR_ALTERA_AVALON_PIO_IRQ_MASK(PIO_SYNC1_BASE, 0x1) /* SYNC1 中断源开 */
#endif

/*---------------------------------------------
-    定时器计数获取/清空宏
-----------------------------------------------*/
#ifndef HW_GetTimer
#define HW_GetTimer() IORD_ALTERA_AVALON_TIMER_SNAPL(ECAT_TIMER_BASE)
#endif
#ifndef HW_ClearTimer
#define HW_ClearTimer() IOWR_ALTERA_AVALON_TIMER_STATUS(ECAT_TIMER_BASE, ALTERA_AVALON_TIMER_STATUS_TO_MSK)
#endif

/*---------------------------------------------
-    ESC 读/写封装宏
-----------------------------------------------*/
#define HW_EscReadWord(WordValue, Address)       HW_EscRead(((MEM_ADDR *)&(WordValue)), ((UINT16)(Address)), 2)
#define HW_EscReadDWord(DWordValue, Address)     HW_EscRead(((MEM_ADDR *)&(DWordValue)), ((UINT16)(Address)), 4)
#define HW_EscReadMbxMem(pData, Address, Len)    HW_EscRead(((MEM_ADDR *)(pData)), ((UINT16)(Address)), (Len))

#define HW_EscReadWordIsr(WordValue, Address)    HW_EscReadIsr(((MEM_ADDR *)&(WordValue)), ((UINT16)(Address)), 2)
#define HW_EscReadDWordIsr(DWordValue, Address)  HW_EscReadIsr(((MEM_ADDR *)&(DWordValue)), ((UINT16)(Address)), 4)

#define HW_EscWriteWord(WordValue, Address)      HW_EscWrite(((MEM_ADDR *)&(WordValue)), ((UINT16)(Address)), 2)
#define HW_EscWriteDWord(DWordValue, Address)    HW_EscWrite(((MEM_ADDR *)&(DWordValue)), ((UINT16)(Address)), 4)
#define HW_EscWriteMbxMem(pData, Address, Len)   HW_EscWrite(((MEM_ADDR *)(pData)), ((UINT16)(Address)), (Len))

#define HW_EscWriteWordIsr(WordValue, Address)   HW_EscWriteIsr(((MEM_ADDR *)&(WordValue)), ((UINT16)(Address)), 2)
#define HW_EscWriteDWordIsr(DWordValue, Address) HW_EscWriteIsr(((MEM_ADDR *)&(DWordValue)), ((UINT16)(Address)), 4)

#endif //_ECATHW_H_

#if defined(_ECATHW_) && (_ECATHW_ == 1)
#define PROTO
#else
#define PROTO extern
#endif

/*-----------------------------------------------------------------------------------------
------
------    Global functions
------
-----------------------------------------------------------------------------------------*/
PROTO UINT8 HW_Init(void);
PROTO void HW_Release(void);
PROTO UINT16 HW_GetALEventRegister(void);
PROTO UINT16 HW_GetALEventRegister_Isr(void);

PROTO void HW_EscRead(MEM_ADDR *pData, UINT16 Address, UINT16 Len);
PROTO void HW_EscReadIsr(MEM_ADDR *pData, UINT16 Address, UINT16 Len);

PROTO void HW_EscWrite(MEM_ADDR *pData, UINT16 Address, UINT16 Len);
PROTO void HW_EscWriteIsr(MEM_ADDR *pData, UINT16 Address, UINT16 Len);

#undef PROTO
