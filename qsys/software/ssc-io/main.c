/*=============================================================
 * EtherCAT 从站协议栈（Beckhoff SSC v5.12）Nios II 主程序
 *
 * 功能：在 Nios II 软核上运行完整 EtherCAT 从站协议栈，
 *       通过 SPI 与 EtherCAT 从站控制芯片（ESC）通信，
 *       支持 CoE 对象字典、SDO、邮箱协议、过程数据（PDO）收发。
 *
 * 移植：由 STM32 工程 EtherCAT_SSC_SPI_IO 移植（F_T）
 *===============================================================*/

#include <stdio.h>

/* SSC 栈入口函数（USE_DEFAULT_MAIN=1，定义于 SSC-Device.c） */
extern void escMain(void);

/*----------------------------------------------------------------
 * 程序入口：由 HAL 的 alt_main 调用
 *----------------------------------------------------------------*/
int main(void)
{
    /* escMain() 内部为无限循环（MainLoop），正常不会返回 */
    escMain();

    return 0;
}
