/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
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
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
typedef struct
{
  const char *name;       // tyre size printed on the tyre wall
  uint16_t    circ_mm;    // wheel circumference in millimetres
} WheelPreset;

/* KY011 behaviour, can be changed by the ESP32 with "LED <mode>" */
typedef enum
{
  LED_AUTO = 0,           // red above speed limit, green otherwise
  LED_FORCE_RED,
  LED_FORCE_GREEN,
  LED_FORCE_OFF,
} LedMode;
/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define KY011_RED_CH       TIM_CHANNEL_1   // PB4 (D5)
#define KY011_GREEN_CH     TIM_CHANNEL_2   // PB5 (D4)
#define KY021_DEBOUNCE_US  50000U          // ignore wheel pulses closer than 50 ms
#define SPEED_TIMEOUT_US   3000000U        // no pulse for 3 s -> speed = 0
#define B1_DEBOUNCE_MS     250U            // ignore button bounces
#define LD2_BLINK_MS       50U             // LD2 flash length per wheel pulse
#define PRINT_PERIOD_MS    500U            // how often to print status
#define SPEED_LIMIT_KMH    25U             // default speed limit (ESP32 can change it with "LIMIT n")
#define SPEED_LIMIT_MIN    5U              // allowed range for "LIMIT n"
#define SPEED_LIMIT_MAX    99U
#define LED_BRIGHTNESS     999U            // KY011 PWM duty when on (0-999)

/* KY039 heart-rate processing (100 samples/s from TIM2-triggered ADC) */
#define HR_PLOT_MODE       0               // 1 = print only signal for Serial Plotter
#define HR_SAT_LEVEL       4080U           // raw ADC at/above this = saturated (no finger / too dark)
#define HR_NOFINGER_MS     1000U           // saturated this long -> "no finger"
#define HR_MIN_AMP         3.0f            // smallest pulse (ADC counts) accepted as a beat; tune!
#define HR_REFRACTORY_MS   300U            // ignore beats closer than this (max 200 bpm)
#define HR_MAX_IBI_MS      1500U           // beats further apart are ignored (min 40 bpm)
#define HR_TIMEOUT_MS      3000U           // no beat for 3 s -> bpm = 0

/* USART1 link to ESP32-S3 (115200 8N1, one text line per message, ends with '\n') */
#define LINK_TX_PERIOD_MS  500U            // how often telemetry JSON is sent (ESP32 uploads the newest once per second)
#define LINK_RX_BUF_LEN    64U             // longest command line accepted (incl. '\0')
#define LINK_TX_BUF_LEN    160U            // longest line sent (incl. '\n')
#define LINK_REPLY_WAIT_MS 20U             // max wait for previous TX before sending a reply
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */
/* Link debug log on USART2; silent in plot mode so the Serial Plotter stays clean */
#if HR_PLOT_MODE
#define LINK_LOG(...)      ((void)0)
#else
#define LINK_LOG(...)      printf(__VA_ARGS__)
#endif
/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
ADC_HandleTypeDef hadc1;

TIM_HandleTypeDef htim2;
TIM_HandleTypeDef htim3;
TIM_HandleTypeDef htim5;

UART_HandleTypeDef huart1;
UART_HandleTypeDef huart2;

/* USER CODE BEGIN PV */
/* Popular wheel sizes (approximate circumference, measure your own for accuracy) */
static const WheelPreset wheel_presets[] =
{
  { "700x25c (road)",   2105 },
  { "700x28c (road)",   2136 },
  { "26x2.1 (MTB)",     2068 },
  { "27.5x2.1 (MTB)",   2148 },
  { "29x2.1 (MTB)",     2288 },
};
#define WHEEL_PRESET_COUNT  (sizeof(wheel_presets) / sizeof(wheel_presets[0]))

volatile uint8_t  wheel_idx = 0;           // current preset (0 = 700x25c)
volatile uint8_t  b1_pressed = 0;          // set by EXTI, handled in main loop
volatile uint32_t b1_last_ms = 0;

volatile uint32_t ky021_count = 0;         // wheel revolutions
volatile uint32_t ky021_last_us = 0;       // TIM5 timestamp of last pulse
volatile uint32_t ky021_period_us = 0;     // time for one revolution (us), 0 = unknown
volatile uint32_t distance_mm = 0;         // total distance (adds circumference per pulse)
volatile uint16_t ky039_raw = 0;           // latest heartbeat ADC value
volatile int16_t  hr_signal = 0;           // pulse wave with baseline removed (ADC counts, ~0 centred)
volatile int16_t  hr_threshold = 0;        // current beat-detection threshold (for plotting)
volatile uint16_t hr_bpm = 0;              // heart rate, 0 = not measured yet
volatile uint8_t  hr_finger = 0;           // 1 = finger detected (signal not saturated)
volatile uint8_t  hr_new_sample = 0;       // set every ADC sample (used by plot mode)

volatile uint8_t  ld2_on = 0;              // 1 while LD2 is flashing for a wheel pulse
volatile uint32_t ld2_on_ms = 0;

volatile uint8_t  speed_limit_kmh = SPEED_LIMIT_KMH;  // KY011 turns red above this (AUTO mode)
volatile LedMode  led_mode = LED_AUTO;
static const char *const led_mode_names[] = { "AUTO", "RED", "GREEN", "OFF" };

/* USART1 <-> ESP32 link */
static uint8_t    link_rx_byte;                    // HAL receives one byte at a time into this
static char       link_rx_line[LINK_RX_BUF_LEN];   // line being received (ISR only)
static uint8_t    link_rx_len = 0;
static uint8_t    link_rx_overflow = 0;            // current line is too long, drop it
static char       link_cmd[LINK_RX_BUF_LEN];       // complete line handed to the main loop
volatile uint8_t  link_cmd_ready = 0;              // 1 = link_cmd holds a new command
volatile uint8_t  link_rx_error = 0;               // 1 = line too long, 2 = command dropped (busy)
static char       link_tx_buf[LINK_TX_BUF_LEN];    // must stay valid while HAL sends it (IT mode)
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_USART2_UART_Init(void);
static void MX_ADC1_Init(void);
static void MX_TIM2_Init(void);
static void MX_TIM3_Init(void);
static void MX_TIM5_Init(void);
static void MX_USART1_UART_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
/* Redirect printf to USART2 (ST-Link virtual COM port) */
int _write(int file, char *ptr, int len)
{
  HAL_UART_Transmit(&huart2, (uint8_t *)ptr, len, HAL_MAX_DELAY);
  return len;
}

static uint16_t wheel_circ_mm(void)
{
  return wheel_presets[wheel_idx].circ_mm;
}

static void print_wheel(void)
{
  printf("Wheel %u/%u: %s, circumference = %u mm\r\n",
         (unsigned)(wheel_idx + 1), (unsigned)WHEEL_PRESET_COUNT,
         wheel_presets[wheel_idx].name, wheel_circ_mm());
}

/* EXTI callback for both KY021 (PA8) and the blue button B1 (PC13) */
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == KY021_Pin)
  {
    uint32_t now = __HAL_TIM_GET_COUNTER(&htim5);
    uint32_t dt  = now - ky021_last_us;   // unsigned math survives wrap-around
    if (dt > KY021_DEBOUNCE_US)
    {
      /* the first pulse only starts timing; dt from boot is meaningless */
      ky021_period_us = (ky021_count > 0) ? dt : 0;
      ky021_last_us   = now;
      ky021_count++;
      distance_mm    += wheel_circ_mm();

      /* flash on-board LED LD2 (PA5); main loop turns it off after LD2_BLINK_MS */
      HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_SET);
      ld2_on_ms = HAL_GetTick();
      ld2_on = 1;
    }
  }
  else if (GPIO_Pin == B1_Pin)
  {
    uint32_t now = HAL_GetTick();
    if (now - b1_last_ms > B1_DEBOUNCE_MS)
    {
      b1_last_ms = now;
      b1_pressed = 1;                     // handled in main loop (printf is slow)
    }
  }
}

/* KY039 signal processing, called for every ADC sample (100 Hz)
 *  1. smooth the raw value (removes fast noise)
 *  2. track a slow baseline and subtract it -> pulse wave centred on 0
 *  3. adaptive threshold = half of recent pulse height
 *  4. a beat = signal crossing above threshold; bpm = 60000 / time between beats
 */
static void hr_process(uint16_t raw)
{
  static uint8_t  init = 0, above = 0, hist_n = 0, hist_i = 0;
  static float    smooth = 0.0f, baseline = 0.0f, envelope = 0.0f;
  static uint32_t last_beat_ms = 0, sat_ms = 0;
  static uint16_t hist[4];
  uint32_t now = HAL_GetTick();

  if (!init)
  {
    smooth = baseline = (float)raw;
    sat_ms = now;
    init = 1;
  }

  /* finger detection: a saturated (near 4095) signal means nothing useful */
  if (raw < HR_SAT_LEVEL)
    sat_ms = now;
  hr_finger = ((now - sat_ms) < HR_NOFINGER_MS);

  smooth   += 0.25f * ((float)raw - smooth);      // low-pass, ~4 sample time constant
  baseline += 0.01f * (smooth - baseline);        // very slow average (~1 s)
  float sig = smooth - baseline;

  /* envelope follows the pulse height and slowly decays */
  float mag = (sig > 0.0f) ? sig : -sig;
  if (mag > envelope) envelope = mag;
  else                envelope *= 0.995f;
  float th = 0.5f * envelope;
  if (th < HR_MIN_AMP) th = HR_MIN_AMP;

  if (!above && sig > th && (now - last_beat_ms) > HR_REFRACTORY_MS)
  {
    above = 1;
    uint32_t ibi = now - last_beat_ms;           // inter-beat interval
    last_beat_ms = now;
    if (hr_finger && ibi <= HR_MAX_IBI_MS)
    {
      hist[hist_i] = (uint16_t)(60000U / ibi);
      hist_i = (hist_i + 1) % 4;
      if (hist_n < 4) hist_n++;
      uint32_t sum = 0;
      for (uint8_t i = 0; i < hist_n; i++) sum += hist[i];
      hr_bpm = (uint16_t)(sum / hist_n);         // average of last beats
    }
  }
  else if (above && sig < 0.0f)
  {
    above = 0;
  }

  if (!hr_finger || (now - last_beat_ms) > HR_TIMEOUT_MS)
  {
    hr_bpm = 0;
    hist_n = 0;
  }

  hr_signal    = (int16_t)sig;
  hr_threshold = (int16_t)th;
  hr_new_sample = 1;
}

/* KY039: called 100 times per second (ADC triggered by TIM2 TRGO) */
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
  if (hadc->Instance == ADC1)
  {
    ky039_raw = (uint16_t)HAL_ADC_GetValue(hadc);
    hr_process(ky039_raw);
  }
}

/* speed in 0.1 km/h units (e.g. 234 = 23.4 km/h) */
static uint32_t speed_kmh_x10(void)
{
  uint32_t period = ky021_period_us;
  uint32_t since  = __HAL_TIM_GET_COUNTER(&htim5) - ky021_last_us;

  if (period == 0 || since > SPEED_TIMEOUT_US)
    return 0;

  /* km/h = (circ_mm / 1000) / (period_us / 1e6) * 3.6 = circ_mm * 3600 / period_us */
  return (uint32_t)(((uint64_t)wheel_circ_mm() * 36000ULL) / period);
}

/* Drive KY011 from the LED mode and current speed; returns the colour now shown */
static const char *apply_led(uint32_t spd_x10)
{
  uint8_t red = 0, green = 0;

  switch (led_mode)
  {
    case LED_AUTO:
      red   = (spd_x10 > speed_limit_kmh * 10U);
      green = !red;
      break;
    case LED_FORCE_RED:   red = 1;   break;
    case LED_FORCE_GREEN: green = 1; break;
    default:              break;     // LED_FORCE_OFF
  }
  __HAL_TIM_SET_COMPARE(&htim3, KY011_RED_CH,   red   ? LED_BRIGHTNESS : 0);
  __HAL_TIM_SET_COMPARE(&htim3, KY011_GREEN_CH, green ? LED_BRIGHTNESS : 0);
  return red ? "RED" : (green ? "GREEN" : "OFF");
}

/* ========================= USART1 link to ESP32 ========================= */

/* Send one line to the ESP32 (adds '\n'). Uses interrupt TX so the main loop
 * is not blocked while bytes go out. If the previous line is still being sent,
 * wait up to wait_ms for it; returns 0 if the line could not be sent. */
static uint8_t link_send(const char *line, uint32_t wait_ms)
{
  uint32_t start = HAL_GetTick();
  while (huart1.gState != HAL_UART_STATE_READY)
  {
    if (HAL_GetTick() - start >= wait_ms)
      return 0;
  }

  size_t len = strlen(line);
  if (len > sizeof(link_tx_buf) - 1)
    len = sizeof(link_tx_buf) - 1;               // keep room for '\n'
  memcpy(link_tx_buf, line, len);
  link_tx_buf[len++] = '\n';
  return HAL_UART_Transmit_IT(&huart1, (uint8_t *)link_tx_buf, (uint16_t)len) == HAL_OK;
}

/* Reply to a command and log it on USART2 */
static void link_reply(const char *json)
{
  if (!link_send(json, LINK_REPLY_WAIT_MS))
    LINK_LOG("[LINK] reply dropped (TX busy)\r\n");
  LINK_LOG("[LINK] -> %s\r\n", json);
}

/* Telemetry line; the ESP32 (esp32/BikeBridge) forwards it to Firebase /bike for web/index.html.
 * Field names must match what the dashboard reads, e.g.
 * {"speed":18.4,"dist":0.42,"rev":201,"wheel":2105,"bpm":96,"finger":1,"led":"GREEN","limit":25,"mode":"AUTO"} */
static void link_send_telemetry(void)
{
  static char line[LINK_TX_BUF_LEN];
  uint32_t spd  = speed_kmh_x10();
  uint32_t dist = distance_mm / 10000U;          // 0.01 km units
  const char *led = apply_led(spd);

  snprintf(line, sizeof(line),
           "{\"speed\":%lu.%lu,\"dist\":%lu.%02lu,\"rev\":%lu,\"wheel\":%u,\"bpm\":%u,\"finger\":%u,"
           "\"led\":\"%s\",\"limit\":%u,\"mode\":\"%s\"}",
           spd / 10, spd % 10,
           dist / 100, dist % 100,
           ky021_count,
           (unsigned)wheel_circ_mm(),
           (unsigned)hr_bpm, (unsigned)hr_finger,
           led, (unsigned)speed_limit_kmh, led_mode_names[led_mode]);
  link_send(line, 0);                            // skip this round if still sending the last one
}

/* Parse a whole unsigned decimal number; returns 1 on success */
static uint8_t parse_uint(const char *s, uint32_t *out)
{
  char *end;
  if (*s < '0' || *s > '9')
    return 0;
  unsigned long v = strtoul(s, &end, 10);
  if (*end != '\0')
    return 0;
  *out = (uint32_t)v;
  return 1;
}

/* Handle one command line from the ESP32 (case-insensitive):
 *   PING | RESET | LIMIT <5-99> | WHEEL <1-5> | LED <AUTO|RED|GREEN|OFF> */
static void link_handle_command(char *cmd)
{
  static char reply[96];

  /* upper-case, trim spaces at both ends */
  for (char *p = cmd; *p; p++)
    *p = (char)toupper((unsigned char)*p);
  while (*cmd == ' ')
    cmd++;
  size_t n = strlen(cmd);
  while (n > 0 && cmd[n - 1] == ' ')
    cmd[--n] = '\0';
  if (n == 0)
    return;                                      // empty line, ignore

  LINK_LOG("[LINK] <- %s\r\n", cmd);

  /* split "NAME ARG" */
  const char *arg = "";
  char *sp = strchr(cmd, ' ');
  if (sp)
  {
    *sp = '\0';
    arg = sp + 1;
    while (*arg == ' ')
      arg++;
  }

  uint32_t v;
  if (strcmp(cmd, "PING") == 0)
  {
    snprintf(reply, sizeof(reply), "{\"ack\":\"PONG\"}");
  }
  else if (strcmp(cmd, "RESET") == 0)
  {
    __disable_irq();                             // KY021 ISR also writes these
    distance_mm = 0;
    ky021_count = 0;
    __enable_irq();
    snprintf(reply, sizeof(reply), "{\"ack\":\"RESET\"}");
  }
  else if (strcmp(cmd, "LIMIT") == 0)
  {
    if (parse_uint(arg, &v) && v >= SPEED_LIMIT_MIN && v <= SPEED_LIMIT_MAX)
    {
      speed_limit_kmh = (uint8_t)v;
      apply_led(speed_kmh_x10());
      snprintf(reply, sizeof(reply), "{\"ack\":\"LIMIT\",\"limit\":%u}", (unsigned)speed_limit_kmh);
    }
    else
    {
      snprintf(reply, sizeof(reply), "{\"err\":\"LIMIT needs %u-%u\"}",
               SPEED_LIMIT_MIN, SPEED_LIMIT_MAX);
    }
  }
  else if (strcmp(cmd, "WHEEL") == 0)
  {
    if (parse_uint(arg, &v) && v >= 1 && v <= WHEEL_PRESET_COUNT)
    {
      wheel_idx = (uint8_t)(v - 1);
      print_wheel();
      snprintf(reply, sizeof(reply), "{\"ack\":\"WHEEL\",\"wheel\":%u}", (unsigned)wheel_circ_mm());
    }
    else
    {
      snprintf(reply, sizeof(reply), "{\"err\":\"WHEEL needs 1-%u\"}", (unsigned)WHEEL_PRESET_COUNT);
    }
  }
  else if (strcmp(cmd, "LED") == 0)
  {
    int mode = -1;
    for (int i = 0; i < 4; i++)
      if (strcmp(arg, led_mode_names[i]) == 0)
        mode = i;

    if (mode >= 0)
    {
      led_mode = (LedMode)mode;
      const char *led = apply_led(speed_kmh_x10());
      snprintf(reply, sizeof(reply), "{\"ack\":\"LED\",\"mode\":\"%s\",\"led\":\"%s\"}",
               led_mode_names[led_mode], led);
    }
    else
    {
      snprintf(reply, sizeof(reply), "{\"err\":\"LED needs AUTO/RED/GREEN/OFF\"}");
    }
  }
  else
  {
    snprintf(reply, sizeof(reply), "{\"err\":\"unknown command\"}");
  }

  link_reply(reply);
}

/* USART1 RX: one byte arrived. Collect bytes until '\n' or '\r',
 * then hand the line to the main loop (parsing in an ISR would be too slow). */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance == USART1)
  {
    char c = (char)link_rx_byte;

    if (c == '\n' || c == '\r')
    {
      if (link_rx_overflow)
      {
        link_rx_error = 1;                       // line too long
      }
      else if (link_rx_len > 0)
      {
        if (link_cmd_ready)
        {
          link_rx_error = 2;                     // main loop has not taken the last one yet
        }
        else
        {
          memcpy(link_cmd, link_rx_line, link_rx_len);
          link_cmd[link_rx_len] = '\0';
          link_cmd_ready = 1;
        }
      }
      link_rx_len = 0;
      link_rx_overflow = 0;
    }
    else if (link_rx_len < LINK_RX_BUF_LEN - 1)
    {
      link_rx_line[link_rx_len++] = c;
    }
    else
    {
      link_rx_overflow = 1;
    }

    HAL_UART_Receive_IT(&huart1, &link_rx_byte, 1);   // wait for the next byte
  }
}

/* USART1 error (noise, framing, overrun): drop the partial line and keep receiving */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance == USART1)
  {
    link_rx_len = 0;
    link_rx_overflow = 0;
    HAL_UART_Receive_IT(&huart1, &link_rx_byte, 1);   // returns BUSY if RX is still running, that's fine
  }
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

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
  MX_USART2_UART_Init();
  MX_ADC1_Init();
  MX_TIM2_Init();
  MX_TIM3_Init();
  MX_TIM5_Init();
  MX_USART1_UART_Init();
  /* USER CODE BEGIN 2 */
  HAL_TIM_Base_Start(&htim5);                  // 1 us free-running clock
  HAL_TIM_PWM_Start(&htim3, KY011_RED_CH);     // red LED PWM
  HAL_TIM_PWM_Start(&htim3, KY011_GREEN_CH);   // green LED PWM
  __HAL_TIM_SET_COMPARE(&htim3, KY011_RED_CH,   0);              // default: red off
  __HAL_TIM_SET_COMPARE(&htim3, KY011_GREEN_CH, LED_BRIGHTNESS); // default: green on
  HAL_ADC_Start_IT(&hadc1);                    // ADC waits for TIM2 trigger
  HAL_TIM_Base_Start(&htim2);                  // start triggering ADC at 100 Hz
  HAL_UART_Receive_IT(&huart1, &link_rx_byte, 1);  // start listening to the ESP32
  printf("\r\nBike computer boot OK\r\n");
  printf("Press blue button B1 to change wheel size\r\n");
  printf("Speed limit: %u km/h (KY011 red above, green otherwise)\r\n", SPEED_LIMIT_KMH);
  printf("ESP32 link: USART1 115200 8N1 (PA9 TX, PA10 RX), telemetry every %u ms\r\n", LINK_TX_PERIOD_MS);
  print_wheel();
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    uint32_t now = HAL_GetTick();

    /* --- B1 pressed: next wheel preset --- */
    if (b1_pressed)
    {
      b1_pressed = 0;
      wheel_idx = (wheel_idx + 1) % WHEEL_PRESET_COUNT;
      print_wheel();
    }

    /* --- turn off LD2 wheel-pulse flash --- */
    if (ld2_on && (now - ld2_on_ms >= LD2_BLINK_MS))
    {
      HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_RESET);
      ld2_on = 0;
    }

    /* --- ESP32 link: report RX problems, run a received command --- */
    if (link_rx_error)
    {
      uint8_t e = link_rx_error;
      link_rx_error = 0;
      link_reply(e == 1 ? "{\"err\":\"line too long\"}" : "{\"err\":\"busy, command dropped\"}");
    }
    if (link_cmd_ready)
    {
      link_handle_command(link_cmd);
      link_cmd_ready = 0;                       // ISR may now hand over the next line
    }

    /* --- ESP32 link: periodic telemetry --- */
    static uint32_t last_link_ms = 0;
    if (now - last_link_ms >= LINK_TX_PERIOD_MS)
    {
      last_link_ms = now;
      link_send_telemetry();
    }

#if HR_PLOT_MODE
    /* --- Serial Plotter mode: "signal,threshold" every ADC sample --- */
    if (hr_new_sample)
    {
      hr_new_sample = 0;
      printf("%d,%d\r\n", hr_signal, hr_threshold);
    }
#endif

    /* --- periodic status print --- */
    static uint32_t last_print_ms = 0;
    if (now - last_print_ms >= PRINT_PERIOD_MS)
    {
      last_print_ms = now;

      uint32_t spd  = speed_kmh_x10();

      /* KY011: AUTO = red when faster than speed_limit_kmh, otherwise green */
      const char *led = apply_led(spd);

      uint32_t dist = distance_mm / 10000U;                       // 0.01 km units
#if !HR_PLOT_MODE
      char hr_txt[24];
      if (!hr_finger)       snprintf(hr_txt, sizeof(hr_txt), "--- (no finger)");
      else if (hr_bpm == 0) snprintf(hr_txt, sizeof(hr_txt), "measuring...");
      else                  snprintf(hr_txt, sizeof(hr_txt), "%u bpm", hr_bpm);

      printf("Wheel %u mm | Speed %lu.%lu km/h | Dist %lu.%02lu km | Rev %lu | LED %s (%s, limit %u) | HR %s (sig %d, raw %u)\r\n",
             wheel_circ_mm(),
             spd / 10, spd % 10,
             dist / 100, dist % 100,
             ky021_count,
             led, led_mode_names[led_mode], (unsigned)speed_limit_kmh,
             hr_txt, hr_signal, ky039_raw);
#else
      (void)led;
      (void)dist;
#endif
      /* the JSON line for the ESP32 / Firebase is sent by link_send_telemetry() above */
    }
  }
  /* USER CODE END 3 */
}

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
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM = 16;
  RCC_OscInitStruct.PLL.PLLN = 336;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV4;
  RCC_OscInitStruct.PLL.PLLQ = 4;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief ADC1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_ADC1_Init(void)
{

  /* USER CODE BEGIN ADC1_Init 0 */

  /* USER CODE END ADC1_Init 0 */

  ADC_ChannelConfTypeDef sConfig = {0};

  /* USER CODE BEGIN ADC1_Init 1 */

  /* USER CODE END ADC1_Init 1 */

  /** Configure the global features of the ADC (Clock, Resolution, Data Alignment and number of conversion)
  */
  hadc1.Instance = ADC1;
  hadc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV4;
  hadc1.Init.Resolution = ADC_RESOLUTION_12B;
  hadc1.Init.ScanConvMode = DISABLE;
  hadc1.Init.ContinuousConvMode = DISABLE;
  hadc1.Init.DiscontinuousConvMode = DISABLE;
  hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING;
  hadc1.Init.ExternalTrigConv = ADC_EXTERNALTRIGCONV_T2_TRGO;
  hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
  hadc1.Init.NbrOfConversion = 1;
  hadc1.Init.DMAContinuousRequests = DISABLE;
  hadc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
  if (HAL_ADC_Init(&hadc1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure for the selected ADC regular channel its corresponding rank in the sequencer and its sample time.
  */
  sConfig.Channel = ADC_CHANNEL_0;
  sConfig.Rank = 1;
  sConfig.SamplingTime = ADC_SAMPLETIME_84CYCLES;
  if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN ADC1_Init 2 */

  /* USER CODE END ADC1_Init 2 */

}

/**
  * @brief TIM2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM2_Init(void)
{

  /* USER CODE BEGIN TIM2_Init 0 */

  /* USER CODE END TIM2_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};

  /* USER CODE BEGIN TIM2_Init 1 */

  /* USER CODE END TIM2_Init 1 */
  htim2.Instance = TIM2;
  htim2.Init.Prescaler = 8399;
  htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim2.Init.Period = 99;
  htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim2) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim2, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_UPDATE;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim2, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM2_Init 2 */

  /* USER CODE END TIM2_Init 2 */

}

/**
  * @brief TIM3 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM3_Init(void)
{

  /* USER CODE BEGIN TIM3_Init 0 */

  /* USER CODE END TIM3_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  /* USER CODE BEGIN TIM3_Init 1 */

  /* USER CODE END TIM3_Init 1 */
  htim3.Instance = TIM3;
  htim3.Init.Prescaler = 83;
  htim3.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim3.Init.Period = 999;
  htim3.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim3.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim3) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim3, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_Init(&htim3) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim3, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim3, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim3, &sConfigOC, TIM_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM3_Init 2 */

  /* USER CODE END TIM3_Init 2 */
  HAL_TIM_MspPostInit(&htim3);

}

/**
  * @brief TIM5 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM5_Init(void)
{

  /* USER CODE BEGIN TIM5_Init 0 */

  /* USER CODE END TIM5_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};

  /* USER CODE BEGIN TIM5_Init 1 */

  /* USER CODE END TIM5_Init 1 */
  htim5.Instance = TIM5;
  htim5.Init.Prescaler = 83;
  htim5.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim5.Init.Period = 4294967295;
  htim5.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim5.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim5) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim5, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim5, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM5_Init 2 */

  /* USER CODE END TIM5_Init 2 */

}

/**
  * @brief USART1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART1_UART_Init(void)
{

  /* USER CODE BEGIN USART1_Init 0 */

  /* USER CODE END USART1_Init 0 */

  /* USER CODE BEGIN USART1_Init 1 */

  /* USER CODE END USART1_Init 1 */
  huart1.Instance = USART1;
  huart1.Init.BaudRate = 115200;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART1_Init 2 */

  /* USER CODE END USART1_Init 2 */

}

/**
  * @brief USART2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART2_UART_Init(void)
{

  /* USER CODE BEGIN USART2_Init 0 */

  /* USER CODE END USART2_Init 0 */

  /* USER CODE BEGIN USART2_Init 1 */

  /* USER CODE END USART2_Init 1 */
  huart2.Instance = USART2;
  huart2.Init.BaudRate = 115200;
  huart2.Init.WordLength = UART_WORDLENGTH_8B;
  huart2.Init.StopBits = UART_STOPBITS_1;
  huart2.Init.Parity = UART_PARITY_NONE;
  huart2.Init.Mode = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART2_Init 2 */

  /* USER CODE END USART2_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin : B1_Pin */
  GPIO_InitStruct.Pin = B1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(B1_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : LD2_Pin */
  GPIO_InitStruct.Pin = LD2_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LD2_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : KY021_Pin */
  GPIO_InitStruct.Pin = KY021_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(KY021_GPIO_Port, &GPIO_InitStruct);

  /* EXTI interrupt init*/
  HAL_NVIC_SetPriority(EXTI9_5_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI9_5_IRQn);

  HAL_NVIC_SetPriority(EXTI15_10_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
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
  /* User can add his own implementation to report the HAL error return state */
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
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
