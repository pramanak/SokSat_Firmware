/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    lora_app.c
  * @author  MCD Application Team
  * @brief   Application of the LRWAN Middleware
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "platform.h"
#include "sys_app.h"
#include "app_clock.h"
#include "lora_app.h"
#include "stm32_seq.h"
#include "stm32_timer.h"
#include "utilities_def.h"
#include "app_version.h"
#include "Commissioning.h"
#include "subghz_phy_version.h"
#include "smtc_modem_api.h"
#include "smtc_modem_utilities.h"
#include "smtc_modem_hal.h"
#include "smtc_modem_relay_api.h"
#include "adc_if.h"
#include "CayenneLpp.h"
#include "sys_sensors.h"
#include "flash_if.h"
#include "lorawan_api.h"
#include "stm32_lpm.h"

/* USER CODE BEGIN Includes */
#include <string.h>
#include "data_packet.h"
#include "tx_plan.h"
#include "tx_retry.h"
#include "tx_buffer.h"
#include "downlink.h"
#include "time_sync.h"
#include "power_state.h"
#include "stm32_systime.h"
#include "sensor_manager.h"
#include "MPU6050.h"
#include "motion_buf.h"
#include "led.h"
#include "led_status.h"
#include "led_beacon.h"
/* USER CODE END Includes */

/* External variables ---------------------------------------------------------*/
extern RNG_HandleTypeDef hrng;
/* USER CODE BEGIN EV */

/* USER CODE END EV */

/* Private typedef -----------------------------------------------------------*/
/**
  * @brief LoRa State Machine states
  */
typedef enum TxEventType_e
{
  /**
    * @brief Appdata Transmission issue based on timer every TxDutyCycleTime
    */
  TX_ON_TIMER,
  /**
    * @brief Appdata Transmission external event plugged on OnSendEvent( )
    */
  TX_ON_EVENT
  /* USER CODE BEGIN TxEventType_t */

  /* USER CODE END TxEventType_t */
} TxEventType_t;

/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/**
  * LEDs period value of the timer in ms
  */
#define LED_PERIOD_TIME 500

/**
  * Join switch period value of the timer in ms
  */
#define JOIN_TIME 2000

/**
  * Uplink time interval in Certification mode is 10s (recommended value)
  */
#define CERT_TX_DUTYCYCLE   10

/**
  * Motion streaming while the IMU is sampled continuously.
  *
  * MOTION_STREAM_TX = 1 sends a 213-byte packet as soon as 17 samples are
  * buffered: at 25 Hz that is 680 ms of data. The LoRaWAN MAC still has to
  * open RX1/RX2 after every uplink, so the achieved cadence is about one
  * packet per 2.4 s and the ring drops the oldest samples. The MAC
  * duty-cycle check is disabled and the software budget is raised to match;
  * this is well above the AS923 1 % limit and is the requested behaviour.
  *
  * MOTION_STREAM_TX = 0 restores the legal scheduled cadence: one packet
  * every 40 s (90/h, 32.3 s, 91 % of the 36 s budget). Switch back before
  * regulatory sign-off.
  */
#ifndef MOTION_STREAM_TX
#define MOTION_STREAM_TX    1
#endif

#if MOTION_STREAM_TX
#define MOTION_TX_PERIOD_S  0u   /* not scheduled: sent when the ring is full */
#else
#define MOTION_TX_PERIOD_S  40u
#endif

/**
  * Stack id value (multistacks modem is not yet available)
  */
#define STACK_ID 0

/*---------------------------------------------------------------------------*/
/*                             LoRaWAN NVM configuration                     */
/*---------------------------------------------------------------------------*/
/**
  * @brief LoRaWAN NVM Flash address
  * @note last 2 sector of a 256kBytes device
  */
#define LORAWAN_NVM_BASE_ADDRESS        (0x0803F000UL)

#define SECURE_ELEMENT_CONTEXT_SIZE     0x2A0UL
#define MODEM_CONTEXT_SIZE              0x10UL
#define LORAWAN_CONTEXT_SIZE            0x28UL

#define ADDR_FLASH_LORAWAN_CONTEXT              LORAWAN_NVM_BASE_ADDRESS
#define ADDR_FLASH_MODEM_CONTEXT                (void *)(LORAWAN_NVM_BASE_ADDRESS + LORAWAN_CONTEXT_SIZE)
#define ADDR_FLASH_SECURE_ELEMENT_CONTEXT       (void *)(LORAWAN_NVM_BASE_ADDRESS + LORAWAN_CONTEXT_SIZE + MODEM_CONTEXT_SIZE)

/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/

/*!
 * @brief Stringify constants
 */
#define xstr( a ) str( a )
#define str( a ) #a

/*!
 * @brief Helper macro that returned a human-friendly message if a command does not return SMTC_MODEM_RC_OK
 *
 * @remark The macro is implemented to be used with functions returning a @ref smtc_modem_return_code_t
 *
 * @param[in] rc  Return code
 */

#define ASSERT_SMTC_MODEM_RC( rc_func )                                                     \
  do                                                                                        \
  {                                                                                         \
    smtc_modem_return_code_t rc = rc_func;                                                  \
    if( rc == SMTC_MODEM_RC_NOT_INIT )                                                      \
    {                                                                                       \
      APP_LOG(TS_OFF, VLEVEL_H,  "In %s - %s (line %d): %s\r\n", __FILE__, __func__, __LINE__,   \
              xstr( SMTC_MODEM_RC_NOT_INIT ) );                             \
    }                                                                                       \
    else if( rc == SMTC_MODEM_RC_INVALID )                                                  \
    {                                                                                       \
      APP_LOG(TS_OFF, VLEVEL_H,  "In %s - %s (line %d): %s\r\n", __FILE__, __func__, __LINE__,   \
              xstr( SMTC_MODEM_RC_INVALID ) );                              \
    }                                                                                       \
    else if( rc == SMTC_MODEM_RC_BUSY )                                                     \
    {                                                                                       \
      APP_LOG(TS_OFF, VLEVEL_H,  "In %s - %s (line %d): %s\r\n", __FILE__, __func__, __LINE__,   \
              xstr( SMTC_MODEM_RC_BUSY ) );                                 \
    }                                                                                       \
    else if( rc == SMTC_MODEM_RC_FAIL )                                                     \
    {                                                                                       \
      APP_LOG(TS_OFF, VLEVEL_H,  "In %s - %s (line %d): %s\r\n", __FILE__, __func__, __LINE__,   \
              xstr( SMTC_MODEM_RC_FAIL ) );                                 \
    }                                                                                       \
    else if( rc == SMTC_MODEM_RC_NO_TIME )                                                  \
    {                                                                                       \
      APP_LOG(TS_OFF, VLEVEL_L,  "In %s - %s (line %d): %s\r\n", __FILE__, __func__, __LINE__, \
              xstr( SMTC_MODEM_RC_NO_TIME ) );                            \
    }                                                                                       \
    else if( rc == SMTC_MODEM_RC_INVALID_STACK_ID )                                         \
    {                                                                                       \
      APP_LOG(TS_OFF, VLEVEL_H,  "In %s - %s (line %d): %s\r\n", __FILE__, __func__, __LINE__,   \
              xstr( SMTC_MODEM_RC_INVALID_STACK_ID ) );                     \
    }                                                                                       \
    else if( rc == SMTC_MODEM_RC_NO_EVENT )                                                 \
    {                                                                                       \
      APP_LOG(TS_OFF, VLEVEL_M,  "In %s - %s (line %d): %s\r\n", __FILE__, __func__, __LINE__,    \
              xstr( SMTC_MODEM_RC_NO_EVENT ) );                              \
    }                                                                                       \
  } while( 0 )

/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private function prototypes -----------------------------------------------*/

/**
  * @brief  LoRa End Node send request
  */
/**
  * @brief Send one uplink; returns true if the modem accepted the request.
  *
  * A rejected request (BUSY/FAIL/...) is a synchronous failure and is fed
  * straight into the retry backoff.
  */
static bool SendTxData(uint8_t port, bool forced);

/**
  * @brief Send one streamed motion frame when the ring is full.
  *
  * @return true when the modem accepted the uplink.
  */
static bool TrySendMotionUplink(void);

/**
  * @brief Build one of the four typed frames.
  *
  * Every frame is <= 16 bytes and carries a type byte and a Unix
  * timestamp, so the backend never has to infer either from length or
  * arrival time.
  *
  * @return payload length, or 0 on encode failure
  */
static uint8_t BuildTempPayload(uint8_t *dst, uint8_t counter);
static uint8_t BuildMotionPayload(uint8_t *dst, uint8_t counter);
static uint8_t BuildActivityPayload(uint8_t *dst, uint8_t counter);
static uint8_t BuildStatusPayload(uint8_t *dst, uint8_t counter);

/**
  * @brief Fold one IMU sample into the activity summary.
  */
static void Activity_Accumulate(int16_t ax, int16_t ay, int16_t az);

/**
  * @brief Read one IMU sample into the continuous-sampling buffer.
  */
static void MotionSampleOnce(void);

/** @brief 40 ms timer callback: work is done in the main loop, not the ISR. */
static void OnSampleTimer(void *context);

/**
  * @brief Parse and dispatch an FPort 2 command frame.
  */
static void HandleDownlink(const uint8_t *payload, uint8_t size, uint8_t fport);

/**
  * @brief Queue an FPort 3 ACK and try to hand it to the modem immediately.
  */
static bool QueueAck(uint8_t opcode, uint8_t seq, uint8_t result,
                     const uint8_t *data, uint8_t data_len);

/**
  * @brief Retry a queued ACK when the radio becomes available.
  */
static bool TrySendPendingAck(void);

/**
  * @brief Ask the network server for LoRaWAN MAC time (DeviceTimeReq).
  */
static bool RequestNetworkTime(void);

/**
  * @brief Apply the data-rate profile for the current power state.
  */
static void ApplyAdrProfile(void);

/**
  * @brief Arm the modem alarm for the next jittered periodic uplink
  */
static void ScheduleNextUplink(void);

/**
  * @brief Handle a failed uplink: park the payload, record it and arm the
  *        backoff retry.
  *
  * @param reason tx_drop_reason_t tag describing how the TX failed
  */
static void HandleTxFailure(tx_drop_reason_t reason);
#if defined (LOW_POWER_DISABLE) && (LOW_POWER_DISABLE == 0)
/**
  * @brief  Sleep timer callback function
  * @param  context ptr
  */
static void OnSleepTimerEvent(void *context);
#endif /* (LOW_POWER_DISABLE) && (LOW_POWER_DISABLE == 0) */

/**
  * @brief User callback for event
  *
  *  This callback is called every time an event ( see smtc_modem_event_t ) appears in the modem.
  *  Several events may have to be read from the modem when this callback is called.
  */
static void EventCallback(void);

/*!
 * Restore the NVM Data context from the Flash
 *
* @param [in]  ctx_type   Type of modem context that need to be restored
* @param [in]  offset     Memory offset after ctx_type address
* @param [out] buffer     Buffer pointer to write to
* @param [in]  size       Buffer size to read in bytes
*/
static void RestoreContext(const modem_context_type_t ctx_type, uint32_t offset, uint8_t *buffer, const uint32_t size);
/*!
 * Store the NVM Data context to the Flash
 *
* @param [in] ctx_type   Type of modem context that need to be saved
* @param [in] offset     Memory offset after ctx_type address
* @param [in] buffer     Buffer pointer to write from
* @param [in] size       Buffer size to write in bytes
*/
static void StoreContext(const modem_context_type_t ctx_type, uint32_t offset, const uint8_t *buffer,
                         const uint32_t size);
/*!
 * Get Random value using the RNG module
 *
 * \retval value  Return the random value
 */
static uint32_t GetRandomValue(void);

/*!
 * Will be called to reset the system
 * \note Compliance test protocol callbacks used when TS001-1.0.4 + TS009 1.0.0 are defined
 */
static void SystemReset(void);

/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private variables ---------------------------------------------------------*/

/**
  * @brief LoRaWAN User credentials
  */
static uint8_t user_dev_eui[8]      = FORMAT32_KEY(LORAWAN_DEVICE_EUI);
static uint8_t user_join_eui[8]     = FORMAT32_KEY(LORAWAN_JOIN_EUI);
static uint8_t user_gen_app_key[16] = FORMAT_KEY(LORAWAN_GEN_APP_KEY);
static uint8_t user_app_key[16]     = FORMAT_KEY(LORAWAN_APP_KEY);
/**
  * @brief  Buffer for rx payload
  */
static uint8_t                  rx_payload[SMTC_MODEM_MAX_LORAWAN_PAYLOAD_LENGTH] = { 0 };

/**
  * @brief  Size of the payload in the rx_payload buffer
  */
static uint8_t                  rx_payload_size = 0;

/**
  * @brief  Metadata of downlink
  */
static smtc_modem_dl_metadata_t rx_metadata     = { 0 };

/**
  * @brief  Remaining downlink payload in modem
  */
static uint8_t                  rx_remaining    = 0;

/**
  * @brief  Flag for button status
  */
static volatile bool user_button_is_press = false;

/**
  * @brief LoRaWAN Certification Mode
  */
static bool CertMode = LORAWAN_CERTIFICATION_MODE;

/**
  * @brief Periodic uplink scheduler (60s nominal, +/-10% jitter)
  *
  * Owned here so that arming the modem alarm is decoupled from actually
  * transmitting: a manual button-triggered uplink must not reset the
  * periodic schedule.
  */
static tx_plan_t tx_plan;

/**
  * @brief Autonomous status patterns: failed join and emergency state.
  */
static led_status_t led_status;

/**
  * @brief One-minute locating campaign started by an LED_BEACON downlink.
  */
static led_beacon_t led_beacon;

/**
  * @brief True after a JOINFAIL and until the next JOINED.
  *
  * Set only by a real failure, so a normal boot or first join stays dark.
  */
static bool join_failed;

/**
  * @brief Retry state for failed uplinks (exponential backoff, never gives up)
  *
  * Shares the single modem alarm with tx_plan: a failure displaces the
  * planned slot with a backoff delay, and the next successful transmission
  * re-arms the plan.
  */
static tx_retry_t tx_retry;

/**
  * @brief RAM buffer holding payloads that failed to transmit
  */
static tx_buffer_t tx_buffer;

/**
  * @brief Activity summary accumulator
  *
  * The IMU frame is one sample, so the grazing summary is built from the
  * samples taken since the previous activity frame: head-down share,
  * mean deviation from 1 g, movement events, head-down bouts and the
  * peak-to-peak swing.
  */
typedef struct
{
  uint16_t samples;
  uint16_t head_down;
  uint32_t deviation_sum_mg;
  uint16_t events;
  uint8_t  bouts;
  uint16_t mag_min_mg;
  uint16_t mag_max_mg;
  bool     last_head_down;
} activity_acc_t;

static activity_acc_t activity_acc;

/**
  * @brief Last downlink radio metadata, reported in the status frame.
  */
static int8_t last_rssi_dbm;
static int8_t last_snr_quarter_db;

/**
  * @brief AppClock at boot, for the uptime field of the status frame.
  */
static uint32_t boot_ms;

/**
  * @brief Continuous 25 Hz sampling state
  *
  * A 40 ms timer sets sample_due and the main loop performs the I2C read,
  * so no blocking transaction runs in interrupt context.
  */
static motion_buf_t motion_buf;
static UTIL_TIMER_Object_t SampleTimer;
static volatile bool sample_due;

/**
  * @brief Copy of the payload most recently handed to the modem
  *
  * TXDONE arrives asynchronously, long after SendTxData() returned, so the
  * bytes must be kept somewhere to be parked in tx_buffer on a NOT_SENT
  * outcome. Sized for the largest frame the typed formats can produce.
  */
static uint8_t last_payload[DATA_PACKET_SIZE_MOTION];
static uint8_t last_payload_len;

/**
  * @brief True while a streamed motion frame is in flight.
  *
  * Its samples are never retried or parked: the ring always holds the
  * newest window, so a late frame would be stale. A plan frame waiting for
  * the radio is left due instead of failing when this is set.
  */
static bool motion_in_flight;

/** @brief Per-type counter for streamed motion frames. */
static uint8_t motion_counter;

/**
  * @brief Pending FPort 3 acknowledgement.
  *
  * A downlink can arrive while the modem is still finishing the previous
  * uplink or while the regional duty cycle is exhausted. The ACK is kept
  * here and retried until the modem accepts it.
  */
static uint8_t  pending_ack[DOWNLINK_ACK_MAX];
static uint8_t  pending_ack_len;
static bool     pending_ack_valid;
static uint32_t pending_ack_last_try_ms;

/**
  * @brief Monotonic time of the last completed uplink.
  *
  * DeviceTimeAns carries the GPS time at the *end of the DeviceTimeReq
  * uplink*, not at the time the answer is received. The answer always
  * arrives in the RX window of that uplink, so the elapsed time since the
  * last TXDONE is exactly the correction to apply before anchoring the
  * clock; without it the wall clock is one RX window (~6 s) behind.
  */
static uint32_t last_tx_done_ms;
static bool     last_tx_done_valid;

/**
  * @brief Uplink requested by an event callback.
  *
  * Event callbacks must not perform the multi-hundred-millisecond sensor
  * read: the modem timestamps the TX task when smtc_modem_request_uplink()
  * is called, and by the time the callback returns the task can already be
  * in the past and be rejected as NOT_SENT. The callback only sets these
  * flags; LoRaWAN_Process() builds and requests the uplink outside the
  * modem engine.
  */
static bool tx_pending;
static bool tx_pending_schedule;
static bool tx_pending_forced;

#if defined (LOW_POWER_DISABLE) && (LOW_POWER_DISABLE == 0)
/**
  * @brief Timer to handle the sleep time
  */
static UTIL_TIMER_Object_t SleepTimer;
#endif /* (LOW_POWER_DISABLE) && (LOW_POWER_DISABLE == 0) */

/**
  * Temp buffer to store a FLASH page in RAM when partial replacement is needed
  */
static uint8_t FLASH_RAM_buffer[FLASH_IF_BUFFER_SIZE];

/**
  * @brief Handler Callbacks
  */
static Callbacks_t Callbacks =
{
  .EventCallback =                EventCallback,
  .RestoreContext =               RestoreContext,
  .StoreContext =                 StoreContext,
  .GetRandomValue =               GetRandomValue,
  .GetBatteryLevel =              GetBatteryLevel,
  .GetTemperatureLevel =          GetTemperatureLevel,
  .SystemReset =                  SystemReset,
};

/* USER CODE BEGIN PV */

/* USER CODE END PV */

/* Exported functions ---------------------------------------------------------*/
/* USER CODE BEGIN EF */

/* USER CODE END EF */

/*
 * -----------------------------------------------------------------------------
 * --- PUBLIC FUNCTIONS DEFINITION ---------------------------------------------
 */

void LoRaWAN_Init(void)
{
  /* USER CODE BEGIN LoRaWAN_Init_LV */

  /* USER CODE END LoRaWAN_Init_LV */

  /* USER CODE BEGIN LoRaWAN_Init_1 */

  /* USER CODE END LoRaWAN_Init_1 */

  if (FLASH_IF_Init(FLASH_RAM_buffer) != FLASH_IF_OK)
  {
    Error_Handler();
  }

#if defined (LOW_POWER_DISABLE) && (LOW_POWER_DISABLE == 0)
  UTIL_TIMER_Create(&SleepTimer, LED_PERIOD_TIME, UTIL_TIMER_ONESHOT, OnSleepTimerEvent, NULL);
#endif /* (LOW_POWER_DISABLE) && (LOW_POWER_DISABLE == 0) */
  /* Init the Lora Stack*/
  /* Init the modem and use EventCallback as event callback, please note that the callback will be */
  /* called immediately after the first call to smtc_modem_run_engine because of the reset detection */
  smtc_modem_init(&Callbacks);

  /* Certification mode is disabled by default. It can be enabled setting LORAWAN_CERTIFICATION_MODE to true */
  smtc_modem_set_certification_mode(STACK_ID, CertMode);

  /* BSP crystal accurrancy could be set to a different value. By default it is 10. */
  smtc_modem_set_crystal_error_ppm(BSP_CRYSTAL_ERROR);

  /* Failed uplinks: exponential backoff, never gives up. */
  TxRetry_Init(&tx_retry);

  /* Dropped payloads are parked in RAM, tagged, instead of being lost. */
  TxBuffer_Init(&tx_buffer);
  last_payload_len = 0;

  /* Activity summary starts empty; it is filled by the motion frames. */
  memset(&activity_acc, 0, sizeof(activity_acc));
  boot_ms = AppClock_Ms();
  last_rssi_dbm = 0;
  last_snr_quarter_db = 0;

  /* Restore the persisted wall-clock anchor. The RTC/timer subsystem and
   * FLASH_IF are already initialised by this point. */
  TimeSync_Init();

  /* Restore the saved power state and apply its uplink period. */
  PowerState_Init();

  /* Status LED: the downlink beacon and the autonomous status patterns
   * (failed join, emergency) drive it from the main loop. */
  Led_Init();
  LedStatus_Init(&led_status, AppClock_Ms());
  LedBeacon_Init(&led_beacon, AppClock_Ms());
  join_failed = false;

  /* Transmission plan: the IMU stream is not scheduled (MOTION_TX_PERIOD_S
   * is 0 while streaming); temperature, activity and status keep their own
   * periods. The IMU is only read in the active state, so the motion stream
   * is disabled otherwise. */
  TxPlan_Init(&tx_plan, AppClock_Ms(), MOTION_TX_PERIOD_S,
              smtc_modem_hal_get_random_nb_in_range(0, 999));

#if MOTION_STREAM_TX
  /* Let the MAC schedule faster than the 1 % check and raise the software
   * budget to match. Restore both with MOTION_STREAM_TX = 0. */
  (void)smtc_modem_debug_set_duty_cycle_state(false);
  TxPlan_SetGuard(&tx_plan, 2500u);
  TxPlan_SetBudget(&tx_plan, 3600000u);
#endif

  /* Continuous 25 Hz sampling: the timer only flags work, the main loop
   * performs the I2C read. */
  MotionBuf_Init(&motion_buf,
                 (uint16_t)(AppClock_Ms() / DATA_PACKET_MOTION_TICK_MS));
  sample_due = false;
  (void)UTIL_TIMER_Create(&SampleTimer, DATA_PACKET_MOTION_TICK_MS,
                          UTIL_TIMER_PERIODIC, OnSampleTimer, NULL);
  if (PowerState_UseImu() == true)
  {
    (void)UTIL_TIMER_Start(&SampleTimer);
  }

  /* Arm the first slot. A restored LoRaWAN session does not emit JOINED,
   * so without this the collar would sleep forever after a warm reboot. */
  {
    smtc_modem_status_mask_t status = 0;

    (void)smtc_modem_get_status(STACK_ID, &status);
    if ((status & SMTC_MODEM_STATUS_JOINED) == SMTC_MODEM_STATUS_JOINED)
    {
      ScheduleNextUplink();
    }
  }

  /* USER CODE BEGIN LoRaWAN_Init_Last */

  /* USER CODE END LoRaWAN_Init_Last */
}

void LoRaWAN_Process(void)
{
  uint32_t sleep_time_ms = 0;
  /* Check button */
  if (user_button_is_press == true)
  {
    user_button_is_press = false;

    smtc_modem_status_mask_t status_mask = 0;
    smtc_modem_get_status(STACK_ID, &status_mask);
    /* Check if the device has already joined a network */
    if ((status_mask & SMTC_MODEM_STATUS_JOINED) == SMTC_MODEM_STATUS_JOINED)
    {
      /* Send packet */
      SendTxData(LORAWAN_USER_APP_PORT, true);
    }
  }

  /* Advance the status-LED pattern. */
  Led_Process(AppClock_Ms());

  /* Continuous sampling: the 40 ms timer only sets the flag; the I2C read
   * happens here, outside interrupt context. */
  if (sample_due == true)
  {
    sample_due = false;
    MotionSampleOnce();
  }

  /* Modem process launch */
  sleep_time_ms = smtc_modem_run_engine();

  /* Event callbacks only set this flag. The sensor read and the uplink
   * request run here, outside the modem engine, so the TX task is
   * timestamped with the current time when it is enqueued. */
  if (tx_pending == true)
  {
    bool forced = tx_pending_forced;

    tx_pending = false;
    tx_pending_forced = false;

    if (SendTxData(LORAWAN_USER_APP_PORT, forced) == true)
    {
      if (tx_pending_schedule == true)
      {
        tx_pending_schedule = false;
        ScheduleNextUplink();
      }
    }
    else
    {
      /* Nothing was due, or the modem rejected the request. Re-arm the
       * plan so the alarm is never left unarmed. */
      if (forced == false)
      {
        ScheduleNextUplink();
      }
      tx_pending_schedule = false;
    }
  }

  /* A command ACK may have been queued while the radio was busy. */
  (void)TrySendPendingAck();

  /* Process the TX/ACK tasks enqueued above (and any other pending task)
   * before returning to the application loop. */
  sleep_time_ms = smtc_modem_run_engine();

  /* 25 Hz stream: a full 17-row ring leaves as soon as the radio is free. */
  (void)TrySendMotionUplink();

  /* Persist a fresh time anchor once the receive windows have passed. */
  (void)TimeSync_Process();

  /* Re-request network time every hour: the LSE drifts ~1.7 s/day, so a
   * one-off sync at join would leave the +/-2 s target after about a day. */
  if (TimeSync_RequestDue() == true)
  {
    smtc_modem_status_mask_t status = 0;

    (void)smtc_modem_get_status(STACK_ID, &status);
    if ((status & SMTC_MODEM_STATUS_JOINED) == SMTC_MODEM_STATUS_JOINED)
    {
      if (RequestNetworkTime() == true)
      {
        TimeSync_OnRequestSent();
      }
      else
      {
        TimeSync_OnRequestDeferred();
      }
    }
  }

  /* Persist a pending power-state change the same way. */
  (void)PowerState_Process();

  /* Do not sleep for a full uplink period while an ACK or a flash write is
   * pending: retry/write every second. */
  if (((pending_ack_valid == true) || (TimeSync_IsDirty() == true) ||
       (PowerState_IsDirty() == true)) && (sleep_time_ms > 1000u))
  {
    sleep_time_ms = 1000u;
  }

  /* A locating beacon repeats its burst for one minute after the downlink.
   * Poll it before the status patterns so it always wins. */
  {
    uint8_t flashes = LedBeacon_Poll(&led_beacon, AppClock_Ms(),
                                     Led_IsActive());

    if (flashes != 0u)
    {
      (void)Led_Beacon(flashes);
    }
  }

  /* Autonomous LED status: a failed join or the emergency power state needs
   * no downlink. The beacon campaign has priority; this only fills the gaps
   * while the LED is idle. */
  {
    uint32_t now_ms  = AppClock_Ms();
    uint8_t  flashes = LedStatus_Poll(&led_status, now_ms, join_failed,
                                      (PowerState_Get() ==
                                       POWER_STATE_EMERGENCY),
                                      Led_IsActive());

    if (flashes != 0u)
    {
      (void)Led_Beacon(flashes);
    }
  }

  /* Keep the loop running while the LED is flashing, wake up for the next
   * beacon burst, and for the next status pattern when one is armed. */
  if (Led_IsActive() == true)
  {
    uint32_t until = Led_NextChangeMs(AppClock_Ms());

    if ((sleep_time_ms == 0u) || (sleep_time_ms > until))
    {
      sleep_time_ms = until;
    }
  }
  else if (LedBeacon_IsActive(&led_beacon) == true)
  {
    uint32_t until = LedBeacon_NextChangeMs(&led_beacon, AppClock_Ms());

    if ((sleep_time_ms == 0u) || (sleep_time_ms > until))
    {
      sleep_time_ms = until;
    }
  }
  else if (LedStatus_IsArmed(&led_status) == true)
  {
    uint32_t until = LedStatus_NextChangeMs(&led_status, AppClock_Ms());

    if ((sleep_time_ms == 0u) || (sleep_time_ms > until))
    {
      sleep_time_ms = until;
    }
  }

  /* Atomically check sleep conditions (button was not pressed and no modem flags pending) */

  if ((user_button_is_press == false) && (smtc_modem_is_irq_flag_pending() == false))
  {
    if (sleep_time_ms > 0)
    {
#if defined (LOW_POWER_DISABLE) && (LOW_POWER_DISABLE == 0)
      UTIL_TIMER_SetPeriod(&SleepTimer, sleep_time_ms);
      UTIL_TIMER_Start(&SleepTimer);
      /* The trace hooks disable Stop mode before a UART write and only
       * re-enable it on the next write attempt with an empty queue, so a
       * quiet period would keep the node in Sleep instead of STOP2.  The
       * trace driver is blocking, so it is safe to re-enable Stop here. */
      UTIL_LPM_SetStopMode((1 << CFG_LPM_UART_TX_Id), UTIL_LPM_ENABLE);
      UTIL_LPM_EnterLowPower();

      /* Service the modem immediately after waking. The radio planner's
       * receive task has a 100 ms margin, while the sensor reads in the
       * main loop take several hundred milliseconds and would otherwise
       * let the task go stale. */
      (void)smtc_modem_run_engine();
#endif
    }
  }

}

static void SystemReset(void)
{
  /* USER CODE BEGIN SystemReset_1 */

  /* USER CODE END SystemReset_1 */
  __disable_irq();
  HAL_NVIC_SystemReset();   /* Restart system */
  /* USER CODE BEGIN SystemReset_Last */

  /* USER CODE END SystemReset_Last */
}

static uint32_t GetRandomValue(void)
{
  uint32_t rand_nb = 0;
  // Init and enable RNG
  hrng.Instance = RNG;
  hrng.Init.ClockErrorDetection = RNG_CED_ENABLE;

  if (HAL_RNG_Init(&hrng) != HAL_OK)
  {
    Error_Handler();
  }

  // Wait for data ready interrupt: 42+4 RNG clock cycles
  if (HAL_RNG_GenerateRandomNumber(&hrng, &rand_nb) != HAL_OK)
  {
    Error_Handler();
  }

  // Disable RNG
  HAL_RNG_DeInit(&hrng);

  return rand_nb;
}

static void RestoreContext(const modem_context_type_t ctx_type, uint32_t offset, uint8_t *buffer,
                           const uint32_t size)
{
  /* Offset is only used for fuota and store and forward purpose and for multistack features. To avoid ram consumption */
  /* the use of hal_flash_read_modify_write is only done in these cases */
  /* USER CODE BEGIN RestoreContext_1 */
  (void)size;

  /* USER CODE END RestoreContext_1 */
  FLASH_IF_StatusTypedef ret_status = FLASH_IF_OK;
  switch (ctx_type)
  {
    case CONTEXT_MODEM:
      ret_status = FLASH_IF_Read(buffer, ADDR_FLASH_MODEM_CONTEXT, MODEM_CONTEXT_SIZE);
      break;
    case CONTEXT_LORAWAN_STACK:
      ret_status = FLASH_IF_Read(buffer, (void *)((uint32_t)(ADDR_FLASH_LORAWAN_CONTEXT + offset)), LORAWAN_CONTEXT_SIZE);
      break;
    case CONTEXT_SECURE_ELEMENT:
      ret_status = FLASH_IF_Read(buffer, ADDR_FLASH_SECURE_ELEMENT_CONTEXT, SECURE_ELEMENT_CONTEXT_SIZE);
      break;
    default:
      break;
  }
  if (ret_status != 0)
  {
    APP_LOG(TS_OFF, VLEVEL_M, "restore ctx type %d, FLASH_IF return: %d\r\n", ctx_type, ret_status);
  }
  /* USER CODE BEGIN RestoreContext_Last */

  /* USER CODE END RestoreContext_Last */
}

static void StoreContext(const modem_context_type_t ctx_type, uint32_t offset, const uint8_t *buffer,
                         const uint32_t size)
{
  /* USER CODE BEGIN StoreContext_1 */
  (void)offset;
  (void)size;

  /* USER CODE END StoreContext_1 */
  FLASH_IF_StatusTypedef ret_status = FLASH_IF_OK;
  /* Offset is only used for fuota and store and forward purpose and for multistack features. To avoid ram consumption
   * the use of hal_flash_read_modify_write is only done in these cases */
  switch (ctx_type)
  {
    case CONTEXT_MODEM:
    {
      ret_status = FLASH_IF_Write(ADDR_FLASH_MODEM_CONTEXT, (const void *)buffer, MODEM_CONTEXT_SIZE);
    }

    break;
    case CONTEXT_LORAWAN_STACK:
    {
      ret_status = FLASH_IF_Write((void *)ADDR_FLASH_LORAWAN_CONTEXT, (const void *)buffer, (uint32_t)LORAWAN_CONTEXT_SIZE);
    }
    break;
    case CONTEXT_SECURE_ELEMENT:
    {
      ret_status = FLASH_IF_Write(ADDR_FLASH_SECURE_ELEMENT_CONTEXT, (const void *)buffer, SECURE_ELEMENT_CONTEXT_SIZE);
    }
    break;

    default:
      break;
  }
  if (ret_status != 0)
  {
    APP_LOG(TS_OFF, VLEVEL_M, "store ctx type %d, FLASH_IF return: %d\r\n", ctx_type, ret_status);
  }
  /* USER CODE BEGIN StoreContext_Last */

  /* USER CODE END StoreContext_Last */
}

static void EventCallback(void)
{
  smtc_modem_event_t current_event;
  uint8_t            event_pending_count;
  uint8_t            stack_id = STACK_ID;
  smtc_modem_status_mask_t status_mask = 0;

  /* Continue to read modem event until all event has been processed */
  do
  {
    /* Read modem event */
    ASSERT_SMTC_MODEM_RC(smtc_modem_get_event(&current_event, &event_pending_count));

    switch (current_event.event_type)
    {
      case SMTC_MODEM_EVENT_RESET:
        APP_LOG(TS_OFF, VLEVEL_M, "Event received: RESET\r\n");

        /* A reset starts a fresh join attempt: nothing to report yet. */
        join_failed = false;

        GetUniqueId(user_dev_eui);

        /* Set user credentials */
        ASSERT_SMTC_MODEM_RC(smtc_modem_set_deveui(stack_id, user_dev_eui));
        ASSERT_SMTC_MODEM_RC(smtc_modem_set_joineui(stack_id, user_join_eui));
        ASSERT_SMTC_MODEM_RC(smtc_modem_set_appkey(stack_id, user_gen_app_key));
        ASSERT_SMTC_MODEM_RC(smtc_modem_set_nwkkey(stack_id, user_app_key));

        /* Set user region */
        ASSERT_SMTC_MODEM_RC(smtc_modem_set_region(stack_id, ACTIVE_REGION));

        /* Print Security material */
        SecureElementPrintKeys(stack_id);
        CertMode = (smtc_modem_is_certification_port_disabled(STACK_ID)) ? 0 : CertMode;
        if (CertMode == false)
        {
          /* Schedule a Join LoRaWAN network */
          ASSERT_SMTC_MODEM_RC(smtc_modem_join_network(stack_id));
        }
        break;

      case SMTC_MODEM_EVENT_ALARM:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: ALARM\r\n");
        if (CertMode == true)
        {
          ASSERT_SMTC_MODEM_RC(smtc_modem_alarm_clear_timer());
        }
        else
        {
          (void)smtc_modem_get_status(STACK_ID, &status_mask);

          if ((status_mask & SMTC_MODEM_STATUS_JOINED) != 0u)
          {
            /* Request the uplink outside the modem engine; SendTxData
             * reads sensors for several hundred milliseconds. The
             * periodic schedule is re-armed only after acceptance. */
            tx_pending = true;
            tx_pending_schedule = true;
          }
          else if ((status_mask & SMTC_MODEM_STATUS_JOINING) == 0u)
          {
            /* Not joined and not already joining: restart the join
             * instead of queueing an uplink that cannot be sent. */
            smtc_modem_return_code_t join_rc =
                smtc_modem_join_network(STACK_ID);

            if (join_rc != SMTC_MODEM_RC_OK)
            {
              APP_LOG(TS_OFF, VLEVEL_M, "Join restart failed (rc %d)\r\n",
                      (int)join_rc);
            }
          }
        }
        break;

      case SMTC_MODEM_EVENT_JOINED:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: JOINED\r\n");
        APP_LOG(TS_OFF, VLEVEL_H,  "Modem is now joined \r\n");
        /* Stop the join-failure pattern. */
        join_failed = false;
        /* USER CODE BEGIN EventCallback_1 */

        /* USER CODE END EventCallback_1 */
        if (CertMode == false)
        {
#if ( LORAMAC_CLASSB_ENABLED == 1 )
          smtc_modem_set_class(stack_id, SMTC_MODEM_CLASS_B);
#endif
          /* Apply the saved power-state data-rate profile. */
          ApplyAdrProfile();

          /* Ask for wall-clock time on the first uplink. */
          (void)RequestNetworkTime();

          /* Send first periodical uplink outside the modem engine. */
          tx_pending = true;
          tx_pending_schedule = true;
        }
        break;

      case SMTC_MODEM_EVENT_TXDONE:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: TXDONE\r\n");
        APP_LOG(TS_OFF, VLEVEL_H,  "Transmission done \r\n");
        smtc_modem_get_status(STACK_ID, &status_mask);
        /* USER CODE BEGIN EventCallback_2 */
        if (current_event.event_data.txdone.status ==
            SMTC_MODEM_EVENT_TXDONE_NOT_SENT)
        {
          if (motion_in_flight == true)
          {
            /* The ring already holds newer samples; a retry would send a
             * stale window, so the batch is dropped instead of parked. */
            motion_in_flight = false;
            APP_LOG(TS_OFF, VLEVEL_M,
                    "Motion frame not sent, batch dropped\r\n");
          }
          else
          {
            /* Request was accepted but the radio never transmitted it
             * (duty cycle, LBT busy, ...). Async failure: retry. */
            HandleTxFailure(TX_DROP_REASON_NOT_SENT);
          }
        }
        else
        {
          motion_in_flight = false;
          /* Sent or confirmed - clear the failure streak. The schedule is
           * already armed by whichever path triggered this send. */
          last_tx_done_ms    = AppClock_Ms();
          last_tx_done_valid = true;
          if (TxRetry_IsPending(&tx_retry) == true)
          {
            APP_LOG(TS_OFF, VLEVEL_M, "TX recovered after %u attempt(s)\r\n",
                    (unsigned)TxRetry_GetAttempts(&tx_retry));
          }
          TxRetry_OnSuccess(&tx_retry);
        }
        /* USER CODE END EventCallback_2 */
        break;

      case SMTC_MODEM_EVENT_DOWNDATA:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: DOWNDATA\r\n");
        /* USER CODE BEGIN EventCallback_3 */

        /* USER CODE END EventCallback_3 */
        /* Get downlink data */
        ASSERT_SMTC_MODEM_RC(smtc_modem_get_downlink_data(rx_payload, &rx_payload_size, &rx_metadata, &rx_remaining));
        APP_LOG(TS_OFF, VLEVEL_M, "Data received on port %u (%u bytes)\r\n",
                rx_metadata.fport, rx_payload_size);

        /* Keep the radio metadata for the next status frame. RSSI is
         * reported as dBm + 64 and SNR in 0.25 dB steps. */
        last_rssi_dbm = (int8_t)(rx_metadata.rssi - 64);
        last_snr_quarter_db = rx_metadata.snr;

        /* FPort 2 carries commands; other ports are not ours. */
        HandleDownlink(rx_payload, rx_payload_size, rx_metadata.fport);
        break;

      case SMTC_MODEM_EVENT_JOINFAIL:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: JOINFAIL\r\n");
        smtc_modem_get_status(STACK_ID, &status_mask);
        /* Double-blink until the next JOINED, so the field can tell the
         * collar is not on the network. */
        join_failed = true;
        /* USER CODE BEGIN EventCallback_4 */

        /* USER CODE END EventCallback_4 */
        break;

      case SMTC_MODEM_EVENT_ALCSYNC_TIME:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: ALCSync service TIME\r\n");
        break;

      case SMTC_MODEM_EVENT_LINK_CHECK:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: LINK_CHECK\r\n");
        break;

      case SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: CLASS_B_PING_SLOT_INFO\r\n");
        break;

      case SMTC_MODEM_EVENT_CLASS_B_STATUS:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: CLASS_B_STATUS\r\n");
        break;

      case SMTC_MODEM_EVENT_LORAWAN_MAC_TIME:
      {
        uint32_t gps_s = 0u;
        uint32_t gps_frac = 0u;
        smtc_modem_return_code_t rc;

        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: LORAWAN MAC TIME\r\n");
        rc = smtc_modem_get_lorawan_mac_time(stack_id, &gps_s, &gps_frac);
        if ((rc == SMTC_MODEM_RC_OK) && (gps_s > 0u))
        {
          uint32_t unix_s = TimeSync_GpsToUnix(gps_s);

          /* The answer is referenced to the end of the uplink that carried
           * the DeviceTimeReq, so add the time since that TXDONE. */
          if (last_tx_done_valid == true)
          {
            const uint32_t since_tx_ms = AppClock_Ms() - last_tx_done_ms;

            if (since_tx_ms < 60000u)
            {
              unix_s += since_tx_ms / 1000u;
            }
          }

          if (TimeSync_SetUnix(unix_s) == true)
          {
            APP_LOG(TS_OFF, VLEVEL_M, "UTC time set to %u (GPS %u)\r\n",
                    unix_s, gps_s);
          }
        }
        else
        {
          APP_LOG(TS_OFF, VLEVEL_M, "MAC time unavailable (rc %d)\r\n",
                  (int)rc);
        }
        break;
      }

      case SMTC_MODEM_EVENT_LORAWAN_FUOTA_DONE:
      {
        bool status = current_event.event_data.fuota_status.successful;
        if (status == true)
        {
          APP_LOG(TS_OFF, VLEVEL_M,  "Event received: FUOTA SUCCESSFUL\r\n");
        }
        else
        {
          APP_LOG(TS_OFF, VLEVEL_L,  "Event received: FUOTA FAIL\r\n");
        }
        break;
      }

      case SMTC_MODEM_EVENT_NO_MORE_MULTICAST_SESSION_CLASS_C:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: MULTICAST CLASS_C STOP\r\n");
        break;

      case SMTC_MODEM_EVENT_NO_MORE_MULTICAST_SESSION_CLASS_B:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: MULTICAST CLASS_B STOP\r\n");
        break;

      case SMTC_MODEM_EVENT_NEW_MULTICAST_SESSION_CLASS_C:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: New MULTICAST CLASS_C \r\n");
        break;

      case SMTC_MODEM_EVENT_NEW_MULTICAST_SESSION_CLASS_B:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: New MULTICAST CLASS_B\r\n");
        break;

      case SMTC_MODEM_EVENT_FIRMWARE_MANAGEMENT:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: FIRMWARE_MANAGEMENT\r\n");
        if (current_event.event_data.fmp.status == SMTC_MODEM_EVENT_FMP_REBOOT_IMMEDIATELY)
        {
          HAL_NVIC_SystemReset();
        }
        break;

      case SMTC_MODEM_EVENT_STREAM_DONE:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: STREAM_DONE\r\n");
        break;

      case SMTC_MODEM_EVENT_UPLOAD_DONE:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: UPLOAD_DONE\r\n");
        break;

      case SMTC_MODEM_EVENT_DM_SET_CONF:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: DM_SET_CONF\r\n");
        break;

      case SMTC_MODEM_EVENT_MUTE:
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: MUTE\r\n");
        break;
      case SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE:
      {
        uint8_t duty_cycle_status = current_event.event_data.regional_duty_cycle.status;
        APP_LOG(TS_OFF, VLEVEL_M,  "Event received: DUTY_CYCLE busy %d\r\n", duty_cycle_status);
      }
      break;
      default:
        APP_LOG(TS_OFF, VLEVEL_M,  "Unknown event %u\r\n", current_event.event_type);
        break;
    }
  } while (event_pending_count > 0);
}

/* USER CODE BEGIN PB_Callbacks */

/* USER CODE END PB_Callbacks */

/*
 * Integer square root. Used for the acceleration magnitude; the target
 * links libm, but an integer estimate keeps the activity maths cheap and
 * deterministic for the host tests.
 */
static uint32_t isqrt32(uint32_t value)
{
  uint32_t root = 0u;
  uint32_t bit = 1uL << 30;

  while (bit > value)
  {
    bit >>= 2;
  }

  while (bit != 0u)
  {
    if (value >= (root + bit))
    {
      value -= (root + bit);
      root = (root >> 1) + bit;
    }
    else
    {
      root >>= 1;
    }
    bit >>= 2;
  }

  return root;
}

/** @return |a| in milligravities, assuming 16384 counts per g. */
static uint16_t AccelMagnitudeMg(int16_t ax, int16_t ay, int16_t az)
{
  uint64_t sum = ((uint64_t)((int32_t)ax * (int32_t)ax))
               + ((uint64_t)((int32_t)ay * (int32_t)ay))
               + ((uint64_t)((int32_t)az * (int32_t)az));
  uint32_t counts = isqrt32((uint32_t)sum);

  return (uint16_t)(((uint32_t)counts * 1000u)
                    / DATA_PACKET_ACCEL_COUNTS_PER_G);
}

static void Activity_Accumulate(int16_t ax, int16_t ay, int16_t az)
{
  uint16_t magnitude = AccelMagnitudeMg(ax, ay, az);
  uint16_t deviation = (magnitude > 1000u) ? (uint16_t)(magnitude - 1000u)
                                           : (uint16_t)(1000u - magnitude);
  bool head_down = (az < -8192) ? true : false;

  if (activity_acc.samples == 0u)
  {
    activity_acc.mag_min_mg = magnitude;
    activity_acc.mag_max_mg = magnitude;
  }
  else
  {
    if (magnitude < activity_acc.mag_min_mg)
    {
      activity_acc.mag_min_mg = magnitude;
    }
    if (magnitude > activity_acc.mag_max_mg)
    {
      activity_acc.mag_max_mg = magnitude;
    }
  }

  activity_acc.samples++;
  activity_acc.deviation_sum_mg += deviation;

  if (deviation > 300u)
  {
    activity_acc.events++;
  }

  if (head_down == true)
  {
    activity_acc.head_down++;

    if (activity_acc.last_head_down == false)
    {
      activity_acc.bouts++;
    }
  }

  activity_acc.last_head_down = head_down;
}

static uint8_t BuildTempPayload(uint8_t *dst, uint8_t counter)
{
  data_packet_temp_t frame;
  bool time_valid;

  memset(&frame, 0, sizeof(frame));
  frame.counter    = counter;
  frame.battery_mv = SYS_GetBatteryLevel();
  time_valid       = TimeSync_GetUnix(&frame.timestamp);

  frame.flags = (time_valid == true) ? DATA_PACKET_FLAG_TIME_VALID : 0u;
  if (SensorManager_ReadTemperature(&frame.ambient_celsius,
                                    &frame.object_celsius) == 0)
  {
    frame.flags |= DATA_PACKET_FLAG_TEMP_OK;
  }
  if (TxBuffer_Count(&tx_buffer) > 0u)
  {
    frame.flags |= DATA_PACKET_FLAG_BACKLOG;
  }

  return DataPacket_PackTemp(dst, &frame);
}

static void OnSampleTimer(void *context)
{
  (void)context;
  /* Runs in the RTC alarm ISR: only set the flag. */
  sample_due = true;
}

static void MotionSampleOnce(void)
{
  data_motion_row_t row;

  if (Imu_ReadMotionRaw(&row.ax, &row.ay, &row.az,
                        &row.gx, &row.gy, &row.gz) < 0)
  {
    return;
  }

  MotionBuf_Push(&motion_buf, &row);
  Activity_Accumulate(row.ax, row.ay, row.az);
}

static uint8_t BuildMotionPayload(uint8_t *dst, uint8_t counter)
{
  data_packet_motion_t frame;
  data_motion_row_t rows[DATA_PACKET_MOTION_MAX_ROWS];
  uint8_t count;

  (void)TimeSync_GetUnix(&frame.timestamp);

  count = MotionBuf_Snapshot(&motion_buf, rows, DATA_PACKET_MOTION_MAX_ROWS);
  if (count == 0u)
  {
    return 0u;
  }

  frame.counter = counter;
  frame.tick    = MotionBuf_Tick(&motion_buf);
  frame.rows    = rows;
  frame.count   = count;

  return DataPacket_PackMotion(dst, &frame);
}

static uint8_t BuildActivityPayload(uint8_t *dst, uint8_t counter)
{
  data_packet_activity_t frame;
  bool time_valid;

  memset(&frame, 0, sizeof(frame));
  frame.counter  = counter;
  time_valid     = TimeSync_GetUnix(&frame.timestamp);
  frame.flags    = (time_valid == true) ? DATA_PACKET_FLAG_TIME_VALID : 0u;

  if (activity_acc.samples > 0u)
  {
    uint32_t index = activity_acc.deviation_sum_mg / activity_acc.samples;
    uint32_t swing = (uint32_t)(activity_acc.mag_max_mg
                                - activity_acc.mag_min_mg);
    uint32_t vibration = swing / DATA_PACKET_VIBRATION_MG_PER_LSB;

    frame.head_down_pct = (uint8_t)(((uint32_t)activity_acc.head_down * 100u)
                                    / activity_acc.samples);
    frame.activity_index = (index > 255u) ? 255u : (uint8_t)index;
    frame.steps          = activity_acc.events;
    frame.bouts          = activity_acc.bouts;
    frame.vibration      = (vibration > 255u) ? 255u : (uint8_t)vibration;
  }

  memset(&activity_acc, 0, sizeof(activity_acc));

  return DataPacket_PackActivity(dst, &frame);
}

static uint8_t BuildStatusPayload(uint8_t *dst, uint8_t counter)
{
  data_packet_status_t frame;
  uint32_t now_ms = AppClock_Ms();
  uint32_t backlog;
  uint32_t overflow;
  bool time_valid;

  memset(&frame, 0, sizeof(frame));
  frame.counter    = counter;
  time_valid       = TimeSync_GetUnix(&frame.timestamp);
  frame.uptime_min = (uint16_t)(((now_ms - boot_ms) / 60000u) & 0xFFFFu);
  frame.rssi_dbm   = last_rssi_dbm;
  frame.snr_quarter_db = last_snr_quarter_db;

  overflow = TxBuffer_GetOverflow(&tx_buffer);
  frame.dropped = (overflow > 0xFFFFu) ? 0xFFFFu : (uint16_t)overflow;

  frame.retries     = TxRetry_GetAttempts(&tx_retry);
  frame.power_state = (uint8_t)PowerState_Get();
  backlog           = TxBuffer_Count(&tx_buffer);
  frame.backlog     = (backlog > DATA_PACKET_STATUS_BACKLOG_MAX)
                          ? DATA_PACKET_STATUS_BACKLOG_MAX
                          : (uint8_t)backlog;

  frame.flags = (time_valid == true) ? DATA_PACKET_FLAG_TIME_VALID : 0u;
  if (backlog > 0u)
  {
    frame.flags |= DATA_PACKET_FLAG_BACKLOG;
  }

  return DataPacket_PackStatus(dst, &frame);
}

static bool SendTxData(uint8_t port, bool forced)
{
  /* USER CODE BEGIN SendTxData_1 */
  static uint8_t counters[5];
  uint8_t payload[DATA_PACKET_SIZE_MOTION];
  uint8_t payload_len;
  uint8_t type;
  uint8_t slot = TX_PLAN_TEMP;
  uint32_t airtime_ms = TX_PLAN_AIRTIME_SMALL_MS;
  smtc_modem_return_code_t rc;
  uint32_t now_ms = AppClock_Ms();

  if ((forced == false) && (motion_in_flight == true))
  {
    /* The motion stream owns the radio. Leave the plan slot due; the next
     * wake retries it once the frame completes. */
    return false;
  }

  if (forced == true)
  {
    /* Button / FORCE_UPLINK: one temperature frame, plan untouched. */
    type = DATA_PACKET_TYPE_TEMP;
  }
  else
  {
    int8_t due = TxPlan_Next(&tx_plan);

    if (due < 0)
    {
      return false;
    }

    slot = (uint8_t)due;

    if ((TxPlan_DelayMs(&tx_plan, now_ms) > 0u) ||
        (TxPlan_CanSend(&tx_plan, now_ms,
                        TxPlan_AirtimeMs(slot)) == false))
    {
      return false;
    }

    switch (slot)
    {
      case TX_PLAN_MOTION:
        type = DATA_PACKET_TYPE_MOTION;
        break;
      case TX_PLAN_ACTIVITY:
        type = DATA_PACKET_TYPE_ACTIVITY;
        break;
      case TX_PLAN_STATUS:
        type = DATA_PACKET_TYPE_STATUS;
        break;
      case TX_PLAN_TEMP:
      default:
        type = DATA_PACKET_TYPE_TEMP;
        break;
    }

    airtime_ms = TxPlan_AirtimeMs(slot);
  }

  switch (type)
  {
    case DATA_PACKET_TYPE_MOTION:
      payload_len = BuildMotionPayload(payload, counters[type]);
      break;
    case DATA_PACKET_TYPE_ACTIVITY:
      payload_len = BuildActivityPayload(payload, counters[type]);
      break;
    case DATA_PACKET_TYPE_STATUS:
      payload_len = BuildStatusPayload(payload, counters[type]);
      break;
    case DATA_PACKET_TYPE_TEMP:
    default:
      payload_len = BuildTempPayload(payload, counters[type]);
      break;
  }

  /* A dead IMU must not silence the collar: fall back to temperature. */
  if (payload_len == 0u)
  {
    type = DATA_PACKET_TYPE_TEMP;
    payload_len = BuildTempPayload(payload, counters[type]);
    airtime_ms = TX_PLAN_AIRTIME_SMALL_MS;
  }

  counters[type]++;

  if (payload_len == 0U)
  {
    return false;
  }

  if (forced == false)
  {
    TxPlan_OnSent(&tx_plan, slot, now_ms, airtime_ms,
                  smtc_modem_hal_get_random_nb_in_range(0, 999));
  }

  /* Remember the bytes: TXDONE arrives later, and a NOT_SENT outcome must
   * still be able to park the exact payload that was attempted. */
  memcpy(last_payload, payload, payload_len);
  last_payload_len = payload_len;

  rc = smtc_modem_request_uplink(STACK_ID, port, false, payload, payload_len);
  if (rc != SMTC_MODEM_RC_OK)
  {
    /* Synchronous rejection: no TXDONE event will follow, so this is a
     * complete failure and must be handled here. */
    HandleTxFailure(TX_DROP_REASON_REJECTED);
    return false;
  }

  return true;
  /* USER CODE END SendTxData_1 */
}

static bool TrySendMotionUplink(void)
{
  smtc_modem_status_mask_t status = 0;
  uint8_t payload[DATA_PACKET_SIZE_MOTION];
  uint8_t payload_len;
  smtc_modem_return_code_t rc;

  if ((MOTION_STREAM_TX == 0) || (motion_in_flight == true) ||
      (CertMode == true))
  {
    return false;
  }

  if ((PowerState_UseImu() == false) ||
      (MotionBuf_Count(&motion_buf) < DATA_PACKET_MOTION_MAX_ROWS))
  {
    return false;
  }

  (void)smtc_modem_get_status(STACK_ID, &status);
  if ((status & SMTC_MODEM_STATUS_JOINED) != SMTC_MODEM_STATUS_JOINED)
  {
    return false;
  }

  payload_len = BuildMotionPayload(payload, motion_counter);
  if (payload_len == 0u)
  {
    return false;
  }

  rc = smtc_modem_request_uplink(STACK_ID, LORAWAN_USER_APP_PORT, false,
                                 payload, payload_len);
  if (rc != SMTC_MODEM_RC_OK)
  {
    /* Queued behind the previous uplink or its RX windows: keep the
     * samples and retry on the next pass. */
    return false;
  }

  motion_counter++;
  motion_in_flight = true;

  /* The bytes are in the modem queue; let the ring collect the next window
   * instead of handing the same rows over again. */
  MotionBuf_Clear(&motion_buf);
  return true;
}

static void ApplyAdrProfile(void)
{
  smtc_modem_status_mask_t status = 0;
  smtc_modem_return_code_t rc;

  (void)smtc_modem_get_status(STACK_ID, &status);
  if ((status & SMTC_MODEM_STATUS_JOINED) != SMTC_MODEM_STATUS_JOINED)
  {
    return;
  }

  if (PowerState_Get() == POWER_STATE_ACTIVE)
  {
    /* Active mode sends the batched motion frame (213 B). At SF7 that is
     * ~359 ms, the only datarate under the AS923 400 ms uplink dwell
     * limit; SF8 would be ~630 ms and SF9 ~1.1 s. Pinning DR5 is
     * therefore mandatory, not an optimisation. */
    uint8_t dr5_only[SMTC_MODEM_CUSTOM_ADR_DATA_LENGTH];

    memset(dr5_only, 5, sizeof(dr5_only));
    rc = smtc_modem_adr_set_profile(STACK_ID,
                                    SMTC_MODEM_ADR_PROFILE_CUSTOM,
                                    dr5_only);
  }
  else if (PowerState_Get() == POWER_STATE_EMERGENCY)
  {
    /* Sixteen DR entries, all DR3: 100% SF9.
     *
     * DR0/DR1 were the original "maximum range" choice, but the network
     * enforces the AS923 400 ms uplink dwell time (TxParamSetupReq), and
     * RP002-1.0.2 forbids any payload at DR0/DR1 under dwell time (0 bytes
     * of capacity). The 14-byte telemetry frame also exceeds the 11-byte
     * DR2 limit, so DR3 is the lowest datarate that can carry it.
     *
     * Emergency mode keeps the 14-byte frame because the IMU is off; a
     * 208-byte motion frame would be illegal here. */
    uint8_t dr3_only[SMTC_MODEM_CUSTOM_ADR_DATA_LENGTH];

    memset(dr3_only, 3, sizeof(dr3_only));
    rc = smtc_modem_adr_set_profile(STACK_ID,
                                    SMTC_MODEM_ADR_PROFILE_CUSTOM,
                                    dr3_only);
  }
  else
  {
    rc = smtc_modem_adr_set_profile(STACK_ID,
                                    SMTC_MODEM_ADR_PROFILE_NETWORK_CONTROLLED,
                                    NULL);
  }

  if (rc != SMTC_MODEM_RC_OK)
  {
    APP_LOG(TS_OFF, VLEVEL_M, "ADR profile apply failed (rc %d)\r\n",
            (int)rc);
  }
}

static bool RequestNetworkTime(void)
{
  smtc_modem_return_code_t rc;

  if (CertMode == true)
  {
    return false;
  }

  rc = smtc_modem_trig_lorawan_mac_request(
      STACK_ID, SMTC_MODEM_LORAWAN_MAC_REQ_DEVICE_TIME);

  if (rc == SMTC_MODEM_RC_OK)
  {
    APP_LOG(TS_OFF, VLEVEL_M, "DeviceTimeReq queued\r\n");
    return true;
  }

  APP_LOG(TS_OFF, VLEVEL_M, "DeviceTimeReq failed (rc %d)\r\n", (int)rc);
  return false;
}

static void HandleDownlink(const uint8_t *payload, uint8_t size, uint8_t fport)
{
  downlink_cmd_t cmd;
  downlink_parse_status_t parse_status;
  uint8_t result;
  uint8_t ack_data[DOWNLINK_CONFIG_WIRE_SIZE];
  uint8_t ack_data_len = 0u;

  if (fport != DOWNLINK_PORT)
  {
    APP_LOG(TS_OFF, VLEVEL_M, "Downlink on port %u ignored\r\n", fport);
    return;
  }

  parse_status = Downlink_Parse(payload, size, &cmd);
  if (parse_status != DOWNLINK_PARSE_OK)
  {
    /* Echo the opcode/sequence when the frame is long enough to carry
     * them, so the backend can correlate the NACK with its request. */
    uint8_t opcode = (size >= 2u) ? payload[1] : 0u;
    uint8_t seq    = (size >= 3u) ? payload[2] : 0u;
    uint8_t code   = (parse_status == DOWNLINK_PARSE_BAD_VERSION)
                         ? DOWNLINK_RESULT_BAD_VERSION
                         : DOWNLINK_RESULT_BAD_LENGTH;

    APP_LOG(TS_OFF, VLEVEL_M, "Downlink parse error %u\r\n",
            (unsigned)parse_status);
    (void)QueueAck(opcode, seq, code, NULL, 0u);
    return;
  }

  APP_LOG(TS_OFF, VLEVEL_M, "Command opcode 0x%02X seq %u len %u\r\n",
          cmd.opcode, cmd.seq, cmd.len);

  switch (cmd.opcode)
  {
    case DOWNLINK_OP_FORCE_SYNC:
      result = (RequestNetworkTime() == true)
                   ? DOWNLINK_RESULT_OK
                   : DOWNLINK_RESULT_INTERNAL;
      break;

    case DOWNLINK_OP_SET_TIME:
      if (cmd.len == 4u)
      {
        uint32_t unix_s = ((uint32_t)cmd.args[0] << 24) |
                          ((uint32_t)cmd.args[1] << 16) |
                          ((uint32_t)cmd.args[2] << 8) |
                          ((uint32_t)cmd.args[3]);

        result = (TimeSync_SetUnix(unix_s) == true)
                     ? DOWNLINK_RESULT_OK
                     : DOWNLINK_RESULT_INTERNAL;
      }
      else
      {
        result = DOWNLINK_RESULT_BAD_LENGTH;
      }
      break;

    case DOWNLINK_OP_SET_POWER:
      if ((cmd.len == 1u) && (PowerState_IsValid(cmd.args[0]) == true))
      {
        power_state_t before = PowerState_Get();

        if (PowerState_Set(cmd.args[0]) == true)
        {
          if (PowerState_Get() != before)
          {
            TxPlan_SetPeriod(&tx_plan, AppClock_Ms(),
                             (PowerState_UseImu() == true)
                                 ? MOTION_TX_PERIOD_S
                                 : 0u,
                             smtc_modem_hal_get_random_nb_in_range(0, 999));

            if (PowerState_UseImu() == true)
            {
              (void)UTIL_TIMER_Start(&SampleTimer);
            }
            else
            {
              (void)UTIL_TIMER_Stop(&SampleTimer);
            }

            ScheduleNextUplink();
          }

          ApplyAdrProfile();
          result = DOWNLINK_RESULT_OK;
        }
        else
        {
          result = DOWNLINK_RESULT_INTERNAL;
        }
      }
      else
      {
        result = DOWNLINK_RESULT_INVALID_ARG;
      }
      break;

    case DOWNLINK_OP_FORCE_UPLINK:
      /* Request outside the modem engine; a forced uplink must not reset
       * the periodic schedule. */
      tx_pending = true;
      tx_pending_forced = true;
      result = DOWNLINK_RESULT_OK;
      break;

    case DOWNLINK_OP_LED:
      if (cmd.len != 1u)
      {
        result = DOWNLINK_RESULT_BAD_LENGTH;
      }
      else
      {
        uint8_t  flashes = (cmd.args[0] == 0u) ? LED_BEACON_DEFAULT_FLASHES
                                               : cmd.args[0];
        uint32_t now_ms  = AppClock_Ms();

        if (Led_Beacon(flashes) == true)
        {
          /* Repeat the burst for one minute, then stop until the next
           * downlink. Status patterns stay quiet for the whole campaign. */
          (void)LedBeacon_Start(&led_beacon, flashes, now_ms);
          LedStatus_HoldOff(&led_status, now_ms,
                            LED_BEACON_WINDOW_MS + LED_STATUS_BEACON_GAP_MS);

          /* The pattern starts in this wake cycle; the ACK below reports
           * that the command was accepted. */
          result = DOWNLINK_RESULT_OK;
        }
        else
        {
          result = DOWNLINK_RESULT_INVALID_ARG;
        }
      }
      break;

    case DOWNLINK_OP_GET_CONFIG:
    {
      downlink_config_t cfg;
      uint32_t epoch_s = 0u;
      bool time_valid;

      memset(&cfg, 0, sizeof(cfg));
      cfg.version         = DOWNLINK_CONFIG_VERSION;
      cfg.power_state     = (uint8_t)PowerState_Get();
      time_valid          = TimeSync_GetUnix(&epoch_s);
      cfg.time_valid      = (time_valid == true) ? 1u : 0u;
      cfg.uplink_period_s = PowerState_GetPeriod();
      cfg.epoch_s         = (time_valid == true) ? epoch_s : 0u;
      cfg.uptime_s        = SysTimeGetMcuTime().Seconds;

      ack_data_len = Downlink_PackConfig(ack_data, sizeof(ack_data), &cfg);
      result = (ack_data_len == DOWNLINK_CONFIG_WIRE_SIZE)
                   ? DOWNLINK_RESULT_OK
                   : DOWNLINK_RESULT_INTERNAL;
      break;
    }

    default:
      result = DOWNLINK_RESULT_UNKNOWN_OP;
      break;
  }

  (void)QueueAck(cmd.opcode, cmd.seq, result, ack_data, ack_data_len);
}

static bool QueueAck(uint8_t opcode, uint8_t seq, uint8_t result,
                     const uint8_t *data, uint8_t data_len)
{
  uint8_t ack[DOWNLINK_ACK_MAX];
  uint8_t ack_len;

  ack_len = Downlink_BuildAck(ack, sizeof(ack), opcode, seq, result,
                              data, data_len);
  if ((ack_len == 0u) || (ack_len > sizeof(pending_ack)))
  {
    APP_LOG(TS_OFF, VLEVEL_M, "ACK build failed\r\n");
    return false;
  }

  memcpy(pending_ack, ack, ack_len);
  pending_ack_len = ack_len;
  pending_ack_valid = true;

  APP_LOG(TS_OFF, VLEVEL_M, "ACK opcode 0x%02X seq %u result 0x%02X\r\n",
          opcode, seq, result);

  /* The main loop sends it after the modem engine returns, outside the
   * downlink callback. */
  return true;
}

static bool TrySendPendingAck(void)
{
  smtc_modem_return_code_t rc;

  if (pending_ack_valid == false)
  {
    return false;
  }

  /* A rejected ACK must not spin the main loop. Retry at most once a
   * second; the main loop caps its sleep to 1 s while an ACK is pending. */
  if ((AppClock_Ms() - pending_ack_last_try_ms) < 1000u)
  {
    return false;
  }
  pending_ack_last_try_ms = AppClock_Ms();

  rc = smtc_modem_request_uplink(STACK_ID, DOWNLINK_ACK_PORT, false,
                                 pending_ack, pending_ack_len);
  if (rc == SMTC_MODEM_RC_OK)
  {
    pending_ack_valid = false;
    APP_LOG(TS_OFF, VLEVEL_M, "ACK queued on port %u\r\n", DOWNLINK_ACK_PORT);
    return true;
  }

  APP_LOG(TS_OFF, VLEVEL_M, "ACK deferred (rc %d)\r\n", (int)rc);
  return false;
}

static void HandleTxFailure(tx_drop_reason_t reason)
{
  /* USER CODE BEGIN HandleTxFailure_1 */
  uint32_t delay_s;
  uint8_t  attempt;
  const char *reason_str = (reason == TX_DROP_REASON_NOT_SENT)
                               ? "not sent" : "request rejected";

  if (CertMode == true)
  {
    /* Certification mode owns its own timing; never insert retries. */
    return;
  }

  delay_s = TxRetry_OnFailure(&tx_retry);
  attempt = TxRetry_GetAttempts(&tx_retry);

  /* Park the payload locally, tagged with the failure reason and attempt
   * number. RAM-only by design: bounded at TX_BUFFER_CAPACITY so a long
   * outage cannot exhaust memory. */
  if ((last_payload_len > 0u) &&
      (TxBuffer_Store(&tx_buffer, last_payload, last_payload_len,
                      (uint8_t)reason, attempt) == true))
  {
    APP_LOG(TS_OFF, VLEVEL_M,
            "TX dropped (%s) -> parked, buffer %u/%u (overflow %u)\r\n",
            reason_str, (unsigned)TxBuffer_Count(&tx_buffer),
            (unsigned)TX_BUFFER_CAPACITY,
            (unsigned)TxBuffer_GetOverflow(&tx_buffer));
  }

  APP_LOG(TS_OFF, VLEVEL_M,
          "TX failed (%s) -> retry in %u s (attempt %u/%u+forever)\r\n",
          reason_str, (unsigned)delay_s, (unsigned)attempt,
          (unsigned)TX_RETRY_GROWTH_ATTEMPTS);

  /* Backoff displaces whatever the scheduler armed; alarm_start_timer()
   * overwrites unconditionally, so this is safe. */
  ASSERT_SMTC_MODEM_RC(smtc_modem_alarm_start_timer(delay_s));
  /* USER CODE END HandleTxFailure_1 */
}

static void ScheduleNextUplink(void)
{
  /* USER CODE BEGIN ScheduleNextUplink_1 */
  uint32_t delay_ms;
  uint32_t delay_s;

  if (CertMode == true)
  {
    /* Certification mode drives its own timing; do not schedule. */
    return;
  }

  delay_ms = TxPlan_DelayMs(&tx_plan, AppClock_Ms());
  delay_s  = (delay_ms + 999u) / 1000u;
  if (delay_s == 0u)
  {
    delay_s = 1u; /* smtc_modem_alarm_start_timer() needs at least 1 s */
  }

  APP_LOG(TS_OFF, VLEVEL_M, "TX scheduled in %u s\r\n", (unsigned)delay_s);

  ASSERT_SMTC_MODEM_RC(smtc_modem_alarm_start_timer(delay_s));
  /* USER CODE END ScheduleNextUplink_1 */
}

/* USER CODE BEGIN PrFD_LedEvents */

/* USER CODE END PrFD_LedEvents */

#if defined (LOW_POWER_DISABLE) && (LOW_POWER_DISABLE == 0)
static void OnSleepTimerEvent(void *context)
{
  /* USER CODE BEGIN OnSleepTimerEvent_1 */
  (void)context;

  /* USER CODE END OnSleepTimerEvent_1 */
  APP_LOG(TS_ON, VLEVEL_H, "Sleep timer\r\n");

  /* USER CODE BEGIN OnSleepTimerEvent_Last */

  /* USER CODE END OnSleepTimerEvent_Last */
}
#endif /*(LOW_POWER_DISABLE) && (LOW_POWER_DISABLE == 0) */

/* --- EOF ------------------------------------------------------------------ */
