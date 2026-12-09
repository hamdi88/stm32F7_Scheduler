/*
 * uart.c
 *
 *  Created on: Oct 12, 2026
 *      Author: hosni
 *
 *  USART1 driver. The ring buffers have one producer and one consumer
 *  (task <-> interrupt): each index is written by one side only, so no
 *  interrupt masking is needed.
 */


/* Includes ------------------------------------------------------------------*/

#include "uart.h"
#include "stm32f7xx_ll_bus.h"
#include "stm32f7xx_ll_gpio.h"
#include "stm32f7xx_ll_rcc.h"

/* Private Macros ------------------------------------------------------------*/

#define Du16Uart_TxMask           (Du16Uart_TxBufSize - 1U)
#define Du16Uart_RxMask           (Du16Uart_RxBufSize - 1U)

//error flags of USART_ISR and their clear bits in USART_ICR
#define Du32Uart_IsrErrors        (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE | USART_ISR_PE)
#define Du32Uart_IcrErrors        (USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NCF | USART_ICR_PECF)

/* Private Types -------------------------------------------------------------*/


/* Private Variables ---------------------------------------------------------*/

//TX ring buffer: task writes at head, interrupt reads at tail
static uint8_t au8Uart_TxBuf[Du16Uart_TxBufSize];
static volatile uint16_t u16Uart_TxHead = 0;  //next free slot (written by the task)
static volatile uint16_t u16Uart_TxTail = 0;  //next byte to send (written by the interrupt)

//RX ring buffer: interrupt writes at head, task reads at tail
static uint8_t au8Uart_RxBuf[Du16Uart_RxBufSize];
static volatile uint16_t u16Uart_RxHead = 0;  //next free slot (written by the interrupt)
static volatile uint16_t u16Uart_RxTail = 0;  //next byte to read (written by the task)

//statistics, updated by the task (TX) and the interrupt (RX)
static volatile TstUart_Stats tstUart_Stats;

/* Private Function Prototypes -----------------------------------------------*/

static uint32_t u32Uart_Pclk2Hz(void);

/* Public Function Definitions -----------------------------------------------*/

/******************************************************************************/
//function desc: configure PA9/PB7, USART1 8N1 and its interrupt
//inputs: Fu32Baudrate -> e.g. 115200
//outputs: UART_OK / UART_ERR (invalid baudrate)
/******************************************************************************/
int16_t s16Uart_Init(uint32_t Fu32Baudrate)
{
  LL_GPIO_InitTypeDef GPIO_InitStruct = {0};  //pin configuration
  uint32_t u32Brr;                            //baudrate divider (oversampling 16)

  if (0U == Fu32Baudrate)
    {
      return UART_ERR;
    }

  //pins: PA9 TX, PB7 RX (pull-up keeps the line idle when nothing is connected)
  LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOA);
  LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOB);
  GPIO_InitStruct.Mode = LL_GPIO_MODE_ALTERNATE;
  GPIO_InitStruct.Speed = LL_GPIO_SPEED_FREQ_HIGH;
  GPIO_InitStruct.OutputType = LL_GPIO_OUTPUT_PUSHPULL;
  GPIO_InitStruct.Pull = LL_GPIO_PULL_UP;
  GPIO_InitStruct.Alternate = LL_GPIO_AF_7;
  GPIO_InitStruct.Pin = LL_GPIO_PIN_9;
  LL_GPIO_Init(GPIOA, &GPIO_InitStruct);
  GPIO_InitStruct.Pin = LL_GPIO_PIN_7;
  LL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  //USART1 clocked from PCLK2 (reset value of the clock selection)
  LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_USART1);
  LL_RCC_SetUSARTClockSource(LL_RCC_USART1_CLKSOURCE_PCLK2);

  u32Brr = (u32Uart_Pclk2Hz() + (Fu32Baudrate / 2U)) / Fu32Baudrate;  //rounded
  if ((u32Brr < 16U) || (u32Brr > 0xFFFFU))
    {
      return UART_ERR;
    }

  USART1->CR1 = 0;            //disabled while configuring: 8 data bits, no parity
  USART1->CR2 = 0;            //1 stop bit
  USART1->CR3 = 0;            //no flow control
  USART1->BRR = u32Brr;
  USART1->ICR = 0xFFFFFFFFUL; //clear every pending flag

  u16Uart_TxHead = 0;
  u16Uart_TxTail = 0;
  u16Uart_RxHead = 0;
  u16Uart_RxTail = 0;

  USART1->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE | USART_CR1_UE;

  NVIC_SetPriority(USART1_IRQn, Du32Uart_IrqPriority);
  NVIC_ClearPendingIRQ(USART1_IRQn);
  NVIC_EnableIRQ(USART1_IRQn);

  return UART_OK;
}

/******************************************************************************/
//function desc: queue bytes for transmission, never blocks
//inputs: Fpu8Data -> bytes, Fu16Len -> number of bytes
//outputs: number of bytes queued
/******************************************************************************/
uint16_t u16Uart_Write(const uint8_t *Fpu8Data, uint16_t Fu16Len)
{
  uint16_t u16Count;  //bytes queued so far
  uint16_t u16Head;   //local copy of the TX head
  uint16_t u16Next;   //head after adding one byte

  u16Head = u16Uart_TxHead;
  for (u16Count = 0; u16Count < Fu16Len; u16Count++)
    {
      u16Next = (uint16_t)((u16Head + 1U) & Du16Uart_TxMask);
      if (u16Next == u16Uart_TxTail)
        {
          break;  //buffer full
        }
      au8Uart_TxBuf[u16Head] = Fpu8Data[u16Count];
      u16Head = u16Next;
    }

  //publish the new bytes, then let the interrupt send them
  __DMB();
  u16Uart_TxHead = u16Head;
  if (u16Count > 0U)
    {
      USART1->CR1 |= USART_CR1_TXEIE;
    }

  tstUart_Stats.u32TxBytes += u16Count;
  tstUart_Stats.u32TxDropped += (uint32_t)(Fu16Len - u16Count);

  return u16Count;
}

/******************************************************************************/
//function desc: get received bytes, never blocks
//inputs: Fpu8Data -> destination, Fu16Max -> its size
//outputs: number of bytes copied
/******************************************************************************/
uint16_t u16Uart_Read(uint8_t *Fpu8Data, uint16_t Fu16Max)
{
  uint16_t u16Count = 0;              //bytes copied
  uint16_t u16Tail = u16Uart_RxTail;  //local copy of the RX tail

  while ((u16Count < Fu16Max) && (u16Tail != u16Uart_RxHead))
    {
      Fpu8Data[u16Count] = au8Uart_RxBuf[u16Tail];
      u16Tail = (uint16_t)((u16Tail + 1U) & Du16Uart_RxMask);
      u16Count++;
    }
  u16Uart_RxTail = u16Tail;

  return u16Count;
}

/******************************************************************************/
//function desc: free space in the TX buffer
//inputs:
//outputs: number of bytes that can be queued without dropping
/******************************************************************************/
uint16_t u16Uart_TxFree(void)
{
  uint16_t u16Used = (uint16_t)((u16Uart_TxHead - u16Uart_TxTail) & Du16Uart_TxMask);  //bytes waiting

  return (uint16_t)(Du16Uart_TxBufSize - 1U - u16Used);
}

/******************************************************************************/
//function desc: driver statistics
//inputs: Fpst_Stats -> destination
//outputs:
/******************************************************************************/
void vUart_GetStats(TstUart_Stats *Fpst_Stats)
{
  if (Fpst_Stats != 0)
    {
      Fpst_Stats->u32TxBytes = tstUart_Stats.u32TxBytes;
      Fpst_Stats->u32TxDropped = tstUart_Stats.u32TxDropped;
      Fpst_Stats->u32RxBytes = tstUart_Stats.u32RxBytes;
      Fpst_Stats->u32RxDropped = tstUart_Stats.u32RxDropped;
      Fpst_Stats->u32RxErrors = tstUart_Stats.u32RxErrors;
    }
}

/******************************************************************************/
//function desc: USART1 interrupt: store received bytes, send queued bytes
//inputs:
//outputs:
/******************************************************************************/
void USART1_IRQHandler(void)
{
  uint32_t u32Isr = USART1->ISR;  //status flags
  uint8_t u8Byte;                 //received byte
  uint16_t u16Next;               //RX head after adding the byte

  if (u32Isr & Du32Uart_IsrErrors)
    {
      USART1->ICR = Du32Uart_IcrErrors;
      tstUart_Stats.u32RxErrors++;
    }

  if (u32Isr & USART_ISR_RXNE)
    {
      u8Byte = (uint8_t)USART1->RDR;  //reading RDR clears RXNE
      u16Next = (uint16_t)((u16Uart_RxHead + 1U) & Du16Uart_RxMask);
      if (u16Next != u16Uart_RxTail)
        {
          au8Uart_RxBuf[u16Uart_RxHead] = u8Byte;
          u16Uart_RxHead = u16Next;
          tstUart_Stats.u32RxBytes++;
        }
      else
        {
          tstUart_Stats.u32RxDropped++;
        }
    }

  if ((USART1->CR1 & USART_CR1_TXEIE) && (u32Isr & USART_ISR_TXE))
    {
      if (u16Uart_TxTail != u16Uart_TxHead)
        {
          USART1->TDR = au8Uart_TxBuf[u16Uart_TxTail];
          u16Uart_TxTail = (uint16_t)((u16Uart_TxTail + 1U) & Du16Uart_TxMask);
        }
      else
        {
          USART1->CR1 &= ~USART_CR1_TXEIE;  //nothing left to send
        }
    }
}

/* Private Function Definitions ----------------------------------------------*/

//PCLK2 = HCLK / APB2 prescaler
static uint32_t u32Uart_Pclk2Hz(void)
{
  uint32_t u32Div;  //APB2 division factor

  switch (LL_RCC_GetAPB2Prescaler())
    {
    case LL_RCC_APB2_DIV_2:  u32Div = 2U;  break;
    case LL_RCC_APB2_DIV_4:  u32Div = 4U;  break;
    case LL_RCC_APB2_DIV_8:  u32Div = 8U;  break;
    case LL_RCC_APB2_DIV_16: u32Div = 16U; break;
    default:                 u32Div = 1U;  break;
    }

  return SystemCoreClock / u32Div;
}
