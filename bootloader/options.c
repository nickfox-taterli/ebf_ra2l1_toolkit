#include <stdint.h>

/*******************************************************************************
 * 选项设置字节 (OFS0/OFS1)
 * OFS0 保持空白芯片默认值, 关闭 IWDT 和 WDT 上电自动启动.
 * OFS1 选 Type A, HOCOFRQ1 = 100b 对应 48 MHz, 见手册 OFS1 寄存器表.
 * HOCOEN = 1, 复位后由 ra_clock_init() 启动 HOCO, 等稳定再切过去.
 * 换频率时一起核对 ra_clock.h, 分频和 Flash 等待周期.
 ******************************************************************************/
__attribute__((used)) static const uint32_t __attribute__((section(".option_setting_ofs0"))) option_setting_ofs0 = 0xFFFFFFFFu;
__attribute__((used)) static const uint32_t __attribute__((section(".option_setting_ofs1"))) option_setting_ofs1 = 0xFFFFCFE7u;

