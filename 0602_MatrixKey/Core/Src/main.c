/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : 实验2 矩阵键盘寄存器扫描与键值显示（BCD 灯显）
  *                   芯片: STM32F407ZET6
  *                   行线(输出): PE4(K1~K4)  PE5(K5~K8)  PE6(K9~K12)
  *                   列线(输入,上拉): PE0 PE1 PE2 PE3
  *                   LED: PF0~PF7, 键值 BCD 输出
  *                        十位 PF7~PF4, 个位 PF3~PF0
  * @attention      : 寄存器逐行扫描; 松手后保留键值显示; 无键全灭
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/* 本板 LED 为低电平点亮(共阳/灌电流): 置 0 亮, 置 1 灭。若你的板为高电平点亮, 改为 1 */
#define LED_ACTIVE_HIGH   0

/* 行线 PE4 PE5 PE6 位掩码 */
#define ROW_MASK   (GPIO_PIN_4 | GPIO_PIN_5 | GPIO_PIN_6)
/* 列线 PE0 PE1 PE2 PE3 位掩码 */
#define COL_MASK   (GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3)
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

/* USER CODE BEGIN PV */

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* 把 8 位灯显数据送 PF 口, 自动适配高/低电平点亮 */
static void Led_Show(uint8_t data)
{
#if LED_ACTIVE_HIGH
  GPIOF->ODR = data;                 /* 高电平点亮 */
#else
  GPIOF->ODR = (uint8_t)~data;       /* 低电平点亮 */
#endif
}

/* 当前行拉低, 其余行拉高; row=0->PE4, 1->PE5, 2->PE6 */
static void Row_Select(uint8_t row)
{
  uint32_t rowBit = 1UL << (row + 4);
  GPIOE->ODR = (GPIOE->ODR & ~ROW_MASK) | (ROW_MASK & ~rowBit);
}

/* 全部行线恢复高电平 */
static void Row_ReleaseAll(void)
{
  GPIOE->ODR |= ROW_MASK;
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */
  /* 3 行 x 4 列 键值表:
     行0(PE4): K1=1  K2=2  K3=3  K4=4
     行1(PE5): K5=5  K6=6  K7=7  K8=8
     行2(PE6): K9=9  K10=10 K11=11 K12=12 */
  const uint8_t KeyMap[3][4] = {
    {1,  2,  3,  4},
    {5,  6,  7,  8},
    {9, 10, 11, 12}
  };
  uint8_t KeyVal = 0;      /* 当前键值, 0 表示无键按下 */
  uint8_t row, col;
  uint32_t line;
  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  /* USER CODE BEGIN 2 */

  Led_Show(0x00);

  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* ---------- 寄存器逐行扫描 3x4 矩阵键盘 ---------- */
    for (row = 0; row < 3; row++)
    {
      Row_Select(row);

      HAL_Delay(1);   /* 等待电平稳定 */

      line = (GPIOE->IDR & COL_MASK);   /* 读列线 PE0~PE3 */

      if (line != COL_MASK)   /* 有列线被拉低, 本行有键按下 */
      {
        HAL_Delay(16);     /* 消抖 */
        line = (GPIOE->IDR & COL_MASK);
        if (line != COL_MASK)
        {
          /* 解析列号: PE0=0xE, PE1=0xD, PE2=0xB, PE3=0x7 */
          switch (line)
          {
            case 0x0E: col = 0; break;
            case 0x0D: col = 1; break;
            case 0x0B: col = 2; break;
            case 0x07: col = 3; break;
            default:   col = 0xFF; break;
          }

          if (col != 0xFF)
          {
            KeyVal = KeyMap[row][col];

            /* 等待按键释放, 避免连发; 释放后行线全部恢复高电平 */
            do {
              Row_ReleaseAll();
              HAL_Delay(1);
            } while ((GPIOE->IDR & COL_MASK) != COL_MASK);
            HAL_Delay(10);   /* 释放消抖 */
          }
          break;  /* 一行命中即退出扫描 */
        }
      }
    }

    Row_ReleaseAll();

    /* ---------- 键值 BCD 送 PF 口显示 ----------
       个位放低 4 位 PF3~PF0，十位放高 4 位 PF7~PF4
       K1=1   -> 0000 0001 -> PF0 亮
       K10=10 -> 0001 0000 -> PF4 亮(十位1)
    */
    if (KeyVal == 0)
    {
      Led_Show(0x00);                 /* 无键: 全灭 */
    }
    else
    {
      uint8_t tens  = KeyVal / 10;
      uint8_t units = KeyVal % 10;
      Led_Show((uint8_t)(((uint16_t)tens << 4) | units));
    }
  }
  /* USER CODE END WHILE */

  /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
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
    /* HSE 起振失败: 直接退回 HSI 16MHz, 避免死在 Error_Handler */
    RCC->CR |= RCC_CR_HSION;
    while ((RCC->CR & RCC_CR_HSIRDY) == 0) { }
    RCC->CFGR &= ~RCC_CFGR_SW;
    RCC->CFGR |= RCC_CFGR_SW_HSI;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI) { }
    HAL_InitTick(16000000);
  }
  else
  {
    /** Initializes the CPU, AHB and APB buses clocks
    */
    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                                |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;

    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
    {
      Error_Handler();
    }
  }
}

/* USER CODE BEGIN 4 */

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
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line number
  * @retval None
  */
void assert_failed(uint8_t *file, uint8_t *line)
{
  /* USER CODE BEGIN 6 */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
