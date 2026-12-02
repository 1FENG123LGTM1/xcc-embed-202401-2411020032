/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           main.h
  * @brief          实验4 PWM调光与按键控制呼吸灯
  *                 芯片: STM32F407ZET6
  *                 按键 K1 -> PE0, 上拉, 按下低电平, 下降沿外部中断
  *                 LED  L7 -> PF6, 低电平点亮, TIM10_CH1 (AF3) PWM 输出
  ******************************************************************************
  */
/* USER CODE END Header */

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/
#include "stm32f4xx_hal.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Exported types ------------------------------------------------------------*/
/* USER CODE BEGIN ET */

/* USER CODE END ET */

/* Exported constants --------------------------------------------------------*/
/* USER CODE BEGIN EC */

/* USER CODE END EC */

/* Exported macro ------------------------------------------------------------*/
/* USER CODE BEGIN EM */

/* USER CODE END EM */

/* Exported functions prototypes ---------------------------------------------*/
void Error_Handler(void);

/* USER CODE BEGIN EFP */

/* USER CODE END EFP */

/* Private defines -----------------------------------------------------------*/
/* 按键 K1：PE0，内部上拉，按下为低电平，下降沿外部中断 */
#define KEY_Pin              GPIO_PIN_0
#define KEY_GPIO_Port        GPIOE

/* LED L7：PF6 -> TIM10_CH1，AF3 复用功能输出，低电平点亮 */
#define LED_PWM_Pin          GPIO_PIN_6
#define LED_PWM_GPIO_Port    GPIOF

/* USER CODE BEGIN Private defines */

/* USER CODE END Private defines */

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */
