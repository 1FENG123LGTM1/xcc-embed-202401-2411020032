/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    stm32f4xx_it.c
  * @brief   Interrupt Service Routines.
  *          EXTI0 : PE0 按键下降沿
  *          TIM6  : 1ms 应用节拍更新中断
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "stm32f4xx_it.h"
/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN TD */

/* USER CODE END TD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN PV */
extern TIM_HandleTypeDef htim6;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* External variables --------------------------------------------------------*/
/* USER CODE BEGIN EV */

/* USER CODE END EV */

/******************************************************************************/
/*           Cortex-M4 Processor Interruption and Exception Handlers          */
/******************************************************************************/
void NMI_Handler(void)
{
  /* USER CODE BEGIN NMI_Handler */

  /* USER CODE END NMI_Handler */
}

void HardFault_Handler(void)
{
  /* USER CODE BEGIN HardFault_Handler */
  while (1)
  {
  }
  /* USER CODE END HardFault_Handler */
}

void MemManage_Handler(void)
{
  /* USER CODE BEGIN MemManage_Handler */
  while (1)
  {
  }
  /* USER CODE END MemManage_Handler */
}

void BusFault_Handler(void)
{
  /* USER CODE BEGIN BusFault_Handler */
  while (1)
  {
  }
  /* USER CODE END BusFault_Handler */
}

void UsageFault_Handler(void)
{
  /* USER CODE BEGIN UsageFault_Handler */
  while (1)
  {
  }
  /* USER CODE END UsageFault_Handler */
}

void SVC_Handler(void)
{
  /* USER CODE BEGIN SVC_Handler */

  /* USER CODE END SVC_Handler */
}

void DebugMon_Handler(void)
{
  /* USER CODE BEGIN DebugMon_Handler */

  /* USER CODE END DebugMon_Handler */
}

void PendSV_Handler(void)
{
  /* USER CODE BEGIN PendSV_Handler */

  /* USER CODE END PendSV_Handler */
}

void SysTick_Handler(void)
{
  /* USER CODE BEGIN SysTick_Handler */
  HAL_IncTick();
  /* USER CODE END SysTick_Handler */
}

/******************************************************************************/
/* STM32F407 Peripheral Interrupt Handlers                                    */
/******************************************************************************/

/**
  * @brief EXTI0 中断：PE0 按键，交给 HAL_GPIO_EXTI_IRQHandler 清标志并回调
  */
void EXTI0_IRQHandler(void)
{
  /* USER CODE BEGIN EXTI0_IRQHandler 0 */

  /* USER CODE END EXTI0_IRQHandler 0 */
  HAL_GPIO_EXTI_IRQHandler(KEY_Pin);
  /* USER CODE BEGIN EXTI0_IRQHandler 1 */

  /* USER CODE END EXTI0_IRQHandler 1 */
}

/**
  * @brief TIM6 DAC 中断：TIM6 更新中断，1ms 应用节拍
  */
void TIM6_DAC_IRQHandler(void)
{
  /* USER CODE BEGIN TIM6_DAC_IRQHandler 0 */

  /* USER CODE END TIM6_DAC_IRQHandler 0 */
  HAL_TIM_IRQHandler(&htim6);
  /* USER CODE BEGIN TIM6_DAC_IRQHandler 1 */

  /* USER CODE END TIM6_DAC_IRQHandler 1 */
}

/* USER CODE BEGIN 1 */

/* USER CODE END 1 */
