/*
 * uart.h
 *
 *  Created on: Oct 12, 2026
 *      Author: hosni
 *
 *  Interrupt driven USART1 driver for the STM32F746G-DISCO.
 *  USART1 is wired to the ST-LINK virtual COM port (USB cable):
 *    PA9  USART1_TX (AF7)
 *    PB7  USART1_RX (AF7)
 *
 *  TX and RX use ring buffers filled/emptied by the USART interrupt:
 *  writing never blocks (bytes are dropped and counted when the TX buffer
 *  is full), reading returns only what was already received.
 */

#ifndef UART_UART_H_
#define UART_UART_H_


/* Includes ------------------------------------------------------------------*/

#include <stdint.h>
#include "stm32f7xx.h"

/* Public Macros -------------------------------------------------------------*/

//ring buffer sizes, must be powers of 2
#define Du16Uart_TxBufSize        2048U
#define Du16Uart_RxBufSize        256U

#define Du32Uart_IrqPriority      8UL   //below ETH (6) and safety clock timer (7)

/* Public Types --------------------------------------------------------------*/

enum
{
  UART_OK  = 0,
  UART_ERR = -1,
};

typedef struct
{
  uint32_t u32TxBytes;     //bytes queued for transmission
  uint32_t u32TxDropped;   //bytes dropped, TX buffer full
  uint32_t u32RxBytes;     //bytes received
  uint32_t u32RxDropped;   //bytes dropped, RX buffer full
  uint32_t u32RxErrors;    //overrun / framing / noise / parity errors
} TstUart_Stats;

/* Public Function Prototypes ------------------------------------------------*/

/******************************************************************************/
//function desc: configure PA9/PB7, USART1 8N1 and its interrupt
//inputs: Fu32Baudrate -> e.g. 115200
//outputs: UART_OK / UART_ERR (invalid baudrate)
/******************************************************************************/
int16_t s16Uart_Init(uint32_t Fu32Baudrate);

/******************************************************************************/
//function desc: queue bytes for transmission, never blocks
//inputs: Fpu8Data -> bytes, Fu16Len -> number of bytes
//outputs: number of bytes queued (less than Fu16Len if the buffer is full)
/******************************************************************************/
uint16_t u16Uart_Write(const uint8_t *Fpu8Data, uint16_t Fu16Len);

/******************************************************************************/
//function desc: get received bytes, never blocks
//inputs: Fpu8Data -> destination, Fu16Max -> its size
//outputs: number of bytes copied (0 if nothing was received)
/******************************************************************************/
uint16_t u16Uart_Read(uint8_t *Fpu8Data, uint16_t Fu16Max);

/******************************************************************************/
//function desc: free space in the TX buffer
//inputs:
//outputs: number of bytes that can be queued without dropping
/******************************************************************************/
uint16_t u16Uart_TxFree(void);

/******************************************************************************/
//function desc: driver statistics
//inputs: Fpst_Stats -> destination
//outputs:
/******************************************************************************/
void vUart_GetStats(TstUart_Stats *Fpst_Stats);

#endif /* UART_UART_H_ */
