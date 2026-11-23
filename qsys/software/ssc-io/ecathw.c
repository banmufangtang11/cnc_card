/*
 * This source file is part of the EtherCAT Slave Stack Code licensed by Beckhoff Automation GmbH & Co KG, 33415 Verl,
 * Germany. The corresponding license agreement applies. This hint shall not be removed.
 */

/**
\file    ecathw.c
\brief   Nios II 平台（Qsys）EtherCAT 从站硬件访问实现
         由 STM32 版 ecathw.c(el9800hw) 移植：
         - SPI 字节收发沿用本项目旧 main.c 中已验证的 Avalon SPI 寄存器级时序
         - PDI 中断源：pio_esc_irq（ESC IRQ 引脚，下降沿）
         - 1ms 时基：ecat_timer（Avalon 定时器，中断中调用 ECAT_CheckTimer）

\version 5.12 (Nios II 移植版)
*/

/*--------------------------------------------------------------------------------------
------
------    Includes
------
--------------------------------------------------------------------------------------*/
#include "ecat_def.h"

#include "ecatslv.h"

/*remove definition of _ECATHW_ (#ifdef is used in ecathw.h)*/
#define _ECATHW_ 1
#include "ecathw.h"
#undef _ECATHW_

#include "ecatappl.h"

/*--------------------------------------------------------------------------------------
------
------    internal Types and Defines
------
--------------------------------------------------------------------------------------*/

typedef union {
    unsigned short Word;
    unsigned char Byte[2];
} UBYTETOWORD;

typedef union {
    UINT8 Byte[2];
    UINT16 Word;
} UALEVENT;

/*-----------------------------------------------------------------------------------------
------
------    SPI defines/macros
------
------    Avalon SPI 核（Qsys: spi）行为：写 TXDATA 自动拉低 SS_n 并完成一次字节移位，
------    连续写 TXDATA 时 SS_n 保持有效；写 CONTROL=0（SSO=0）拉高 SS_n 结束访问。
------    （与旧 main.c 中已验证的时序一致）
-----------------------------------------------------------------------------------------*/
#define SELECT_SPI                          /* 写 TXDATA 时 CS 自动有效 */
#define DESELECT_SPI  IOWR_ALTERA_AVALON_SPI_CONTROL(SPI_BASE, 0)  /* SSO=0，CS 拉高 */

/*-----------------------------------------------------------------------------------------
------
------    Global Interrupt setting
------    全局中断开关（主循环中保护逐字节 SPI 访问，防止 PDI 中断打断传输）
-----------------------------------------------------------------------------------------*/
#define DISABLE_GLOBAL_INT __asm__ __volatile__("wrctl status, r0")   /* PIE=0，关中断 */
#define ENABLE_GLOBAL_INT  __asm__ __volatile__("wrctl status, r1")   /* PIE=1，开中断 */

#define DISABLE_AL_EVENT_INT DISABLE_GLOBAL_INT
#define ENABLE_AL_EVENT_INT  ENABLE_GLOBAL_INT

/*-----------------------------------------------------------------------------------------
------
------    ESC Interrupt（pio_esc_irq）
-----------------------------------------------------------------------------------------*/
#define ACK_ESC_INT IOWR_ALTERA_AVALON_PIO_EDGE_CAP(PIO_ESC_IRQ_BASE, 0x1)   /* 清边沿捕获 */

/*-----------------------------------------------------------------------------------------
------
------    SYNC0 Interrupt（pio_sync0，DC 同步）
-----------------------------------------------------------------------------------------*/
#define ACK_SYNC0_INT IOWR_ALTERA_AVALON_PIO_EDGE_CAP(PIO_SYNC0_BASE, 0x1)   /* 清边沿捕获 */

/*-----------------------------------------------------------------------------------------
------
------    SYNC1 Interrupt（pio_sync1，DC 同步）
-----------------------------------------------------------------------------------------*/
#define ACK_SYNC1_INT IOWR_ALTERA_AVALON_PIO_EDGE_CAP(PIO_SYNC1_BASE, 0x1)   /* 清边沿捕获 */

/*-----------------------------------------------------------------------------------------
------
------    Hardware timer（ecat_timer，1ms 周期中断）
-----------------------------------------------------------------------------------------*/
#define ECAT_TIMER_ACK_INT IOWR_ALTERA_AVALON_TIMER_STATUS(ECAT_TIMER_BASE, ALTERA_AVALON_TIMER_STATUS_TO_MSK)

/*--------------------------------------------------------------------------------------
------
------    internal Variables
------
--------------------------------------------------------------------------------------*/
UALEVENT EscALEvent; /* AL Event 寄存器(0x220)内容，每次 ESC 访问时更新 */

/*--------------------------------------------------------------------------------------
------
------    forward declarations
------
--------------------------------------------------------------------------------------*/
void EscIsr(void *context);    /* PDI 中断服务程序（定义于本文件末尾） */
void Sync0Isr(void *context);  /* SYNC0 中断服务程序（定义于本文件末尾） */
void Sync1Isr(void *context);  /* SYNC1 中断服务程序（定义于本文件末尾） */
void TimerIsr(void *context);  /* 1ms 定时器中断服务程序（定义于本文件末尾） */

/*--------------------------------------------------------------------------------------
------
------    internal functions
------
--------------------------------------------------------------------------------------*/
static void Nop(void)
{
    volatile int i;
    for (i = 0; i < 10; i++)
    {
    }
}

/**
 \brief 单字节 SPI 收发（8 位全双工移位）
 \param MosiByte 主机发送字节
 \return 从机返回字节
*/
static UINT8 RxTxSpiData(UINT8 MosiByte)
{
    VARVOLATILE UINT8 MisoByte = 0;
    alt_u32 status;
    int timeout;

    /* 丢弃上一次残留的接收数据 */
    status = IORD_ALTERA_AVALON_SPI_STATUS(SPI_BASE);
    if (status & ALTERA_AVALON_SPI_STATUS_RRDY_MSK)
    {
        (void)IORD_ALTERA_AVALON_SPI_RXDATA(SPI_BASE);
    }

    /* 等待发送就绪并启动一次字节移位（CS 自动拉低） */
    timeout = 0;
    do
    {
        status = IORD_ALTERA_AVALON_SPI_STATUS(SPI_BASE);
    } while (!(status & ALTERA_AVALON_SPI_STATUS_TRDY_MSK) && (++timeout < 10000));
    IOWR_ALTERA_AVALON_SPI_TXDATA(SPI_BASE, MosiByte);

    /* 等待接收就绪 */
    timeout = 0;
    do
    {
        status = IORD_ALTERA_AVALON_SPI_STATUS(SPI_BASE);
    } while (!(status & ALTERA_AVALON_SPI_STATUS_RRDY_MSK) && (++timeout < 10000));

    MisoByte = (UINT8)IORD_ALTERA_AVALON_SPI_RXDATA(SPI_BASE);
    return MisoByte;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \param Address     EtherCAT ASIC 地址（上限 0x1FFF）
 \param Command    ESC_WR 写访问；ESC_RD 读访问

 \brief 通过 SPI 对 EtherCAT ASIC 寻址（发送 2 字节 地址<<3|命令），
        前两字节的从机返回数据为 AL_Event 寄存器内容，存入全局 EscALEvent
*/
static void AddressingEsc(UINT16 Address, UINT8 Command)
{
    VARVOLATILE UBYTETOWORD tmp;
    tmp.Word = (Address << 3) | Command;

    /* select the SPI */
    SELECT_SPI;

    /* 发送地址/命令两字节，同时接收 AL Event 两字节 */
    EscALEvent.Byte[0] = RxTxSpiData(tmp.Byte[1]);
    EscALEvent.Byte[1] = RxTxSpiData(tmp.Byte[0]);
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \brief 不带寻址地读取 AL Event 寄存器（0x220）
*/
static void GetInterruptRegister(void)
{
#if AL_EVENT_ENABLED
    DISABLE_GLOBAL_INT;
#endif

    SELECT_SPI;

    HW_EscReadIsr((MEM_ADDR *)&EscALEvent.Word, 0x220, 2);

    DESELECT_SPI;
#if AL_EVENT_ENABLED
    ENABLE_GLOBAL_INT;
#endif
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \brief 中断服务程序版本：不带寻址地读取 AL Event 寄存器（0x220）
*/
static void ISR_GetInterruptRegister(void)
{
    /* 先取消片选，打断主循环中可能正在进行的 SPI 传输 */
    DESELECT_SPI;

    SELECT_SPI;

    HW_EscReadIsr((MEM_ADDR *)&EscALEvent.Word, 0x220, 2);

    DESELECT_SPI;
}

/*--------------------------------------------------------------------------------------
------
------    exported hardware access functions
------
--------------------------------------------------------------------------------------*/

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \return     0 初始化成功

 \brief    PDI（SPI 通路）与主机控制器外设初始化：
           SPI 读写自检、PDI 中断注册、1ms 定时器注册
*/
UINT8 HW_Init(void)
{
    UINT32 intMask;

    /* SPI 通路简单读写测试（写读 AL 事件屏蔽寄存器 0x204） */
    do
    {
        intMask = 0x93;
        HW_EscWriteDWord(intMask, ESC_AL_EVENTMASK_OFFSET);
        intMask = 0;
        HW_EscReadDWord(intMask, ESC_AL_EVENTMASK_OFFSET);
    } while (intMask != 0x93);

    intMask = 0x00;
    HW_EscWriteDWord(intMask, ESC_AL_EVENTMASK_OFFSET);

    /* 注册 PDI 中断：pio_esc_irq（ESC IRQ 引脚，下降沿）→ EscIsr → PDI_Isr */
    IOWR_ALTERA_AVALON_PIO_IRQ_MASK(PIO_ESC_IRQ_BASE, 0x0);     /* 先屏蔽中断 */
    IOWR_ALTERA_AVALON_PIO_EDGE_CAP(PIO_ESC_IRQ_BASE, 0x1);    /* 清边沿捕获标志 */
    alt_ic_isr_register(PIO_ESC_IRQ_IRQ_INTERRUPT_CONTROLLER_ID,
                        PIO_ESC_IRQ_IRQ,
                        EscIsr,
                        NULL,
                        NULL);
    ENABLE_ESC_INT();

    /* 注册 SYNC0 中断：pio_sync0（ESC SYNC0 引脚，下降沿，DC 同步）→ Sync0Isr → Sync0_Isr */
    IOWR_ALTERA_AVALON_PIO_IRQ_MASK(PIO_SYNC0_BASE, 0x0);      /* 先屏蔽中断 */
    IOWR_ALTERA_AVALON_PIO_EDGE_CAP(PIO_SYNC0_BASE, 0x1);     /* 清边沿捕获标志 */
    alt_ic_isr_register(PIO_SYNC0_IRQ_INTERRUPT_CONTROLLER_ID,
                        PIO_SYNC0_IRQ,
                        Sync0Isr,
                        NULL,
                        NULL);
    ENABLE_SYNC0_INT();

    /* 注册 SYNC1 中断：pio_sync1（ESC SYNC1 引脚，下降沿，DC 同步）→ Sync1Isr → Sync1_Isr */
    IOWR_ALTERA_AVALON_PIO_IRQ_MASK(PIO_SYNC1_BASE, 0x0);      /* 先屏蔽中断 */
    IOWR_ALTERA_AVALON_PIO_EDGE_CAP(PIO_SYNC1_BASE, 0x1);     /* 清边沿捕获标志 */
    alt_ic_isr_register(PIO_SYNC1_IRQ_INTERRUPT_CONTROLLER_ID,
                        PIO_SYNC1_IRQ,
                        Sync1Isr,
                        NULL,
                        NULL);
    ENABLE_SYNC1_INT();

    /* 注册 1ms 定时器中断：ecat_timer → TimerIsr → ECAT_CheckTimer */
    alt_ic_isr_register(ECAT_TIMER_IRQ_INTERRUPT_CONTROLLER_ID,
                        ECAT_TIMER_IRQ,
                        TimerIsr,
                        NULL,
                        NULL);
    IOWR_ALTERA_AVALON_TIMER_PERIODL(ECAT_TIMER_BASE, 100000);  /* 100MHz / 100000 = 1ms */
    IOWR_ALTERA_AVALON_TIMER_PERIODH(ECAT_TIMER_BASE, 0);
    IOWR_ALTERA_AVALON_TIMER_CONTROL(ECAT_TIMER_BASE,
                                     ALTERA_AVALON_TIMER_CONTROL_ITO_MSK |
                                     ALTERA_AVALON_TIMER_CONTROL_CONT_MSK |
                                     ALTERA_AVALON_TIMER_CONTROL_START_MSK);

    return 0;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \brief    当示例应用停止时释放硬件资源（本平台无资源可释放）
*/
void HW_Release(void)
{
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \return    ALEvent 寄存器（0x220）前两个字节

 \brief    获取当前 ALEvent 寄存器内容
*/
UINT16 HW_GetALEventRegister(void)
{
    GetInterruptRegister();
    return EscALEvent.Word;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \return    ALEvent 寄存器（0x220）前两个字节

 \brief    中断服务程序版本：获取当前 ALEvent 寄存器内容
*/
UINT16 HW_GetALEventRegister_Isr(void)
{
    ISR_GetInterruptRegister();
    return EscALEvent.Word;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \param pData     数据存储的内存地址指针
 \param Address   ESC 地址
 \param Len       读取长度（字节）

 \brief    从 ESC 读取数据（主循环版本：逐字节寻址+读，每字节间允许被中断打断）
*/
void HW_EscRead(MEM_ADDR *pData, UINT16 Address, UINT16 Len)
{
    UINT16 i = Len;
    UINT8 *pTmpData = (UINT8 *)pData;

    /* 逐字节读，片选不断开关；读各字节期间允许中断 */
    while (i-- > 0)
    {
        DISABLE_GLOBAL_INT;

        /* 地址寻址 + 不带状态字读 */
        AddressingEsc(Address, ESC_RD);

        /* 单字节读时 MOSI 必须为全 F */
        *pTmpData = RxTxSpiData(0xFF);

        pTmpData++;

        /* 字节间延时（250ns @ 高频 SPI；本平台 15MHz 亦保留） */
        Nop();

        DESELECT_SPI;

        ENABLE_GLOBAL_INT;

        /* next address */
        Address++;
    }
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \param pData     数据存储的内存地址指针
 \param Address   ESC 地址
 \param Len       读取长度（字节）

 \brief    中断服务程序版本：从 ESC 读取数据（单次寻址后连续读，读完才释放片选）
*/
void HW_EscReadIsr(MEM_ADDR *pData, UINT16 Address, UINT16 Len)
{
    UINT16 i = Len;
    UINT8 data = 0;

    UINT8 *pTmpData = (UINT8 *)pData;

    /* 地址寻址 + 不带状态字读 */
    AddressingEsc(Address, ESC_RD);

    /* 连续读，所有字节读完后片选才恢复 */
    while (i-- > 0)
    {
        if (i == 0)
        {
            /* 读最后一个字节时 MOSI 必须为全 F */
            data = 0xFF;
        }

        *pTmpData = RxTxSpiData(data);

        pTmpData++;
    }

    Nop();

    DESELECT_SPI;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \param pData     待写数据指针
 \param Address   ESC 地址
 \param Len       写入长度（字节）

 \brief    向 ESC 写数据（主循环版本：逐字节寻址+写，每字节间允许被中断打断）
*/
void HW_EscWrite(MEM_ADDR *pData, UINT16 Address, UINT16 Len)
{
    UINT16 i = Len;

    UINT8 *pTmpData = (UINT8 *)pData;

    /* 逐字节写，片选不断开关；写各字节期间允许中断 */
    while (i-- > 0)
    {
        DISABLE_GLOBAL_INT;

        AddressingEsc(Address, ESC_WR);

        RxTxSpiData(*pTmpData);
        pTmpData++;

        /* 字节间延时 */
        Nop();

        DESELECT_SPI;

        ENABLE_GLOBAL_INT;

        /* next address */
        Address++;
    }
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \param pData     待写数据指针
 \param Address   ESC 地址
 \param Len       写入长度（字节）

 \brief    中断服务程序版本：向 ESC 写数据（单次寻址后连续写，写完才释放片选）
*/
void HW_EscWriteIsr(MEM_ADDR *pData, UINT16 Address, UINT16 Len)
{
    UINT16 i = Len;
    VARVOLATILE UINT16 dummy;
    UINT8 *pTmpData = (UINT8 *)pData;

    /* 地址寻址 + 不带状态字写 */
    AddressingEsc(Address, ESC_WR);
    /* 连续写，所有字节写完后片选才恢复 */
    while (i-- > 0)
    {
        dummy = RxTxSpiData(*pTmpData);
        (void)dummy;
        pTmpData++;
    }

    Nop();

    DESELECT_SPI;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \brief    PDI 中断服务程序（ESC IRQ 引脚下降沿触发）
*/
void EscIsr(void *context)
{
    (void)context;

    PDI_Isr();

    /* 清 PIO 边沿捕获标志 */
    ACK_ESC_INT;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \brief    SYNC0 中断服务程序（ESC SYNC0 引脚下降沿触发，DC 同步）
*/
void Sync0Isr(void *context)
{
    (void)context;

    Sync0_Isr();

    /* 清 PIO 边沿捕获标志 */
    ACK_SYNC0_INT;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \brief    SYNC1 中断服务程序（ESC SYNC1 引脚下降沿触发，DC 同步）
*/
void Sync1Isr(void *context)
{
    (void)context;

    Sync1_Isr();

    /* 清 PIO 边沿捕获标志 */
    ACK_SYNC1_INT;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \brief    1ms 定时器中断服务程序
*/
void TimerIsr(void *context)
{
    (void)context;

    ECAT_CheckTimer();

    /* 清定时器中断标志 */
    ECAT_TIMER_ACK_INT;
}

/* @} */
