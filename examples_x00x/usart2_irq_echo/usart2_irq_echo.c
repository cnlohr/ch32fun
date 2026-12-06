/*
 * USART2 receive interrupt on the CH32V005, CH32V006, CH32V007 and CH32M007:
 * every byte received on USART2 is sent back (echo), from USART2_IRQHandler.
 *
 *   USART2: PD2 TX, PD3 RX (remap value 3, on all packages), 115200 8N1
 */

#include "ch32fun.h"

#define USART2_BAUD 115200UL
// USART2 remap 3 (binary 011): TX PD2, RX PD3
#define USART2_REMAP (AFIO_PCFR1_USART2_RM_1 | AFIO_PCFR1_USART2_RM_0)

void USART2_IRQHandler(void) INTERRUPT_DECORATOR;
void USART2_IRQHandler(void)
{
	if(USART2->STATR & USART_STATR_RXNE)
	{
		// reading DATAR clears RXNE
		uint8_t byte = USART2->DATAR;
		while((USART2->STATR & USART_STATR_TXE) == 0u)
			;
		USART2->DATAR = byte;
	}
}

int main(void)
{
	SystemInit();

	RCC->APB2PCENR |= RCC_APB2Periph_AFIO | RCC_APB2Periph_GPIOD | RCC_APB2Periph_USART2;
	AFIO->PCFR1 = (AFIO->PCFR1 & ~AFIO_PCFR1_USART2_RM) | USART2_REMAP;
	funPinMode(PD2, GPIO_CFGLR_OUT_10Mhz_AF_PP);
	funPinMode(PD3, GPIO_CFGLR_IN_FLOAT);

	// 8N1, receive interrupt on
	USART2->CTLR2 = USART_StopBits_1;
	USART2->BRR = (FUNCONF_SYSTEM_CORE_CLOCK + (USART2_BAUD / 2u)) / USART2_BAUD;
	USART2->CTLR1 = USART_Mode_Tx | USART_Mode_Rx | USART_CTLR1_RXNEIE | USART_CTLR1_UE;
	NVIC_EnableIRQ(USART2_IRQn);

	while(1)
		;
}
