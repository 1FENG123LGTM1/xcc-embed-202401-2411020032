/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    main.c
  * @brief   实验4 PWM调光与按键控制呼吸灯  STM32F407ZET6
  *
  * 硬件连接：
  *   LED  L7 : PF6 -> TIM10_CH1 (AF3)，低电平点亮，PWM 调光
  *   KEY  K1 : PE0，内部上拉，按下为低电平，下降沿外部中断
  *
  * 定时器：
  *   TIM6  : 84MHz, PSC=83,  ARR=999  -> 1 ms 应用节拍（更新中断）
  *   TIM10 : 168MHz, PSC=20, ARR=799  -> 10 kHz PWM，CCR1 范围 0..800
  *
  * 模式循环（每按下 K1 一次切换一档）：
  *   MODE_ON(0)     常亮：CCR1 保持 800
  *   MODE_BLINK(1)  闪烁：每 500 ms 在 CCR1=0/800 之间切换，周期约 1 s
  *   MODE_BREATH(2) 呼吸：每 5 ms 更新 CCR1，每次 ±步长，范围 0..800
  *
  * 结构：EXTI0 中断只记录候选事件；TIM6 1ms 节拍更新应用计时；
  *       主循环完成消抖、模式切换与按时间条件更新 CCR1；TIM10 硬件持续输出 PWM。
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
typedef enum
{
    MODE_ON = 0,      /* 常亮 */
    MODE_BLINK,       /* 闪烁 */
    MODE_BREATH       /* 呼吸 */
} LedModeTypeDef;
/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define PWM_MAX            800U    /* CCR1 上限(ARR=799)，占空比 100% */

#define BLINK_TOGGLE_MS    500U    /* 闪烁：每 500ms 翻转一次，完整周期约 1s */

#define BREATH_STEP_MS     5U      /* 呼吸：每 5ms 更新一次亮度 */
#define BREATH_STEP_2S     4U      /* 2s 基础版本：步长 4（0->800 共200步*5ms=1s） */
#define BREATH_STEP_4S     2U      /* 4s 验证版本：步长 2（任务4，不改 PWM/节拍） */

/* 呼吸周期选择：1 = 基础 2s 版本；0 = 任务4 的 4s 版本 */
#define BREATH_PERIOD_2S   1

#define KEY_DEBOUNCE_MS    20U     /* 连续 20ms 低电平确认按下；20ms 高电平确认释放 */
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN PV */
TIM_HandleTypeDef htim6;
TIM_HandleTypeDef htim10;

/* EXTI 候选事件标志：中断回调只置位，消抖与切换放在主循环 */
volatile uint8_t  s_key_event = 0;
/* TIM6 提供的 1ms 应用节拍计数 */
volatile uint32_t g_app_ms = 0;

static LedModeTypeDef s_mode = MODE_ON;   /* 上电默认常亮 */

static uint16_t s_ccr = PWM_MAX;           /* 当前 CCR1 比较值 */
static uint8_t  s_breath_dir = 1;         /* 1=变亮(增大) 0=变暗(减小) */
static uint32_t s_blink_tick = 0;
static uint8_t  s_blink_on = 1;
static uint32_t s_breath_tick = 0;

/* 按键消抖状态机 */
static GPIO_PinState s_last_stable = GPIO_PIN_SET;  /* 稳定电平，默认上拉为高 */
static uint32_t  s_stable_tick = 0;
static uint8_t   s_wait_release = 0;    /* 1=本次已触发，等待释放后才允许下次按下 */
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_TIM6_Init(void);
static void MX_TIM10_Init(void);

/* USER CODE BEGIN PFP */
static void Mode_Reset(void);
static void Key_Process(void);
static void Led_Process(void);
/* USER CODE END PFP */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{
    /* USER CODE BEGIN 1 */

    /* USER CODE END 1 */

    HAL_Init();

    /* USER CODE BEGIN Init */

    /* USER CODE END Init */

    SystemClock_Config();

    /* USER CODE BEGIN SysInit */

    /* USER CODE END SysInit */

    MX_GPIO_Init();
    MX_TIM6_Init();
    MX_TIM10_Init();

    /* USER CODE BEGIN 2 */
    HAL_TIM_Base_Start_IT(&htim6);                              /* 启动 1ms 节拍 */
    HAL_TIM_PWM_Start(&htim10, TIM_CHANNEL_1);                  /* 启动 PWM 输出 */
    __HAL_TIM_SET_COMPARE(&htim10, TIM_CHANNEL_1, PWM_MAX);    /* 上电默认常亮 */
    /* USER CODE END 2 */

    /* Infinite loop */
    /* USER CODE BEGIN WHILE */
    while (1)
    {
        Key_Process();    /* 取走事件、消抖、切换模式 */
        Led_Process();    /* 按当前模式非阻塞更新 CCR1 */
    }
    /* USER CODE END WHILE */
}

/**
  * @brief System Clock Configuration  外部 8MHz -> PLL -> 168MHz
  *        APB1 定时器 84MHz，APB2 定时器 168MHz
  * @retval None
  */
void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    RCC_OscInitStruct.HSEState = RCC_HSE_ON;
    RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    RCC_OscInitStruct.PLL.PLLM = 4;
    RCC_OscInitStruct.PLL.PLLN = 168;
    RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
    RCC_OscInitStruct.PLL.PLLQ = 4;
    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
    {
        Error_Handler();
    }

    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                                  RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;
    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
    {
        Error_Handler();
    }
}

/**
  * @brief GPIO Initialization
  *        PE0 按键：下降沿外部中断，上拉
  *        PF6 LED：TIM10_CH1 复用推挽输出 (AF3)
  * @retval None
  */
static void MX_GPIO_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();

    /* 按键 PE0：外部中断下降沿，内部上拉 */
    GPIO_InitStruct.Pin = KEY_Pin;
    GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
    GPIO_InitStruct.Pull = GPIO_PULLUP;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(KEY_GPIO_Port, &GPIO_InitStruct);

    /* LED PF6：TIM10_CH1 复用推挽输出，AF3 */
    GPIO_InitStruct.Pin = LED_PWM_Pin;
    GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    GPIO_InitStruct.Alternate = GPIO_AF3_TIM10;
    HAL_GPIO_Init(LED_PWM_GPIO_Port, &GPIO_InitStruct);

    /* EXTI0 中断优先级与使能 */
    HAL_NVIC_SetPriority(EXTI0_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
}

/**
  * @brief TIM6 Initialization  84MHz, PSC=83, ARR=999 -> 1ms 应用节拍
  * @retval None
  */
static void MX_TIM6_Init(void)
{
    htim6.Instance = TIM6;
    htim6.Init.Prescaler = 83;
    htim6.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim6.Init.Period = 999;
    htim6.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim6.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
    if (HAL_TIM_Base_Init(&htim6) != HAL_OK)
    {
        Error_Handler();
    }
}

/**
  * @brief TIM10 Initialization  168MHz, PSC=20, ARR=799 -> 10kHz PWM (CH1)
  *        PWM Mode1，Low 极性，CCR1 预装载；不使能 TIM10 中断
  * @retval None
  */
static void MX_TIM10_Init(void)
{
    TIM_OC_InitTypeDef sConfigOC = {0};

    htim10.Instance = TIM10;
    htim10.Init.Prescaler = 20;
    htim10.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim10.Init.Period = 799;
    htim10.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim10.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
    if (HAL_TIM_PWM_Init(&htim10) != HAL_OK)
    {
        Error_Handler();
    }

    sConfigOC.OCMode = TIM_OCMODE_PWM1;
    sConfigOC.Pulse = 0;
    sConfigOC.OCPolarity = TIM_OCPOLARITY_LOW;
    sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
    if (HAL_TIM_PWM_ConfigChannel(&htim10, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
    {
        Error_Handler();
    }

    /* 启用 CCR1 预装载 */
    __HAL_TIM_ENABLE_OCxPRELOAD(&htim10, TIM_CHANNEL_1);
}

/* USER CODE BEGIN 4 */

/**
  * @brief 切换模式后重置亮度、方向与计时基准，保证效果稳定可重复
  * @retval None
  */
static void Mode_Reset(void)
{
    s_blink_tick = g_app_ms;
    s_breath_tick = g_app_ms;
    s_breath_dir = 1;

    switch (s_mode)
    {
        case MODE_ON:
            s_blink_on = 1;
            s_ccr = PWM_MAX;
            break;

        case MODE_BLINK:
            s_blink_on = 0;          /* 从灭开始翻转 */
            s_ccr = 0;
            break;

        case MODE_BREATH:
            s_ccr = 0;
            s_breath_dir = 1;
            break;

        default:
            s_mode = MODE_ON;
            s_ccr = PWM_MAX;
            break;
    }
    __HAL_TIM_SET_COMPARE(&htim10, TIM_CHANNEL_1, s_ccr);
}

/**
  * @brief 按键处理：主循环按 1ms 节拍采样，20ms 消抖，确认一次按下后切换一档；
  *        连续按住只切换一次，确认释放后才允许下一次按下。
  * @retval None
  */
static void Key_Process(void)
{
    GPIO_PinState now = HAL_GPIO_ReadPin(KEY_GPIO_Port, KEY_Pin);

    /* 电平变化：连续保持 20ms 才采纳为稳定电平 */
    if (now != s_last_stable)
    {
        if ((g_app_ms - s_stable_tick) >= KEY_DEBOUNCE_MS)
        {
            s_last_stable = now;
        }
    }
    else
    {
        s_stable_tick = g_app_ms;
    }

    /* 稳定高电平（释放）后清除等待标志，允许下次按下 */
    if (s_last_stable == GPIO_PIN_SET)
    {
        s_wait_release = 0;
    }

    /* 取走并清零候选事件（单字节原子操作，短时关中断避免读写交错丢失） */
    __disable_irq();
    uint8_t event = s_key_event;
    s_key_event = 0;
    __enable_irq();

    if (event && !s_wait_release && s_last_stable == GPIO_PIN_RESET)
    {
        s_wait_release = 1;
        /* 循环切换：常亮 -> 闪烁 -> 呼吸 -> 常亮 */
        s_mode = (LedModeTypeDef)(((uint8_t)s_mode + 1) % 3U);
        Mode_Reset();
    }
}

/**
  * @brief 按当前模式非阻塞刷新 LED 亮度（CCR1）
  * @retval None
  */
static void Led_Process(void)
{
    switch (s_mode)
    {
        case MODE_ON:
            s_ccr = PWM_MAX;
            __HAL_TIM_SET_COMPARE(&htim10, TIM_CHANNEL_1, s_ccr);
            break;

        case MODE_BLINK:
            if ((g_app_ms - s_blink_tick) >= BLINK_TOGGLE_MS)
            {
                s_blink_tick = g_app_ms;
                s_blink_on = !s_blink_on;
                s_ccr = s_blink_on ? PWM_MAX : 0U;
                __HAL_TIM_SET_COMPARE(&htim10, TIM_CHANNEL_1, s_ccr);
            }
            break;

        case MODE_BREATH:
        {
#if BREATH_PERIOD_2S
            const uint16_t step = BREATH_STEP_2S;   /* 基础 2s 版本 */
#else
            const uint16_t step = BREATH_STEP_4S;   /* 任务4：4s 版本 */
#endif
            if ((g_app_ms - s_breath_tick) >= BREATH_STEP_MS)
            {
                s_breath_tick = g_app_ms;

                if (s_breath_dir)
                {
                    s_ccr += step;
                    if (s_ccr >= PWM_MAX)
                    {
                        s_ccr = PWM_MAX;
                        s_breath_dir = 0;
                    }
                }
                else
                {
                    if (s_ccr <= step)
                    {
                        s_ccr = 0;
                        s_breath_dir = 1;
                    }
                    else
                    {
                        s_ccr -= step;
                    }
                }
                __HAL_TIM_SET_COMPARE(&htim10, TIM_CHANNEL_1, s_ccr);
            }
            break;
        }

        default:
            s_mode = MODE_ON;
            break;
    }
}

/**
  * @brief EXTI 回调：只记录 PE0 候选事件，消抖与模式切换在主循环完成
  * @param GPIO_Pin 触发中断的引脚
  * @retval None
  */
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == KEY_Pin)
    {
        s_key_event = 1;
    }
}

/**
  * @brief TIM6 更新中断回调：维护 1ms 应用节拍计数
  * @param htim 定时器句柄
  * @retval None
  */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM6)
    {
        g_app_ms++;
    }
}
/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
    /* USER CODE BEGIN Error_Handler_Debug */
    __disable_irq();
    while (1)
    {
    }
    /* USER CODE END Error_Handler_Debug */
}

#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file  pointer to the source file name
  * @param  line  assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
    /* USER CODE BEGIN 6 */
    (void)file;
    (void)line;
    /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
