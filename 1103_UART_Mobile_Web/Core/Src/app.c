/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    app.c
  * @brief   Application layer for "串口上报与手机网页监测" (ENV report +
  *          clock sync over USART1).
  *
  *          - Periodic DHT11 acquisition; each new reading is reported to the
  *            PC over USART1 as a text line:
  *              ENV,<seq>,<temp>,<humi>,OK\r\n   (valid reading)
  *              ERR,DHT11,<status>\r\n          (reading failed, last valid
  *              reading is retained on the LCD and in the report cache)
  *          - Clock sync: 0xFF probe resets the receive boundary, then the
  *            real 7-byte PC date/time packet is assembled, range-validated
  *            and applied. Per-byte text ACK is answered, and the final result
  *            is reported as TIME,OK / TIME,INVALID. A transaction older than
  *            3 s is abandoned and waits for the next probe.
  *          - DHT11 on PC13 (adapted driver, asynchronous edge capture).
  *          - ILI9341 LCD layout: white top / blue bottom, partial refresh.
  *          - TIM6 software clock, TIM7 seven-segment scan, PE0/1/2 keys.
  *
  *          Board: 星火 STM32F407ZET6, DHT11 on PC13, USART1 PA9/PA10.
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "app.h"
#include "usart.h"
#include "lcd.h"
#include "dht11.h"
#include <stdio.h>
#include <string.h>

/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Private define ------------------------------------------------------------*/
#define Q_LEN            128u    /* ring queue: one empty slot reserved -> 127 max */
#define SYNC_TIMEOUT_MS  3000u   /* whole clock-sync transaction deadline        */

/* Private variables ---------------------------------------------------------*/
/* Clock state (volatile: modified in TIM6 ISR and packet apply) */
volatile uint8_t App_Year   = 26;   /* 00-99, maps to 2000-2099            */
volatile uint8_t App_Month  = 11;
volatile uint8_t App_Day    = 28;
volatile uint8_t App_Week    = 6;    /* 1=Monday ... 7=Sunday               */
volatile uint8_t App_Hour    = 9;
volatile uint8_t App_Minute  = 41;
volatile uint8_t App_Second = 33;
volatile uint8_t App_DateFresh = 0;

/* Clock sync result: 0=none 1=OK 2=INVALID */
volatile uint8_t App_TimeSync = 0;

/* Debug statistics (observe in debugger: uart_bytes/frames/errors/overflows) */
volatile uint32_t uart_bytes     = 0;
volatile uint32_t uart_frames   = 0;
volatile uint32_t uart_errors    = 0;
volatile uint32_t uart_overflows= 0;

/* RX byte handed to HAL_UART_Receive_IT */
uint8_t App_RxByte = 0;

/* Ring queue: head = write (ISR), tail = read (main loop) */
static uint8_t  q[Q_LEN];
static volatile uint16_t q_head = 0, q_tail = 0;

/* Clock-sync state machine */
enum { SYNC_IDLE = 0, SYNC_DATE = 1 };
static uint8_t  syncState = SYNC_IDLE;
static uint8_t  packet[7];
static uint8_t  pos   = 0;
static uint8_t  ack   = 0;
static uint32_t syncTick = 0;

/* ENV report sequence (采集次序, 1-based) and previous counters to detect
 * a freshly completed acquisition. */
static uint32_t envSeq     = 0;
static uint32_t lastSuccess= 0;
static uint32_t lastFail   = 0;

/* Seven-segment display */
uint16_t *SEG_ADDR = (uint16_t *)0x68000000UL;   /* FSMC NE3 */
static const uint8_t smgduan[10] = {0xc0,0xf9,0xa4,0xb0,0x99,0x92,0x82,0xf8,0x80,0x90};
static const uint8_t smgwei[6]    = {0xfe,0xfd,0xfb,0xf7,0xef,0xdf};
static uint8_t ShowBuff[6];

/* Keys: pending bit set in EXTI ISR, debounced in main loop */
static volatile uint8_t keyReq = 0;
static uint32_t keyTick = 0;

/* Weekday names, index = App_Week - 1 */
static const char *WeekName[7] = {
    "Monday", "Tuesday", "Wednesday", "Thursday",
    "Friday", "Saturday", "Sunday"
};

/* Private function prototypes -----------------------------------------------*/
static uint8_t  month_days(uint8_t y, uint8_t m);
static uint8_t  packet_valid(void);
static void     App_ProcessByte(uint8_t b);
static void     App_KeysScan(void);
static void     App_SegUpdate(void);
static uint16_t center_x(const uint8_t *s, uint8_t sizey);
static void     App_RefreshTime(void);
static void     App_RefreshDate(void);
static void     App_RefreshSensor(void);
static void     App_ReportSensor(void);
static void     tx_send(const char *s);

/* USER CODE BEGIN 0 */

/**
  * @brief  Days in month, leap year aware (year given as 00-99 -> 2000-2099).
  */
static uint8_t month_days(uint8_t y, uint8_t m)
{
    static const uint8_t dm[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m < 1 || m > 12) return 0;
    uint8_t d = dm[m - 1];
    if (m == 2) {
        uint16_t yy = (uint16_t)2000u + y;
        if (((yy % 4 == 0) && (yy % 100 != 0)) || (yy % 400 == 0)) d = 29;
    }
    return d;
}

/**
  * @brief  Validate the completed 7-byte packet. Weekday range only.
  */
static uint8_t packet_valid(void)
{
    uint8_t y  = packet[0];
    uint8_t m  = packet[1];
    uint8_t d  = packet[2];
    uint8_t w  = packet[3];
    uint8_t h  = packet[4];
    uint8_t mi = packet[5];
    uint8_t s  = packet[6];

    if (y > 99) return 0;
    if (m < 1 || m > 12) return 0;
    if (d < 1 || d > month_days(y, m)) return 0;
    if (w < 1 || w > 7) return 0;
    if (h > 23 || mi > 59 || s > 59) return 0;
    return 1;
}

/**
  * @brief  Transmit a NUL-terminated text line over USART1 (blocking).
  */
static void tx_send(const char *s)
{
    HAL_UART_Transmit(&huart1, (uint8_t *)s, (uint16_t)strlen(s), 200);
}

/**
  * @brief  Apply a validated date/time packet atomically.
  */
static void apply_date(void)
{
    /* Brief interrupt mask so the seven fields are not split by TIM6. */
    __disable_irq();
    App_Year   = packet[0];
    App_Month  = packet[1];
    App_Day    = packet[2];
    App_Week   = packet[3];
    App_Hour   = packet[4];
    App_Minute = packet[5];
    App_Second = packet[6];
    __enable_irq();
    App_DateFresh = 1;
}

/**
  * @brief  Assemble one received byte into the clock-sync state machine.
  *         0xFF is the boundary probe; after it the seven-byte real date
  *         packet is collected, validated as a whole and acknowledged with
  *         the final TIME result.
  */
static void App_ProcessByte(uint8_t b)
{
    uint32_t now = HAL_GetTick();

    /* 0xFF probe: resync the receive boundary and start a fresh transaction. */
    if (b == 0xFF) {
        pos = 0;
        ack = 0;
        syncState = SYNC_DATE;
        syncTick = now;
        tx_send("ACK,0,INVALID\r\n");   /* probe acknowledged; INVALID is normal */
        return;
    }

    if (syncState == SYNC_IDLE) return;   /* stray bytes before a probe */

    /* Transaction deadline: abandon and wait for the next probe. */
    if ((uint32_t)(now - syncTick) > SYNC_TIMEOUT_MS) {
        pos = 0;
        syncTick = now;
    }

    packet[pos++] = b;
    ack++;

    if (pos < 7) {
        char line[24];
        snprintf(line, sizeof(line), "ACK,%u\r\n", (unsigned)ack);
        tx_send(line);
        return;
    }

    uart_frames++;
    if (packet_valid()) {
        apply_date();
        App_TimeSync = 1;
        tx_send("TIME,OK\r\n");
    } else {
        App_TimeSync = 2;
        tx_send("TIME,INVALID\r\n");
    }
    syncState = SYNC_IDLE;
    pos = 0;
}

static void App_KeysScan(void)
{
    if (keyReq == 0) return;
    if (HAL_GetTick() - keyTick < 20) return;   /* main-loop debounce */
    keyTick = HAL_GetTick();

    if ((keyReq & 0x01) && HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_0) == GPIO_PIN_RESET) {
        if (++App_Hour == 24) App_Hour = 0;
    }
    if ((keyReq & 0x02) && HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_1) == GPIO_PIN_RESET) {
        if (++App_Minute == 60) App_Minute = 0;
    }
    if ((keyReq & 0x04) && HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_2) == GPIO_PIN_RESET) {
        if (++App_Second == 60) App_Second = 0;
    }
    keyReq = 0;
}

static void App_SegUpdate(void)
{
    ShowBuff[0] = App_Hour / 10;   ShowBuff[1] = App_Hour % 10;
    ShowBuff[2] = App_Minute / 10; ShowBuff[3] = App_Minute % 10;
    ShowBuff[4] = App_Second / 10; ShowBuff[5] = App_Second % 10;
}

static uint16_t center_x(const uint8_t *s, uint8_t sizey)
{
    uint16_t len = 0;
    const uint8_t *p = s;
    while (*p++) len++;
    uint16_t w = len * (sizey / 2);
    return (lcddev.width > w) ? (uint16_t)((lcddev.width - w) / 2) : 0;
}

static void App_RefreshTime(void)
{
    char buf[16];
    sprintf(buf, "%02d:%02d:%02d", App_Hour, App_Minute, App_Second);
    LCD_ShowString(80, 64, (u8 *)buf, RED, GREEN, 32, 0);
}

static void App_RefreshDate(void)
{
    char buf[40];
    /* Clear the whole date line first: short weekday must not leave old glyphs. */
    LCD_Fill(0, 100, lcddev.width, 116, WHITE);
    sprintf(buf, "20%02d-%02d-%02d %s",
            App_Year, App_Month, App_Day, WeekName[App_Week - 1]);
    if (App_TimeSync == 1)      strcat(buf, "  TIME OK");
    else if (App_TimeSync == 2) strcat(buf, "  TIME BAD");
    LCD_ShowString(center_x((u8 *)buf, 16), 100, (u8 *)buf, BLUE, WHITE, 16, 0);
}

static void App_RefreshSensor(void)
{
    if (dht11.valid) {
        uint8_t hInt = dht11.raw[0];
        uint8_t hDec = dht11.raw[1];
        uint8_t tInt = dht11.raw[2];
        uint8_t tDec = dht11.raw[3] & 0x7F;
        uint8_t neg  = dht11.raw[3] & 0x80;
        char buf[24];

        sprintf(buf, "Temp: %s%d.%d C", neg ? "-" : "", tInt, tDec);
        LCD_ShowString(16, 120, (u8 *)buf, WHITE, BLUE, 24, 0);
        sprintf(buf, "Humi: %d.%d %%RH", hInt, hDec);
        LCD_ShowString(16, 144, (u8 *)buf, WHITE, BLUE, 24, 0);
    }

    /* Status line: reflect the latest acquisition result; on failure the last
     * valid readings above are kept on the screen. */
    LCD_Fill(16, 208, 180, 224, BLUE);
    if (dht11.status == 0) {
        LCD_ShowString(16, 208, (u8 *)"DHT11: OK", WHITE, BLUE, 16, 0);
    } else {
        LCD_ShowString(16, 208, (u8 *)"DHT11: ERR", WHITE, BLUE, 16, 0);
    }
}

/**
  * @brief  Report a freshly completed DHT11 acquisition to the PC over USART1.
  *         A failed acquisition is reported as ERR (not disguised as zero),
  *         and the last valid reading is retained.
  */
static void App_ReportSensor(void)
{
    if (dht11.successes != lastSuccess) {
        lastSuccess = dht11.successes;
        lastFail    = dht11.failures;
        envSeq++;

        uint8_t hInt = dht11.raw[0];
        uint8_t hDec = dht11.raw[1];
        uint8_t tInt = dht11.raw[2];
        uint8_t tDec = dht11.raw[3] & 0x7F;
        uint8_t neg  = dht11.raw[3] & 0x80;
        char line[40];

        snprintf(line, sizeof(line), "ENV,%lu,%s%d.%d,%d.%d,OK\r\n",
                 (unsigned long)envSeq, neg ? "-" : "", tInt, tDec, hInt, hDec);
        tx_send(line);
    } else if (dht11.failures != lastFail) {
        lastFail    = dht11.failures;
        lastSuccess = dht11.successes;
        envSeq++;

        char line[32];
        snprintf(line, sizeof(line), "ERR,DHT11,%d\r\n", (int)dht11.status);
        tx_send(line);
    }
}

/* USER CODE END 0 */

/* ------------------------- Public application API ------------------------- */

void App_Init(void)
{
    char buf[24];

    LCD_Init();
    LCD_Clear(WHITE);
    LCD_Fill(0, 120, lcddev.width, lcddev.height, BLUE);

    /* Title: centered, y=24, 16 px, blue on white */
    LCD_ShowString(center_x((u8 *)"ENV Monitor + Clock Sync", 16), 24,
                   (u8 *)"ENV Monitor + Clock Sync", BLUE, WHITE, 16, 0);

    /* Placeholder sensor rows before the first valid acquisition */
    sprintf(buf, "Temp: --.- C");
    LCD_ShowString(16, 120, (u8 *)buf, WHITE, BLUE, 24, 0);
    sprintf(buf, "Humi: --.- %%RH");
    LCD_ShowString(16, 144, (u8 *)buf, WHITE, BLUE, 24, 0);

    DHT11_Init();

    App_SegUpdate();
    App_RefreshDate();
    App_RefreshTime();
}

void App_Task(void)
{
    /* Dequeue at most one byte per loop iteration */
    if (q_head != q_tail) {
        uint8_t b = q[q_tail];
        q_tail = (uint16_t)((q_tail + 1) % Q_LEN);
        App_ProcessByte(b);
    }

    /* Sync transaction deadline: reset to idle if no completion in time. */
    if (syncState == SYNC_DATE &&
        (uint32_t)(HAL_GetTick() - syncTick) > SYNC_TIMEOUT_MS) {
        syncState = SYNC_IDLE;
        pos = 0;
    }

    App_KeysScan();

    DHT11_Task();
    App_ReportSensor();
    App_RefreshSensor();

    App_SegUpdate();

    /* Time row redrawn only when h/m/s change */
    static uint8_t ls = 255, lm = 255, lh = 255;
    if (App_Second != ls || App_Minute != lm || App_Hour != lh) {
        ls = App_Second; lm = App_Minute; lh = App_Hour;
        App_RefreshTime();
    }

    if (App_DateFresh) {
        App_DateFresh = 0;
        App_RefreshDate();
    }
}

void App_RxIRQ(uint8_t b)
{
    uint16_t next = (uint16_t)((q_head + 1) % Q_LEN);
    if (next == q_tail) { uart_overflows++; return; }
    q[q_head] = b;
    q_head = next;
    uart_bytes++;
}

void App_OnSecond(void)
{
    if (++App_Second == 60) {
        App_Second = 0;
        if (++App_Minute == 60) {
            App_Minute = 0;
            if (++App_Hour == 24) App_Hour = 0;
        }
    }
}

void App_SegScan(uint8_t idx)
{
    if (idx > 5) return;
    uint8_t code = smgduan[ShowBuff[idx]];
    if (idx == 1 || idx == 3 || idx == 5) code &= 0x7F;   /* decimal point */
    *SEG_ADDR = ((uint16_t)smgwei[idx] << 8) | code;
}

void App_KeyISR(uint16_t pin)
{
    if (pin == GPIO_PIN_0)       keyReq |= 0x01;
    else if (pin == GPIO_PIN_1) keyReq |= 0x02;
    else if (pin == GPIO_PIN_2) keyReq |= 0x04;
}
