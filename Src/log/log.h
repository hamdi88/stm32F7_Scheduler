/*
 * log.h
 *
 *  Created on: Oct 12, 2026
 *      Author: hosni
 *
 *  Log output and command terminal on the ST-LINK virtual COM port
 *  (USART1, 115200 8N1). Open the board's "STLink Virtual COM Port" with
 *  any terminal (PuTTY, Tera Term, CubeIDE console...).
 *
 *  - newlib _write/_read are routed to the UART: printf(), puts(),
 *    write(1, ...), read(0, ...) work. Output never blocks (bytes are
 *    dropped when the TX buffer is full), _read never blocks (returns -1
 *    with errno = EAGAIN when nothing was received).
 *    stdout is line buffered: text without '\n' appears after fflush(stdout).
 *  - LOG_xxx() macros: one timestamped line per call, filtered by level.
 *  - vLog_TerminalTask(): line input with echo/backspace, runs commands.
 *    A command with long output prints it piece by piece (one item per
 *    terminal period) so it never exceeds its scheduler time budget.
 *
 *  Do not log from interrupts or fault handlers (not reentrant).
 */

#ifndef LOG_LOG_H_
#define LOG_LOG_H_


/* Includes ------------------------------------------------------------------*/

#include <stdint.h>
#include <stdio.h>

/* Public Macros -------------------------------------------------------------*/

#define Du32Log_Baudrate          115200UL
#define Du16Log_LineMax           160U   //longest log line (longer lines are cut)
#define Du8Log_InputMax           64U    //longest command line
#define Du8Log_CmdMax             16U    //registered commands
#define Du8Log_UseColors          1U     //1 -> ANSI colors (errors red, warnings yellow)

//stdout is line buffered in a static buffer: one _write per line instead of
//one per character (newlib-nano printf outputs character by character)
#define Du16Log_StdoutBufSize     256U

//a command printing in several pieces is called again only when this much
//UART TX space is free: its output is never dropped
#define Du16Log_MinTxFree         256U

//period of vLog_TerminalTask in the scheduler (ms)
#define Du32Log_TerminalPeriodMs  10UL

//log macros, printf syntax, the newline is added
#define LOG_ERROR(...)   vLog_Print(LOG_LEVEL_ERROR, __VA_ARGS__)
#define LOG_WARN(...)    vLog_Print(LOG_LEVEL_WARN, __VA_ARGS__)
#define LOG_INFO(...)    vLog_Print(LOG_LEVEL_INFO, __VA_ARGS__)
#define LOG_DEBUG(...)   vLog_Print(LOG_LEVEL_DEBUG, __VA_ARGS__)

/* Public Types --------------------------------------------------------------*/

typedef enum
{
  LOG_LEVEL_NONE = 0,  //nothing printed
  LOG_LEVEL_ERROR,
  LOG_LEVEL_WARN,
  LOG_LEVEL_INFO,
  LOG_LEVEL_DEBUG
} TenLog_Level;

//command handler
//  Fpc_Args = text after the command name ("" if none)
//  Fu16Call = 0 on the first call, then 1, 2... on the following calls
//  return 1 to be called again at the next terminal period (print one item
//  per call for long outputs), 0 when the command is finished
typedef uint8_t (*TpLog_CmdHandler)(const char *Fpc_Args, uint16_t Fu16Call);

/* Public Function Prototypes ------------------------------------------------*/

/******************************************************************************/
//function desc: init the UART, stdio buffering (stdout line buffered),
//               built-in commands
//               (help, level, uptime, uart). Default level: DEBUG in Debug
//               builds, INFO in Release builds.
//inputs:
//outputs: 0 on success, -1 if the UART could not be configured
/******************************************************************************/
int16_t s16Log_Init(void);

/******************************************************************************/
//function desc: print one log line "[sssss.mmm] L message" if Fen_Level
//               is enabled
//inputs: Fen_Level -> message level, Fpc_Format -> printf format
//outputs:
/******************************************************************************/
void vLog_Print(TenLog_Level Fen_Level, const char *Fpc_Format, ...) __attribute__((format(printf, 2, 3)));

/******************************************************************************/
//function desc: runtime log level
//inputs: Fen_Level -> highest level printed
//outputs: current level
/******************************************************************************/
void vLog_SetLevel(TenLog_Level Fen_Level);
TenLog_Level enLog_GetLevel(void);

/******************************************************************************/
//function desc: add a terminal command
//inputs: Fpc_Name -> command word, Fpc_Help -> one line description,
//        Fp_Handler -> function called with the arguments (see TpLog_CmdHandler)
//        (name and help must be constant strings, they are not copied)
//outputs: 0 on success, -1 if the table is full or a parameter is NULL
/******************************************************************************/
int16_t s16Log_RegisterCommand(const char *Fpc_Name, const char *Fpc_Help, TpLog_CmdHandler Fp_Handler);

/******************************************************************************/
//function desc: scheduler task (Du32Log_TerminalPeriodMs): reads the
//               terminal input, runs a command when Enter is pressed
//inputs:
//outputs:
/******************************************************************************/
void vLog_TerminalTask(void);

#endif /* LOG_LOG_H_ */
