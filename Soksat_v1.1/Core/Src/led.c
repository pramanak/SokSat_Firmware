/*
 * led.c
 *
 * GPIO glue for the status LED. The pattern lives in led_pattern.c.
 */

#include "led.h"

#include "app_clock.h"
#include "led_pattern.h"
#include "main.h"

#ifndef LED_GPIO_CLK_ENABLE
#define LED_GPIO_CLK_ENABLE()  __HAL_RCC_GPIOB_CLK_ENABLE()
#endif

static led_pattern_t s_pattern;
static bool          s_initialised;

static void led_write(bool on)
{
#if LED_GPIO_ACTIVE_HIGH
  HAL_GPIO_WritePin(LED_GPIO_PORT, LED_GPIO_PIN,
                    (on == true) ? GPIO_PIN_SET : GPIO_PIN_RESET);
#else
  HAL_GPIO_WritePin(LED_GPIO_PORT, LED_GPIO_PIN,
                    (on == true) ? GPIO_PIN_RESET : GPIO_PIN_SET);
#endif
}

void Led_Init(void)
{
  GPIO_InitTypeDef gpio = { 0 };

  LED_GPIO_CLK_ENABLE();

  gpio.Pin   = LED_GPIO_PIN;
  gpio.Mode  = GPIO_MODE_OUTPUT_PP;
  gpio.Pull  = GPIO_NOPULL;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LED_GPIO_PORT, &gpio);

  led_write(false);
  LedPattern_Init(&s_pattern);
  s_initialised = true;
}

bool Led_Beacon(uint8_t flashes)
{
  if (s_initialised == false)
  {
    Led_Init();
  }

  /* 0 means "use the default beacon"; the pattern itself rejects 0. */
  if (flashes == 0u)
  {
    flashes = LED_BEACON_DEFAULT_FLASHES;
  }

  if (LedPattern_Start(&s_pattern, flashes, AppClock_Ms()) == false)
  {
    return false;
  }

  led_write(true);
  return true;
}

void Led_Process(uint32_t now_ms)
{
  if (s_initialised == false)
  {
    return;
  }

  led_write(LedPattern_Process(&s_pattern, now_ms));
}

bool Led_IsActive(void)
{
  return LedPattern_IsActive(&s_pattern);
}

uint32_t Led_NextChangeMs(uint32_t now_ms)
{
  return LedPattern_NextChangeMs(&s_pattern, now_ms);
}
