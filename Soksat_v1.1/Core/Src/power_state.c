/*
 * power_state.c
 *
 * Power-state policy and persistence for the Soksat collar.
 */

#include "power_state.h"

#include <stddef.h>
#include <string.h>

#ifndef POWER_STATE_HOST_TEST
#include "app_clock.h"
#include "flash_if.h"
#include "main.h"
#define POWER_STATE_TICK()  AppClock_Ms()
#else
/* Host tests provide this counter. */
extern uint32_t PowerState_TestTick;
#define POWER_STATE_TICK()  (PowerState_TestTick)
#endif

#define POWER_STATE_NVM_ADDRESS  0x0803E000UL
#define POWER_STATE_NVM_MAGIC    0x50575220UL /* "PWR " */

#define POWER_STATE_ACTIVE_PERIOD_S      60u
#define POWER_STATE_LOW_POWER_PERIOD_S   900u
#define POWER_STATE_EMERGENCY_PERIOD_S   3600u

typedef struct __attribute__((aligned(8)))
{
  uint32_t magic;
  uint8_t  state;
  uint8_t  valid;
  uint16_t reserved;
  uint32_t crc;
  uint32_t reserved2;
} power_state_nvm_t;

static power_state_t     s_state;
static bool              s_dirty;
static uint32_t          s_dirty_tick;
static power_state_nvm_t s_last_nvm;

static uint32_t crc32(const uint8_t *data, uint32_t len)
{
  uint32_t crc = 0xFFFFFFFFu;
  uint32_t i;
  uint8_t  bit;

  for (i = 0u; i < len; i++)
  {
    crc ^= data[i];
    for (bit = 0u; bit < 8u; bit++)
    {
      crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
  }

  return ~crc;
}

static bool power_nvm_read(power_state_nvm_t *rec)
{
#ifdef POWER_STATE_HOST_TEST
  (void)rec;
  return false;
#else
  return (FLASH_IF_Read(rec, (const void *)POWER_STATE_NVM_ADDRESS,
                        sizeof(*rec)) == FLASH_IF_OK);
#endif
}

static bool power_nvm_write(const power_state_nvm_t *rec)
{
#ifdef POWER_STATE_HOST_TEST
  (void)rec;
  return true;
#else
  power_state_nvm_t verify;

  if (FLASH_IF_Erase((void *)POWER_STATE_NVM_ADDRESS,
                     FLASH_IF_BUFFER_SIZE) != FLASH_IF_OK)
  {
    return false;
  }

  if (FLASH_IF_Write((void *)POWER_STATE_NVM_ADDRESS, rec,
                     sizeof(*rec)) != FLASH_IF_OK)
  {
    return false;
  }

  if (FLASH_IF_Read(&verify, (const void *)POWER_STATE_NVM_ADDRESS,
                    sizeof(verify)) != FLASH_IF_OK)
  {
    return false;
  }

  return (memcmp(&verify, rec, sizeof(verify)) == 0);
#endif
}

void PowerState_Init(void)
{
  power_state_nvm_t rec;

  s_state = POWER_STATE_ACTIVE;
  s_dirty = false;
  s_dirty_tick = 0u;
  memset(&s_last_nvm, 0, sizeof(s_last_nvm));

  if (power_nvm_read(&rec) == false)
  {
    return;
  }

  if ((rec.magic != POWER_STATE_NVM_MAGIC) || (rec.valid != 1u) ||
      (rec.state >= (uint8_t)POWER_STATE_COUNT))
  {
    return;
  }

  if (rec.crc != crc32((const uint8_t *)&rec,
                       (uint32_t)offsetof(power_state_nvm_t, crc)))
  {
    return;
  }

  s_state = (power_state_t)rec.state;
  s_last_nvm = rec;
}

bool PowerState_Process(void)
{
  power_state_nvm_t rec;

  if (s_dirty == false)
  {
    return false;
  }

  /* Defer the flash write past the downlink receive windows. */
  if ((uint32_t)(POWER_STATE_TICK() - s_dirty_tick) < 1000u)
  {
    return false;
  }

  if ((s_last_nvm.magic == POWER_STATE_NVM_MAGIC) &&
      (s_last_nvm.valid == 1u) &&
      (s_last_nvm.state == (uint8_t)s_state))
  {
    s_dirty = false;
    return false;
  }

  memset(&rec, 0, sizeof(rec));
  rec.magic = POWER_STATE_NVM_MAGIC;
  rec.state = (uint8_t)s_state;
  rec.valid = 1u;
  rec.crc = crc32((const uint8_t *)&rec,
                  (uint32_t)offsetof(power_state_nvm_t, crc));

  if (power_nvm_write(&rec) == false)
  {
    /* Keep the dirty flag so the next call retries. */
    return false;
  }

  s_last_nvm = rec;
  s_dirty = false;
  return true;
}

bool PowerState_Set(uint8_t state)
{
  if (PowerState_IsValid(state) == false)
  {
    return false;
  }

  if ((power_state_t)state == s_state)
  {
    return true;
  }

  s_state = (power_state_t)state;
  s_dirty = true;
  s_dirty_tick = POWER_STATE_TICK();
  return true;
}

power_state_t PowerState_Get(void)
{
  return s_state;
}

uint32_t PowerState_GetPeriod(void)
{
  switch (s_state)
  {
    case POWER_STATE_LOW_POWER:
      return POWER_STATE_LOW_POWER_PERIOD_S;

    case POWER_STATE_EMERGENCY:
      return POWER_STATE_EMERGENCY_PERIOD_S;

    case POWER_STATE_ACTIVE:
    default:
      return POWER_STATE_ACTIVE_PERIOD_S;
  }
}

bool PowerState_UseImu(void)
{
  return (s_state == POWER_STATE_ACTIVE);
}

bool PowerState_IsValid(uint8_t state)
{
  return (state < (uint8_t)POWER_STATE_COUNT);
}

bool PowerState_IsDirty(void)
{
  return s_dirty;
}
