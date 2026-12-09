/*
 * log.c
 *
 *  Created on: Oct 12, 2026
 *      Author: hosni
 *
 *  newlib retargeting (_write/_read) on USART1, log lines, terminal.
 *  The _write/_read defined here replace the weak ones of syscalls.c.
 *
 *  Timing: newlib-nano printf outputs one character at a time. With an
 *  unbuffered stdout every character would run the whole flush + _write
 *  chain (~2ms for the "help" text, more than a scheduler tick). stdout is
 *  therefore line buffered in a static buffer (one _write per line, no
 *  heap), and long command outputs are printed one item per terminal period.
 */


/* Includes ------------------------------------------------------------------*/

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "log.h"
#include "../uart/uart.h"
#include "../scheduler/scheduler.h"

/* Private Macros ------------------------------------------------------------*/

#define Du8Log_RxChunk            16U    //bytes read from the UART per loop
#define Dc_LogBackspace           '\b'
#define Dc_LogDelete              0x7F   //sent by most terminals for Backspace
#define Dpc_LogPrompt             "> "
#define Ds16Log_NoCmd             (-1)   //no command in progress

#if (Du8Log_UseColors == 1U)
#define Dpc_LogColorReset         "\033[0m"
#else
#define Dpc_LogColorReset         ""
#endif

/* Private Types -------------------------------------------------------------*/

typedef struct
{
  const char *pcName;          //command word
  const char *pcHelp;          //one line description
  TpLog_CmdHandler pHandler;   //function to call
} TstLog_Cmd;

/* Private Variables ---------------------------------------------------------*/

//highest level printed
#ifdef DEBUG
static TenLog_Level enLog_Level = LOG_LEVEL_DEBUG;
#else
static TenLog_Level enLog_Level = LOG_LEVEL_INFO;
#endif

//letter and color printed in front of each level
static const char * const apcLog_LevelTag[] = {"-", "E", "W", "I", "D"};
#if (Du8Log_UseColors == 1U)
static const char * const apcLog_LevelColor[] = {"", "\033[31m", "\033[33m", "", "\033[90m"};
#else
static const char * const apcLog_LevelColor[] = {"", "", "", "", ""};
#endif

//stdout buffer (static: newlib does not allocate it on the heap)
static char acLog_StdoutBuf[Du16Log_StdoutBufSize];

//registered terminal commands
static TstLog_Cmd astLog_Cmd[Du8Log_CmdMax];

//number of registered commands
static uint8_t u8Log_CmdCount = 0;

//command line being typed, kept until the command finishes (holds its arguments)
static char acLog_Input[Du8Log_InputMax];

//number of characters in acLog_Input
static uint8_t u8Log_InputLen = 0;

//1 if the last character was CR (a following LF is ignored, CR LF = one Enter)
static uint8_t u8Log_LastCr = 0;

//index of the command still printing, Ds16Log_NoCmd if none
static int16_t s16Log_ActiveCmd = Ds16Log_NoCmd;

//arguments of the active command (points into acLog_Input)
static const char *pcLog_ActiveArgs = "";

//number of times the active command has been called
static uint16_t u16Log_ActiveCall = 0;

/* Private Function Prototypes -----------------------------------------------*/

static void vLog_Execute(char *Fpc_Line);
static void vLog_RunActive(void);
static void vLog_EndCommand(void);
static uint8_t u8Log_CmdHelp(const char *Fpc_Args, uint16_t Fu16Call);
static uint8_t u8Log_CmdLevel(const char *Fpc_Args, uint16_t Fu16Call);
static uint8_t u8Log_CmdUptime(const char *Fpc_Args, uint16_t Fu16Call);
static uint8_t u8Log_CmdUart(const char *Fpc_Args, uint16_t Fu16Call);

/* Public Function Definitions -----------------------------------------------*/

/******************************************************************************/
//function desc: init the UART, stdio buffering, built-in commands
//inputs:
//outputs: 0 on success, -1 if the UART could not be configured
/******************************************************************************/
int16_t s16Log_Init(void)
{
  int16_t s16Ret = 0;  //result

  if (UART_OK != s16Uart_Init(Du32Log_Baudrate))
    {
      s16Ret = -1;
    }

  //stdout: line buffered, one _write per line; stderr/stdin: unbuffered
  //(stderr is rare and must not be delayed, stdin is read with read())
  setvbuf(stdout, acLog_StdoutBuf, _IOLBF, sizeof(acLog_StdoutBuf));
  setvbuf(stderr, NULL, _IONBF, 0);
  setvbuf(stdin, NULL, _IONBF, 0);

  (void)s16Log_RegisterCommand("help", "list the commands", u8Log_CmdHelp);
  (void)s16Log_RegisterCommand("level", "level [0-4]: show/set log level (0 none .. 4 debug)", u8Log_CmdLevel);
  (void)s16Log_RegisterCommand("uptime", "time since the scheduler started", u8Log_CmdUptime);
  (void)s16Log_RegisterCommand("uart", "UART statistics", u8Log_CmdUart);

  return s16Ret;
}

/******************************************************************************/
//function desc: print one log line if the level is enabled
//inputs: Fen_Level -> message level, Fpc_Format -> printf format
//outputs:
/******************************************************************************/
void vLog_Print(TenLog_Level Fen_Level, const char *Fpc_Format, ...)
{
  char acLine[Du16Log_LineMax];          //formatted line
  va_list stArgs;                        //variable arguments
  uint32_t u32Ms = u32Schd_GetUptimeMs(); //timestamp
  int s32Len;                            //characters written so far
  int s32Add;                            //characters added by vsnprintf

  if ((LOG_LEVEL_NONE == Fen_Level) || (Fen_Level > enLog_Level) || (Fen_Level > LOG_LEVEL_DEBUG))
    {
      return;
    }

  s32Len = snprintf(acLine, sizeof(acLine), "%s[%5lu.%03lu] %s ", apcLog_LevelColor[Fen_Level],
                    u32Ms / 1000UL, u32Ms % 1000UL, apcLog_LevelTag[Fen_Level]);

  va_start(stArgs, Fpc_Format);
  s32Add = vsnprintf(&acLine[s32Len], sizeof(acLine) - (size_t)s32Len, Fpc_Format, stArgs);
  va_end(stArgs);

  //keep room for the color reset and the newline, cut too long lines
  if ((s32Add < 0) || ((size_t)(s32Len + s32Add) > (sizeof(acLine) - sizeof(Dpc_LogColorReset) - 1U)))
    {
      s32Len = (int)(sizeof(acLine) - sizeof(Dpc_LogColorReset) - 1U);
    }
  else
    {
      s32Len += s32Add;
    }
  memcpy(&acLine[s32Len], Dpc_LogColorReset "\n", sizeof(Dpc_LogColorReset) + 1U);
  s32Len += (int)sizeof(Dpc_LogColorReset);

  //text still in the stdout buffer goes out first, then the whole line at once
  (void)fflush(stdout);
  (void)write(STDOUT_FILENO, acLine, (size_t)s32Len);
}

/******************************************************************************/
//function desc: runtime log level
//inputs:
//outputs:
/******************************************************************************/
void vLog_SetLevel(TenLog_Level Fen_Level)
{
  if (Fen_Level <= LOG_LEVEL_DEBUG)
    {
      enLog_Level = Fen_Level;
    }
}

TenLog_Level enLog_GetLevel(void)
{
  return enLog_Level;
}

/******************************************************************************/
//function desc: add a terminal command
//inputs:
//outputs: 0 on success, -1 on error
/******************************************************************************/
int16_t s16Log_RegisterCommand(const char *Fpc_Name, const char *Fpc_Help, TpLog_CmdHandler Fp_Handler)
{
  int16_t s16Ret = -1;  //result

  if ((Fpc_Name != NULL) && (Fpc_Help != NULL) && (Fp_Handler != NULL) && (u8Log_CmdCount < Du8Log_CmdMax))
    {
      astLog_Cmd[u8Log_CmdCount].pcName = Fpc_Name;
      astLog_Cmd[u8Log_CmdCount].pcHelp = Fpc_Help;
      astLog_Cmd[u8Log_CmdCount].pHandler = Fp_Handler;
      u8Log_CmdCount++;
      s16Ret = 0;
    }

  return s16Ret;
}

/******************************************************************************/
//function desc: terminal input: echo, backspace, Enter runs the command.
//               While a command is still printing, the input is not read
//               (it waits in the UART RX buffer) and the command is called
//               again once the UART has room for its next piece.
//inputs:
//outputs:
/******************************************************************************/
void vLog_TerminalTask(void)
{
  char acRx[Du8Log_RxChunk];  //bytes received in this call
  int s32Count;               //number of bytes received
  int s32Index;               //byte index
  char cChar;                 //byte being processed

  if (Ds16Log_NoCmd != s16Log_ActiveCmd)
    {
      vLog_RunActive();
      return;
    }

  s32Count = read(STDIN_FILENO, acRx, sizeof(acRx));  //goes through _read
  for (s32Index = 0; s32Index < s32Count; s32Index++)
    {
      cChar = acRx[s32Index];

      if (('\r' == cChar) || ('\n' == cChar))
        {
          if (('\n' == cChar) && u8Log_LastCr)
            {
              u8Log_LastCr = 0;  //LF of a CR LF pair
              continue;
            }
          u8Log_LastCr = ('\r' == cChar) ? 1U : 0U;

          printf("\n");
          acLog_Input[u8Log_InputLen] = '\0';
          vLog_Execute(acLog_Input);
          //bytes after Enter in this chunk are dropped: one command at a time
          break;
        }
      else if ((Dc_LogBackspace == cChar) || (Dc_LogDelete == cChar))
        {
          u8Log_LastCr = 0;
          if (u8Log_InputLen > 0U)
            {
              u8Log_InputLen--;
              (void)write(STDOUT_FILENO, "\b \b", 3);  //erase the character on the terminal
            }
        }
      else if ((cChar >= ' ') && (cChar <= '~') && (u8Log_InputLen < (Du8Log_InputMax - 1U)))
        {
          u8Log_LastCr = 0;
          acLog_Input[u8Log_InputLen] = cChar;
          u8Log_InputLen++;
          (void)write(STDOUT_FILENO, &cChar, 1);  //echo
        }
      else
        {
          u8Log_LastCr = 0;  //ignored: control characters, line too long
        }
    }

  (void)fflush(stdout);
}

/******************************************************************************/
//function desc: newlib output hook: stdout/stderr go to the UART,
//               "\n" is sent as "\r\n" for terminals. Never blocks.
//inputs: Fs32File -> file descriptor, Fpc_Data -> bytes, Fs32Len -> count
//outputs: Fs32Len (bytes that did not fit in the TX buffer are dropped),
//         -1 for other descriptors
/******************************************************************************/
int _write(int Fs32File, char *Fpc_Data, int Fs32Len)
{
  int s32Start = 0;  //first byte of the chunk not sent yet
  int s32Index;      //byte index

  if ((STDOUT_FILENO != Fs32File) && (STDERR_FILENO != Fs32File))
    {
      errno = EBADF;
      return -1;
    }

  for (s32Index = 0; s32Index < Fs32Len; s32Index++)
    {
      if ('\n' == Fpc_Data[s32Index])
        {
          //chunk before the newline, then CR LF
          (void)u16Uart_Write((const uint8_t *)&Fpc_Data[s32Start], (uint16_t)(s32Index - s32Start));
          (void)u16Uart_Write((const uint8_t *)"\r\n", 2U);
          s32Start = s32Index + 1;
        }
    }
  (void)u16Uart_Write((const uint8_t *)&Fpc_Data[s32Start], (uint16_t)(Fs32Len - s32Start));

  return Fs32Len;
}

/******************************************************************************/
//function desc: newlib input hook: stdin reads the UART. Never blocks.
//inputs: Fs32File -> file descriptor, Fpc_Data -> destination, Fs32Len -> size
//outputs: number of bytes read, -1 with errno = EAGAIN if nothing received,
//         -1 with errno = EBADF for other descriptors
/******************************************************************************/
int _read(int Fs32File, char *Fpc_Data, int Fs32Len)
{
  int s32Count;  //bytes read

  if (STDIN_FILENO != Fs32File)
    {
      errno = EBADF;
      return -1;
    }
  if (Fs32Len <= 0)
    {
      return 0;
    }

  s32Count = (int)u16Uart_Read((uint8_t *)Fpc_Data, (Fs32Len > 0xFFFF) ? 0xFFFFU : (uint16_t)Fs32Len);
  if (0 == s32Count)
    {
      errno = EAGAIN;
      return -1;
    }

  return s32Count;
}

/* Private Function Definitions ----------------------------------------------*/

//split "name args", start the matching command
static void vLog_Execute(char *Fpc_Line)
{
  char *pcName = Fpc_Line;  //start of the command word
  char *pcArgs;             //start of the arguments
  uint8_t u8Index;          //command index

  while (' ' == *pcName)
    {
      pcName++;
    }
  if ('\0' == *pcName)
    {
      vLog_EndCommand();  //empty line: new prompt
      return;
    }

  pcArgs = strchr(pcName, ' ');
  if (pcArgs != NULL)
    {
      *pcArgs = '\0';  //terminate the name
      pcArgs++;
      while (' ' == *pcArgs)
        {
          pcArgs++;
        }
    }
  else
    {
      pcArgs = &pcName[strlen(pcName)];  //no arguments: empty string
    }

  for (u8Index = 0; u8Index < u8Log_CmdCount; u8Index++)
    {
      if (0 == strcmp(pcName, astLog_Cmd[u8Index].pcName))
        {
          s16Log_ActiveCmd = (int16_t)u8Index;
          pcLog_ActiveArgs = pcArgs;
          u16Log_ActiveCall = 0;
          vLog_RunActive();  //first piece now
          return;
        }
    }

  printf("unknown command '%s', type 'help'\n", pcName);
  vLog_EndCommand();
}

//call the active command once if the UART has room for its output
static void vLog_RunActive(void)
{
  uint8_t u8More;  //1 if the command wants to be called again

  if (u16Uart_TxFree() < Du16Log_MinTxFree)
    {
      return;  //wait until the previous output has been sent
    }

  u8More = astLog_Cmd[s16Log_ActiveCmd].pHandler(pcLog_ActiveArgs, u16Log_ActiveCall);
  u16Log_ActiveCall++;
  if (0U == u8More)
    {
      vLog_EndCommand();
    }
  (void)fflush(stdout);
}

//command finished: clear the input line and print the prompt
static void vLog_EndCommand(void)
{
  s16Log_ActiveCmd = Ds16Log_NoCmd;
  pcLog_ActiveArgs = "";
  u8Log_InputLen = 0;
  printf(Dpc_LogPrompt);
  (void)fflush(stdout);
}

//help: one command per call
static uint8_t u8Log_CmdHelp(const char *Fpc_Args, uint16_t Fu16Call)
{
  (void)Fpc_Args;
  if (Fu16Call >= u8Log_CmdCount)
    {
      return 0;
    }
  printf("  %-10s %s\n", astLog_Cmd[Fu16Call].pcName, astLog_Cmd[Fu16Call].pcHelp);

  return 1;
}

//level [0-4]: show or change the log level
static uint8_t u8Log_CmdLevel(const char *Fpc_Args, uint16_t Fu16Call)
{
  long s32Level;  //requested level

  (void)Fu16Call;
  if ('\0' != *Fpc_Args)
    {
      s32Level = strtol(Fpc_Args, NULL, 10);
      if ((s32Level >= (long)LOG_LEVEL_NONE) && (s32Level <= (long)LOG_LEVEL_DEBUG))
        {
          vLog_SetLevel((TenLog_Level)s32Level);
        }
      else
        {
          printf("level must be 0..4\n");
        }
    }
  printf("log level %d (0 none, 1 error, 2 warn, 3 info, 4 debug)\n", (int)enLog_Level);

  return 0;
}

//uptime: time since the scheduler started
static uint8_t u8Log_CmdUptime(const char *Fpc_Args, uint16_t Fu16Call)
{
  uint32_t u32Ms = u32Schd_GetUptimeMs();  //uptime in ms

  (void)Fpc_Args;
  (void)Fu16Call;
  printf("uptime %lu.%03lu s\n", u32Ms / 1000UL, u32Ms % 1000UL);

  return 0;
}

//uart: driver statistics
static uint8_t u8Log_CmdUart(const char *Fpc_Args, uint16_t Fu16Call)
{
  TstUart_Stats stStats;  //UART counters

  (void)Fpc_Args;
  (void)Fu16Call;
  vUart_GetStats(&stStats);
  printf("tx %lu (dropped %lu)  rx %lu (dropped %lu, errors %lu)\n",
         stStats.u32TxBytes, stStats.u32TxDropped,
         stStats.u32RxBytes, stStats.u32RxDropped, stStats.u32RxErrors);

  return 0;
}
