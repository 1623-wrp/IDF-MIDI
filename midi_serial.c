#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_system.h"

// Substitua com seu driver USB MIDI Host real
#include "midi_usb.h"

#define TAG "MIDI_CONVERTER"

// UART Config
#define MIDI_UART_NUM          UART_NUM_1
#define MIDI_UART_TX_PIN       5  // pode deixar sem uso
#define MIDI_UART_RX_PIN       6  // conecte aqui o TX da outra placa
#define MIDI_UART_BAUDRATE     31250
#define MIDI_BUFFER_SIZE       128

// Buffer para recepção
static uint8_t midi_rx_buffer[MIDI_BUFFER_SIZE];

/* --------------------------------------------------
   Envio de mensagens via USB MIDI Host
   -------------------------------------------------- */
/*void sendmidipc(uint8_t num, uint8_t channel)
{
    uint8_t msg[2];
    msg[0] = 0xC0 | (channel & 0x0F);  // Status + canal
    msg[1] = num;                      // Número do programa
    usb_midi_host_send(msg, 2);
    ESP_LOGI(TAG, "USB PC ch:%d num:%d", channel + 1, num);
}

void sendmidicc(uint8_t channel, uint8_t num, uint8_t pr)
{
    uint8_t msg[3];
    msg[0] = 0xB0 | (channel & 0x0F);  // Status + canal
    msg[1] = num;                      // Número do controle
    msg[2] = pr;                       // Valor
    usb_midi_host_send(msg, 3);
    ESP_LOGI(TAG, "USB CC ch:%d num:%d val:%d", channel + 1, num, pr);
}*/

/* --------------------------------------------------
   Inicialização da UART
   -------------------------------------------------- */
static void midi_uart_init(void)
{
    uart_config_t uart_config = {
        .baud_rate = MIDI_UART_BAUDRATE,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    uart_driver_install(MIDI_UART_NUM, MIDI_BUFFER_SIZE * 2, 0, 0, NULL, 0);
    uart_param_config(MIDI_UART_NUM, &uart_config);
    uart_set_pin(MIDI_UART_NUM, MIDI_UART_TX_PIN, MIDI_UART_RX_PIN,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);

    ESP_LOGI(TAG, "UART MIDI RX inicializado (RX=%d, baud=%d)",
             MIDI_UART_RX_PIN, MIDI_UART_BAUDRATE);
}

/* --------------------------------------------------
   Tarefa de recepção MIDI
   -------------------------------------------------- */
void midi_serial_task(void *arg)
{
    int rx_length = 0;

    while (1)
    {
        rx_length = uart_read_bytes(MIDI_UART_NUM, midi_rx_buffer,
                                    (MIDI_BUFFER_SIZE - 1), pdMS_TO_TICKS(5));

        if (rx_length > 0)
        {
            for (int i = 0; i < rx_length; i++)
            {
                uint8_t status = midi_rx_buffer[i];

                if (status & 0x80) // byte de status
                {
                    uint8_t cmd = status & 0xF0;
                    uint8_t channel = status & 0x0F;

                    switch (cmd)
                    {
                        case 0xC0: // Program Change
                            if (i + 1 < rx_length)
                            {
                                uint8_t program = midi_rx_buffer[i + 1];
                                sendmidipc(program, channel);
                                i += 1;
                            }
                            break;

                        case 0xB0: // Control Change
                            if (i + 2 < rx_length)
                            {
                                uint8_t cc_num = midi_rx_buffer[i + 1];
                                uint8_t cc_val = midi_rx_buffer[i + 2];
                                sendmidicc(channel, cc_num, cc_val);
                                i += 2;
                            }
                            break;

                        default:
                            // outros tipos podem ser tratados aqui (Note On, Off etc)
                            break;
                    }
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

void start_comm_rx(void)
{
	    ESP_LOGI(TAG, "Iniciando Conversor UART → USB MIDI Host");

    midi_uart_init();

   

    // Cria a task de leitura serial
    xTaskCreatePinnedToCore(midi_serial_task, "midi_serial_task",
                            4096, NULL, 5, NULL, 1);
}

