/*
 * power_state.h
 *
 * Operational power states for the Soksat collar.
 *
 *   Active     60 s uplink, all sensors, network-controlled ADR
 *   Low-Power  15 min uplink, temperature + battery only
 *   Emergency  60 min uplink, temperature + battery only, DR0/SF12
 *
 * The state is persisted in a dedicated flash page and restored at boot.
 * Applying the data-rate profile is left to the caller because it needs the
 * modem to be joined.
 */

#ifndef POWER_STATE_H
#define POWER_STATE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
  POWER_STATE_ACTIVE    = 0,
  POWER_STATE_LOW_POWER = 1,
  POWER_STATE_EMERGENCY = 2,
  POWER_STATE_COUNT     = 3
} power_state_t;

/**
 * @brief Load the persisted state, defaulting to Active on a bad record.
 *
 * Must be called after FLASH_IF is initialised.
 */
void PowerState_Init(void);

/**
 * @brief Persist a pending state change after the receive windows.
 *
 * @return true when a flash write was performed.
 */
bool PowerState_Process(void);

/**
 * @brief Select a power state.
 *
 * @param[in] state  POWER_STATE_ACTIVE / LOW_POWER / EMERGENCY
 *
 * @return false when @p state is out of range.
 */
bool PowerState_Set(uint8_t state);

/** @return the current state. */
power_state_t PowerState_Get(void);

/** @return the uplink period for the current state, seconds. */
uint32_t PowerState_GetPeriod(void);

/** @return true when the IMU should be sampled in this state. */
bool PowerState_UseImu(void);

/** @return true when @p state is a defined power state. */
bool PowerState_IsValid(uint8_t state);

/** @return true when a flash write is still pending. */
bool PowerState_IsDirty(void);

#ifdef __cplusplus
}
#endif

#endif /* POWER_STATE_H */
