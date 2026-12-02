/* DHT11 单总线驱动 —— 标准阻塞轮询方式（PC13）。
 * 时序：主机拉低 >=18ms 起始 -> 释放 20~40us -> 等待 80us 低 + 80us 高响应
 *       -> 读 40 bit（每 bit 先 50us 低电平，高电平 26~28us 为 0、约 70us 为 1）。
 * 对外接口保持：DHT11_Init / DHT11_Task / DHT11_EdgeIRQ，状态结构 dht11。
 */
#include "dht11.h"

volatile DHT11_State dht11;

#define DHT_PORT   GPIOC
#define DHT_PIN    GPIO_PIN_13

/* ---- DWT 微秒延时 ---- */
static void dwt_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

static void dht11_delay_us(uint32_t us)
{
    uint32_t start = DWT->CYCCNT;
    uint32_t cnt = us * (SystemCoreClock / 1000000UL);
    while ((DWT->CYCCNT - start) < cnt) { __NOP(); }
}

static void io_out(void)
{
    GPIO_InitTypeDef g = {0};
    g.Pin   = DHT_PIN;
    g.Mode  = GPIO_MODE_OUTPUT_PP;
    g.Pull  = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(DHT_PORT, &g);
}

static void io_in(void)
{
    GPIO_InitTypeDef g = {0};
    g.Pin   = DHT_PIN;
    g.Mode  = GPIO_MODE_INPUT;
    g.Pull  = GPIO_PULLUP;
    HAL_GPIO_Init(DHT_PORT, &g);
}

void DHT11_Init(void)
{
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    dwt_init();
    io_out();
    HAL_GPIO_WritePin(DHT_PORT, DHT_PIN, GPIO_PIN_SET);
    dht11.status = 1;
    dht11.valid  = 0;
}

/* 等待传感器响应：先 80us 低、再 80us 高。返回 0=正常，1=无响应。 */
static uint8_t check_response(void)
{
    uint8_t retry = 0;
    io_in();
    while (HAL_GPIO_ReadPin(DHT_PORT, DHT_PIN) == GPIO_PIN_SET && retry < 100) {
        retry++; dht11_delay_us(1);
    }
    if (retry >= 100) return 1;
    retry = 0;
    while (HAL_GPIO_ReadPin(DHT_PORT, DHT_PIN) == GPIO_PIN_RESET && retry < 100) {
        retry++; dht11_delay_us(1);
    }
    if (retry >= 100) return 1;
    return 0;
}

static uint8_t read_bit(void)
{
    uint8_t retry = 0;
    /* 等待本 bit 起始低电平结束（变高） */
    while (HAL_GPIO_ReadPin(DHT_PORT, DHT_PIN) == GPIO_PIN_SET && retry < 100) {
        retry++; dht11_delay_us(1);
    }
    retry = 0;
    /* 等待高电平开始 */
    while (HAL_GPIO_ReadPin(DHT_PORT, DHT_PIN) == GPIO_PIN_RESET && retry < 100) {
        retry++; dht11_delay_us(1);
    }
    dht11_delay_us(40);                       /* 40us 后采样：高=1，低=0 */
    return (HAL_GPIO_ReadPin(DHT_PORT, DHT_PIN) == GPIO_PIN_SET) ? 1 : 0;
}

static uint8_t read_byte(void)
{
    uint8_t b = 0;
    for (uint8_t i = 0; i < 8; i++) {
        b <<= 1;
        b |= read_bit();
    }
    return b;
}

void DHT11_Task(void)
{
    static uint32_t stamp = 0;
    uint32_t now = HAL_GetTick();
    if ((uint32_t)(now - stamp) < 2100) return;
    stamp = now;
    dht11.attempts++;

    /* 起始信号：拉低 20ms，再释放 30us */
    io_out();
    HAL_GPIO_WritePin(DHT_PORT, DHT_PIN, GPIO_PIN_RESET);
    HAL_Delay(20);
    HAL_GPIO_WritePin(DHT_PORT, DHT_PIN, GPIO_PIN_SET);
    dht11_delay_us(30);

    if (check_response() != 0) {
        dht11.failures++;
        dht11.status = 1;
        dht11.valid   = 0;
        return;
    }

    uint8_t raw[5];
    for (uint8_t i = 0; i < 5; i++) raw[i] = read_byte();

    if ((uint8_t)(raw[0] + raw[1] + raw[2] + raw[3]) == raw[4]) {
        for (uint8_t i = 0; i < 5; i++) dht11.raw[i] = raw[i];
        dht11.valid     = 1;
        dht11.successes++;
        dht11.status    = 0;
    } else {
        dht11.failures++;
        dht11.status = 3;
        dht11.valid  = 0;
    }
}

/* 旧中断边沿接口保留为空，避免链接缺失。 */
void DHT11_EdgeIRQ(void)
{
}
