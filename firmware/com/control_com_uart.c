#include "main.h"
#include "control_com.h"

#if OMNINAV_COM_UART == 3
#define COM_USART USART3
#define COM_IRQ USART3_IRQn
#define COM_HANDLER USART3_IRQHandler
#define COM_TX GPIO_PIN_10
#define COM_RX GPIO_PIN_11
#elif OMNINAV_COM_UART == 1
#define COM_USART USART1
#define COM_IRQ USART1_IRQn
#define COM_HANDLER USART1_IRQHandler
#define COM_TX GPIO_PIN_6
#define COM_RX GPIO_PIN_7
#else
#error Select the reviewed USART3 or remapped USART1 configuration
#endif

static volatile uint8_t data[256];
static volatile uint8_t rd, wr, lost;

void ControlComUart_Init(void)
{
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_AFIO_CLK_ENABLE();
#if OMNINAV_COM_UART == 3
    __HAL_RCC_USART3_CLK_ENABLE();
    __HAL_AFIO_REMAP_USART3_DISABLE();
    const uint32_t clock = HAL_RCC_GetPCLK1Freq();
#else
    __HAL_RCC_USART1_CLK_ENABLE();
    __HAL_AFIO_REMAP_USART1_ENABLE();
    const uint32_t clock = HAL_RCC_GetPCLK2Freq();
#endif
    GPIO_InitTypeDef io = {0};
    io.Pin = COM_RX;
    io.Mode = GPIO_MODE_INPUT;
    io.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOB, &io);
    io.Pin = COM_TX;
    io.Mode = GPIO_MODE_AF_PP;
    io.Pull = GPIO_NOPULL;
    io.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &io);
    rd = wr = lost = 0;
    COM_USART->CR1 = 0;
    COM_USART->CR2 = 0;
    COM_USART->CR3 = USART_CR3_EIE;
    COM_USART->BRR = (clock + COM_WIRE_BAUD / 2U) / COM_WIRE_BAUD;
    (void)COM_USART->SR;
    (void)COM_USART->DR;
    NVIC_SetPriority(COM_IRQ, 3);
    NVIC_ClearPendingIRQ(COM_IRQ);
    NVIC_EnableIRQ(COM_IRQ);
    COM_USART->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;
}

void COM_HANDLER(void)
{
    const uint32_t sr = COM_USART->SR;
    const uint32_t errors = USART_SR_ORE | USART_SR_NE | USART_SR_FE | USART_SR_PE;
    if ((sr & (USART_SR_RXNE | errors)) == 0U) { return; }
    const uint8_t byte = (uint8_t)COM_USART->DR;
    const uint8_t next = (uint8_t)(wr + 1U);
    if ((sr & errors) || next == rd) { lost = 1; }
    else if (!lost) {
        data[wr] = byte;
        wr = next;
    }
}

int ControlComUart_Read(void)
{
    if (rd == wr && !lost) { return -1; }
    const uint32_t mask = __get_PRIMASK();
    __disable_irq();
    int result;
    if (lost) {
        rd = wr;
        lost = 0;
        result = -2;
    } else {
        result = data[rd];
        ++rd;
    }
    __set_PRIMASK(mask);
    return result;
}

int ControlComUart_Write(uint8_t byte)
{
    if (!(COM_USART->SR & USART_SR_TXE)) { return 0; }
    COM_USART->DR = byte;
    return 1;
}
