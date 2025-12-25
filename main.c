/*
 * main.c
 *
 *  Created on: 10 de out. de 2025
 *      Author: Paulo
 */
 
 #include <stdio.h>
#include <string.h>
#include <sys/unistd.h>
#include <sys/stat.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_vfs.h"
#include "esp_vfs_fat.h"
#include "esp_ota_ops.h"
#include "sys/param.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_crc.h"
#include "esp_now.h"
#include "driver/i2c.h"
#include "esp_intr_alloc.h"
#include "usb/usb_host.h"
#include "esp_private/periph_ctrl.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "usb/usb_host.h"
#include "midi_serial.h"
#include "midi_usb.h"


static const char *TAG = "app_main";
bool modo_update = false;  // defini��o real
static __attribute__((unused)) SemaphoreHandle_t I2CMutex;



void app_main(void)
{

ESP_LOGI(TAG, "Midi Host Usb");
 usb_host_task();
 
 ESP_LOGI(TAG, "Init MIDI Serial");
    start_comm_rx();
}

