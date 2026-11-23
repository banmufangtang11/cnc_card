/*
* This source file is part of the EtherCAT Slave Stack Code licensed by Beckhoff Automation GmbH & Co KG, 33415 Verl, Germany.
* The corresponding license agreement applies. This hint shall not be removed.
*/

/**
\file SSC-Device.c
\brief Implementation
        应用层：由 STM32 版移植到 Nios II
        - 输出过程数据（0x7000.OutputData）→ DDA PIO
        - 输入过程数据（0x6000.InputData）回填从站 AL 状态

\version 1.0.0.11 (Nios II 移植版)
*/


/*-----------------------------------------------------------------------------------------
------
------    Includes
------
-----------------------------------------------------------------------------------------*/
#include "ecat_def.h"

#include "applInterface.h"

#define _SSC_DEVICE_ 1
#include "SSC-Device.h"
#undef _SSC_DEVICE_

#include "ecatslv.h"                    /* nAlStatus 等协议栈全局变量 */

/* Nios II / Qsys 平台头文件 */
#include "system.h"
#include "io.h"
#include "altera_avalon_pio_regs.h"

/*--------------------------------------------------------------------------------------
------
------    local types and defines
------
--------------------------------------------------------------------------------------*/

/*-----------------------------------------------------------------------------------------
------
------    local variables and constants
------
-----------------------------------------------------------------------------------------*/

/*-----------------------------------------------------------------------------------------
------
------    application specific functions
------
-----------------------------------------------------------------------------------------*/

/*-----------------------------------------------------------------------------------------
------
------    generic functions
------
-----------------------------------------------------------------------------------------*/

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \brief    主站应答错误状态时调用（本应用无处理）
*/
void    APPL_AckErrorInd(UINT16 stateTrans)
{
    (void)stateTrans;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \return     AL Status Code

 \brief     INIT→PREOP 状态转换时启动邮箱处理
*/
UINT16 APPL_StartMailboxHandler(void)
{
    return ALSTATUSCODE_NOERROR;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \return     0

 \brief     PREOP→INIT 状态转换时停止邮箱处理
*/
UINT16 APPL_StopMailboxHandler(void)
{
    return ALSTATUSCODE_NOERROR;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \param     pIntMask    AL 事件屏蔽寄存器(0x204)指针
 \return    AL Status Code

 \brief     PREOP→SAFEOP 状态转换时启动输入处理
*/
UINT16 APPL_StartInputHandler(UINT16 *pIntMask)
{
    (void)pIntMask;
    return ALSTATUSCODE_NOERROR;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \return     0

 \brief     SAFEOP→PREOP 状态转换时停止输入处理
*/
UINT16 APPL_StopInputHandler(void)
{
    return ALSTATUSCODE_NOERROR;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \return    AL Status Code

 \brief     SAFEOP→OP 状态转换时启动输出处理
*/
UINT16 APPL_StartOutputHandler(void)
{
    return ALSTATUSCODE_NOERROR;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
 \return     0

 \brief     OP→SAFEOP 状态转换时停止输出处理
*/
UINT16 APPL_StopOutputHandler(void)
{
    return ALSTATUSCODE_NOERROR;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
\return     0(ALSTATUSCODE_NOERROR), NOERROR_INWORK
\param      pInputSize  保存输入过程数据长度
\param      pOutputSize 保存输出过程数据长度

\brief     根据 SM-PDO 分配（0x1C12/0x1C13）与 PDO 映射（0x1600/0x1A00）计算过程数据长度
*/
UINT16 APPL_GenerateMapping(UINT16 *pInputSize,UINT16 *pOutputSize)
{
    UINT16 result = ALSTATUSCODE_NOERROR;
    UINT16 InputSize = 0;
    UINT16 OutputSize = 0;

#if COE_SUPPORTED
    UINT16 PDOAssignEntryCnt = 0;
    OBJCONST TOBJECT OBJMEM * pPDO = NULL;
    UINT16 PDOSubindex0 = 0;
    UINT32 *pPDOEntry = NULL;
    UINT16 PDOEntryCnt = 0;

#if MAX_PD_OUTPUT_SIZE > 0
    /* 扫描对象 0x1C12 RXPDO 分配 */
    for(PDOAssignEntryCnt = 0; PDOAssignEntryCnt < sRxPDOassign.u16SubIndex0; PDOAssignEntryCnt++)
    {
        pPDO = OBJ_GetObjectHandle(sRxPDOassign.aEntries[PDOAssignEntryCnt]);
        if(pPDO != NULL)
        {
            PDOSubindex0 = *((UINT16 *)pPDO->pVarPtr);
            for(PDOEntryCnt = 0; PDOEntryCnt < PDOSubindex0; PDOEntryCnt++)
            {
                pPDOEntry = (UINT32 *)((UINT16 *)pPDO->pVarPtr + (OBJ_GetEntryOffset((PDOEntryCnt+1),pPDO)>>3)/2);    //goto PDO entry
                /* 按映射条目累加输出长度 */
                OutputSize += (UINT16) ((*pPDOEntry) & 0xFF);
            }
        }
        else
        {
            /* 分配的 PDO 在对象字典中不存在，返回无效映射 */
            OutputSize = 0;
            result = ALSTATUSCODE_INVALIDOUTPUTMAPPING;
            break;
        }
    }

    OutputSize = (OutputSize + 7) >> 3;
#endif

#if MAX_PD_INPUT_SIZE > 0
    if(result == 0)
    {
        /* 扫描对象 0x1C13 TXPDO 分配 */
        for(PDOAssignEntryCnt = 0; PDOAssignEntryCnt < sTxPDOassign.u16SubIndex0; PDOAssignEntryCnt++)
        {
            pPDO = OBJ_GetObjectHandle(sTxPDOassign.aEntries[PDOAssignEntryCnt]);
            if(pPDO != NULL)
            {
                PDOSubindex0 = *((UINT16 *)pPDO->pVarPtr);
                for(PDOEntryCnt = 0; PDOEntryCnt < PDOSubindex0; PDOEntryCnt++)
                {
                    pPDOEntry = (UINT32 *)((UINT16 *)pPDO->pVarPtr + (OBJ_GetEntryOffset((PDOEntryCnt+1),pPDO)>>3)/2);    //goto PDO entry
                    /* 按映射条目累加输入长度 */
                    InputSize += (UINT16) ((*pPDOEntry) & 0xFF);
                }
            }
            else
            {
                /* 分配的 PDO 在对象字典中不存在，返回无效映射 */
                InputSize = 0;
                result = ALSTATUSCODE_INVALIDINPUTMAPPING;
                break;
            }
        }
    }
    InputSize = (InputSize + 7) >> 3;
#endif

#else
#if _WIN32
   #pragma message ("Warning: Define 'InputSize' and 'OutputSize'.")
#else
    #warning "Define 'InputSize' and 'OutputSize'."
#endif
#endif

    *pInputSize = InputSize;
    *pOutputSize = OutputSize;
    return result;
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
\param      pData  输入过程数据指针

\brief      把本地输入过程数据拷贝到 ESC 内存（微控制器 -> ESC -> 主站）
*/
void APPL_InputMapping(UINT16* pData)
{
    MEMCPY(pData, &(INPUTS0x6000.InputData), SIZEOF(INPUTS0x6000.InputData));
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
\param      pData  输出过程数据指针

\brief      把 ESC 内存中的输出过程数据拷贝到本地（主站 -> ESC -> 微控制器）
*/
void APPL_OutputMapping(UINT16* pData)
{
    MEMCPY(&(OUTPUTS0x7000.OutputData), pData, SIZEOF(OUTPUTS0x7000.OutputData));
}

/////////////////////////////////////////////////////////////////////////////////////////
/**
\brief      从同步 ISR 或主循环（FreeRun）中调用：应用层处理
*/
void APPL_Application(void)
{
    /* 输出过程数据（主站下发）→ DDA PIO，驱动 FPGA 运动模块 */
    IOWR_ALTERA_AVALON_PIO_DATA(PIO_DDA_BASE, OUTPUTS0x7000.OutputData);

    /* 如需 DDA 模块锁存数据，可在此产生 PIO_START 脉冲（与原工程旧代码一致，默认关闭） */
    /* IOWR_ALTERA_AVALON_PIO_DATA(PIO_START_BASE, 0); */
    /* IOWR_ALTERA_AVALON_PIO_DATA(PIO_START_BASE, 1); */
    /* IOWR_ALTERA_AVALON_PIO_DATA(PIO_START_BASE, 0); */

    /* 输入过程数据回填从站 AL 状态（主站侧可观察从站状态） */
    INPUTS0x6000.InputData = (UINT32)nAlStatus;
}

#if EXPLICIT_DEVICE_ID
/////////////////////////////////////////////////////////////////////////////////////////
/**
 \return    显式设备 ID

 \brief     计算显式设备 ID（本工程未使能 EXPLICIT_DEVICE_ID）
*/
UINT16 APPL_GetDeviceID()
{
    return 0x5;
}
#endif



#if USE_DEFAULT_MAIN
/////////////////////////////////////////////////////////////////////////////////////////
/**
 \brief    主函数：初始化硬件与 EtherCAT 从站栈，循环执行主循环
*/
void escMain(void)
{
    /* 初始化硬件与 EtherCAT 从站控制器 */
    HW_Init();

    MainInit();

    bRunApplication = TRUE;

    do
    {
        MainLoop();

    } while (bRunApplication == TRUE);

    HW_Release();
}
#endif //#if USE_DEFAULT_MAIN
/** @} */
