#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "uart_set.h"
#include "rgb_set.h"

static uint16_t r_state = 0;
static uint16_t g_state = 0;
static uint16_t b_state = 0;

static void print_status(void)
{
    char status[64];
    snprintf(status, sizeof(status), "Red:%s Green:%s Blue:%s\r\n",
             r_state ? "ON" : "OFF",
             g_state ? "ON" : "OFF",
             b_state ? "ON" : "OFF");
    uart_write_bytes(UART_PORT_NUM, status, strlen(status));
}

void app_main(void)
{
    rgb_init();
    uart_init();
    rgb_set_color(r_state, g_state, b_state);

    char buf[64] = {0};

    while (1) {
        if (uart_read_bytes(UART_PORT_NUM, buf, sizeof(buf), 20 / portTICK_PERIOD_MS)) {
            if (strcmp(buf, "R ON") == 0) {
                r_state = RGB_DUTY_MAX;
            } else if (strcmp(buf, "R OFF") == 0) {
                r_state = 0;
            } else if (strcmp(buf, "G ON") == 0) {
                g_state = RGB_DUTY_MAX;
            } else if (strcmp(buf, "G OFF") == 0) {
                g_state = 0;
            } else if (strcmp(buf, "B ON") == 0) {
                b_state = RGB_DUTY_MAX;
            } else if (strcmp(buf, "B OFF") == 0) {
                b_state = 0;
            } else if (strcmp(buf, "A ON") == 0) {
                r_state = RGB_DUTY_MAX;
                g_state = RGB_DUTY_MAX;
                b_state = RGB_DUTY_MAX;
            } else if (strcmp(buf, "A OFF") == 0) {
                r_state = 0;
                g_state = 0;
                b_state = 0;
            } else {
                continue;
            }

            memset(buf, 0, sizeof(buf));
            rgb_set_color(r_state, g_state, b_state);
            print_status();
        }
    }
}