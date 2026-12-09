/*
 * log_cmds.h
 *
 *  Created on: Oct 12, 2026
 *      Author: hosni
 *
 *  Project terminal commands: scheduler tasks, safety fault log, ethernet.
 */

#ifndef LOG_LOG_CMDS_H_
#define LOG_LOG_CMDS_H_


/* Public Function Prototypes ------------------------------------------------*/

/******************************************************************************/
//function desc: register the project commands in the terminal
//               (tasks, faults, eth; faultclr and reboot in Debug builds only)
//inputs:
//outputs:
/******************************************************************************/
void vLogCmds_Register(void);

/******************************************************************************/
//function desc: log the reset cause and the faults recorded before this boot
//inputs:
//outputs:
/******************************************************************************/
void vLogCmds_PrintBootInfo(void);

#endif /* LOG_LOG_CMDS_H_ */
