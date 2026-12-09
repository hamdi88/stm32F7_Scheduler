/*
 * log_cmds.c
 *
 *  Created on: Oct 12, 2026
 *      Author: hosni
 *
 *  Project terminal commands. Maintenance commands that change the system
 *  (faultclr, reboot) exist in Debug builds only.
 *  Commands with several lines of output print one item per call
 *  (see TpLog_CmdHandler) to stay within the terminal task time budget.
 */


/* Includes ------------------------------------------------------------------*/

#include "log.h"
#include "log_cmds.h"
#include "../scheduler/scheduler.h"
#include "../safety/safety.h"
#include "../ethernet/ethernet.h"

/* Private Macros ------------------------------------------------------------*/


/* Private Types -------------------------------------------------------------*/


/* Private Variables ---------------------------------------------------------*/

//names of the platform fault codes, indexed by code
static const char * const apcLogCmds_FaultName[] =
{
  "NONE", "CPU_TEST", "RAM_TEST", "FLASH_CRC", "CLOCK_HSE", "CLOCK_FREQ",
  "WATCHDOG_RESET", "TASK_ALIVE", "TASK_OVERRUN", "TICK_OVERRUN", "HARDFAULT",
  "MEMMANAGE", "BUSFAULT", "USAGEFAULT", "STACK_OVERFLOW", "NMI", "CONFIG"
};

//next scheduler slot examined by the "tasks" command
static uint16_t u16LogCmds_TaskSlot = 0;

/* Private Function Prototypes -----------------------------------------------*/

static const char *pcLogCmds_FaultName(uint16_t Fu16Code);
static void vLogCmds_PrintFault(uint16_t Fu16Index, const TstSafety_FaultRecord *Fpst_Record);
static uint8_t u8LogCmds_Tasks(const char *Fpc_Args, uint16_t Fu16Call);
static uint8_t u8LogCmds_Faults(const char *Fpc_Args, uint16_t Fu16Call);
static uint8_t u8LogCmds_Eth(const char *Fpc_Args, uint16_t Fu16Call);
#ifdef DEBUG
static uint8_t u8LogCmds_FaultClear(const char *Fpc_Args, uint16_t Fu16Call);
static uint8_t u8LogCmds_Reboot(const char *Fpc_Args, uint16_t Fu16Call);
#endif

/* Public Function Definitions -----------------------------------------------*/

/******************************************************************************/
//function desc: register the project commands in the terminal
//inputs:
//outputs:
/******************************************************************************/
void vLogCmds_Register(void)
{
  (void)s16Log_RegisterCommand("tasks", "scheduler tasks: period, runs, max/budget time", u8LogCmds_Tasks);
  (void)s16Log_RegisterCommand("faults", "safety fault log (most recent first)", u8LogCmds_Faults);
  (void)s16Log_RegisterCommand("eth", "ethernet link, MAC address and counters", u8LogCmds_Eth);
#ifdef DEBUG
  (void)s16Log_RegisterCommand("faultclr", "clear the safety fault log (debug build)", u8LogCmds_FaultClear);
  (void)s16Log_RegisterCommand("reboot", "software reset (debug build)", u8LogCmds_Reboot);
#endif
}

/******************************************************************************/
//function desc: log the reset cause and the faults recorded before this boot
//inputs:
//outputs:
/******************************************************************************/
void vLogCmds_PrintBootInfo(void)
{
  uint32_t u32Cause = u32Safety_GetResetCause();  //RCC->CSR reset flags
  uint16_t u16Count = u16Safety_GetFaultCount();  //records in the fault log
  TstSafety_FaultRecord stRecord;                 //most recent record

  LOG_INFO("reset cause:%s%s%s%s%s%s%s",
           (u32Cause & RCC_CSR_PORRSTF)  ? " POWER-ON" : "",
           (u32Cause & RCC_CSR_BORRSTF)  ? " BROWN-OUT" : "",
           (u32Cause & RCC_CSR_PINRSTF)  ? " PIN" : "",
           (u32Cause & RCC_CSR_SFTRSTF)  ? " SOFTWARE" : "",
           (u32Cause & RCC_CSR_IWDGRSTF) ? " IWDG" : "",
           (u32Cause & RCC_CSR_WWDGRSTF) ? " WWDG" : "",
           (u32Cause & RCC_CSR_LPWRRSTF) ? " LOW-POWER" : "");

  if ((u16Count > 0U) && (0 == s16Safety_GetFault(0, &stRecord)))
    {
      LOG_WARN("%u fault(s) in the log, last: %s (info 0x%08lX) at boot %u, type 'faults'",
               u16Count, pcLogCmds_FaultName(stRecord.u16Code), stRecord.u32Info, stRecord.u16Boot);
    }
}

/* Private Function Definitions ----------------------------------------------*/

//fault code -> name
static const char *pcLogCmds_FaultName(uint16_t Fu16Code)
{
  const char *pcName = "APPLICATION";  //codes >= Du16Safety_FaultAppBase

  if (Fu16Code < (sizeof(apcLogCmds_FaultName) / sizeof(apcLogCmds_FaultName[0])))
    {
      pcName = apcLogCmds_FaultName[Fu16Code];
    }
  else if (Fu16Code < Du16Safety_FaultAppBase)
    {
      pcName = "UNKNOWN";
    }

  return pcName;
}

//one fault record on one or two lines
static void vLogCmds_PrintFault(uint16_t Fu16Index, const TstSafety_FaultRecord *Fpst_Record)
{
  printf("#%u %-14s info 0x%08lX  boot %u  t=%lu ms\n",
         Fu16Index, pcLogCmds_FaultName(Fpst_Record->u16Code), Fpst_Record->u32Info,
         Fpst_Record->u16Boot, Fpst_Record->u32TimeMs);
  if (Fpst_Record->u32Pc != 0U)
    {
      printf("   pc 0x%08lX lr 0x%08lX cfsr 0x%08lX hfsr 0x%08lX addr 0x%08lX\n",
             Fpst_Record->u32Pc, Fpst_Record->u32Lr, Fpst_Record->u32Cfsr,
             Fpst_Record->u32Hfsr, Fpst_Record->u32FaultAddr);
    }
}

//tasks: header on the first call, then one task per call
static uint8_t u8LogCmds_Tasks(const char *Fpc_Args, uint16_t Fu16Call)
{
  const TstSchd_Task *pstTask = NULL;                    //task printed in this call
  uint32_t u32CyclesPerUs = SystemCoreClock / 1000000UL; //cycles in one microsecond

  (void)Fpc_Args;
  if (0U == Fu16Call)
    {
      u16LogCmds_TaskSlot = 0;
      printf("slot  period_ms        runs  max_us  budget_us\n");
      return 1;
    }

  //next used slot
  while ((u16LogCmds_TaskSlot < Du16Schd_TasksMaxNb) && (NULL == pstTask))
    {
      pstTask = pstSchd_GetTask(u16LogCmds_TaskSlot);
      u16LogCmds_TaskSlot++;
    }
  if (NULL == pstTask)
    {
      return 0;  //no more tasks
    }

  printf("%4u  %9lu  %10lu  %6lu  %9lu\n", (unsigned)(u16LogCmds_TaskSlot - 1U),
         pstTask->u32Period * Du16Schd_TickMs, pstTask->u32RunCount,
         pstTask->u32MaxCycles / u32CyclesPerUs, pstTask->u32BudgetCycles / u32CyclesPerUs);

  return 1;
}

//faults: header on the first call, then one record per call
static uint8_t u8LogCmds_Faults(const char *Fpc_Args, uint16_t Fu16Call)
{
  TstSafety_FaultRecord stRecord;  //record printed in this call

  (void)Fpc_Args;
  if (0U == Fu16Call)
    {
      printf("%u fault(s), reset cause 0x%08lX\n", u16Safety_GetFaultCount(), u32Safety_GetResetCause());
      return 1;
    }

  if (0 != s16Safety_GetFault((uint16_t)(Fu16Call - 1U), &stRecord))
    {
      return 0;  //no more records
    }
  vLogCmds_PrintFault((uint16_t)(Fu16Call - 1U), &stRecord);

  return 1;
}

//eth: link state + MAC on the first call, counters on the second
static uint8_t u8LogCmds_Eth(const char *Fpc_Args, uint16_t Fu16Call)
{
  uint8_t au8Mac[Du8Eth_MacAddrLen];  //MAC address
  TstEth_Stats stStats;               //driver counters

  (void)Fpc_Args;
  if (0U == Fu16Call)
    {
      vEth_GetMacAddress(au8Mac);
      printf("link %s %s %s  mac %02X:%02X:%02X:%02X:%02X:%02X\n",
             (ETH_LINK_UP == enEth_GetLinkState()) ? "UP" : "DOWN",
             (ETH_SPEED_100M == enEth_GetSpeed()) ? "100M" : "10M",
             (ETH_DUPLEX_FULL == enEth_GetDuplex()) ? "full" : "half",
             au8Mac[0], au8Mac[1], au8Mac[2], au8Mac[3], au8Mac[4], au8Mac[5]);
      return 1;
    }

  vEth_GetStats(&stStats);
  printf("rx %lu (err %lu, drop %lu, no buf %lu)  tx %lu (err %lu, busy %lu)  crc err %lu\n",
         stStats.u32RxFrames, stStats.u32RxErrors, stStats.u32RxDropped, stStats.u32RxBufUnavail,
         stStats.u32TxFrames, stStats.u32TxErrors, stStats.u32TxBusy, stStats.u32MmcRxCrcErr);

  return 0;
}

#ifdef DEBUG
//faultclr: empty the fault log
static uint8_t u8LogCmds_FaultClear(const char *Fpc_Args, uint16_t Fu16Call)
{
  (void)Fpc_Args;
  (void)Fu16Call;
  vSafety_ClearFaultLog();
  printf("fault log cleared\n");

  return 0;
}

//reboot: software reset
static uint8_t u8LogCmds_Reboot(const char *Fpc_Args, uint16_t Fu16Call)
{
  (void)Fpc_Args;
  (void)Fu16Call;
  NVIC_SystemReset();

  return 0;
}
#endif
