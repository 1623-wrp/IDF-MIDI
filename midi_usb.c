#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "usb/usb_host.h"
#include "usb/usb_types_ch9.h"
#include "usb/usb_helpers.h"


#define USB_HOST_PRIORITY   (tskIDLE_PRIORITY + 1)
#define USB_CLASS_AUDIO      0x01
#define USB_SUBCLASS_MIDISTREAMING 0x03
#define USB_B_DESCRIPTOR_TYPE_INTERFACE 0x04
#define USB_B_DESCRIPTOR_TYPE_ENDPOINT  0x05



#define MAX_PACKET_SIZE_SUPPORTED 2048  // Limite máximo de MPS suportado pelo ESP32

static const char *TAG = "midi_host";

typedef struct {
    usb_device_handle_t dev_hdl;
    uint8_t dev_addr;
    usb_transfer_t *out_transfer;
} midi_dev_t;

static midi_dev_t s_midi_dev = {0};
static usb_host_client_handle_t client_hdl;
static SemaphoreHandle_t midi_mutex = NULL;
static volatile bool midi_transfer_in_progress = false;
static QueueHandle_t midi_queue;

typedef struct {
    uint8_t message[4];
    size_t length;
} midi_message_t;


// Função personalizada de vprintf para redirecionar os logs
static int uart_vprintf(const char *fmt, va_list args)
{
    char buffer[256];
    int len = vsnprintf(buffer, sizeof(buffer), fmt, args);
    if (len > 0) {
        printf("%s", buffer); // Saída padrão (pode ser ajustado para UART se desejado)
    }
    return len;
}

void usb_event_callback(const usb_host_client_event_msg_t *event_msg, void *arg)
{
	 switch (event_msg->event) {
        case USB_HOST_CLIENT_EVENT_NEW_DEV:
            ESP_LOGI(TAG, "Novo dispositivo USB conectado, endereço: %d", event_msg->new_dev.address);
            s_midi_dev.dev_addr = event_msg->new_dev.address;
            break;
        case USB_HOST_CLIENT_EVENT_DEV_GONE:
            ESP_LOGI(TAG, "Dispositivo USB desconectado");
            if (s_midi_dev.out_transfer) {
                usb_host_transfer_free(s_midi_dev.out_transfer);
                s_midi_dev.out_transfer = NULL;
            }
            if (s_midi_dev.dev_hdl) {
                s_midi_dev.dev_hdl = NULL;
            }
            s_midi_dev.dev_addr = 0;
            midi_transfer_in_progress = false;
            break;
        default:
            ESP_LOGI(TAG, "Evento USB não tratado: %d", event_msg->event);
            break;
    }
}


static void usb_lib_task(void *arg)
{
    ESP_LOGI(TAG, "Tarefa da biblioteca USB iniciada");
    while (1) {
        uint32_t event_flags;
        usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
    }
}

static void usb_client_task(void *arg)
{
    ESP_LOGI(TAG, "Tarefa do cliente USB iniciada");
    while (1) {
        usb_host_client_handle_events(client_hdl, portMAX_DELAY);
    }
}
static void midi_out_transfer_cb(usb_transfer_t *transfer)
{
    if (transfer->status == 0) {
        ESP_LOGI(TAG, "Transferência MIDI OUT concluída com sucesso");
    } else {
        ESP_LOGE(TAG, "Erro na transferência MIDI OUT: %d", transfer->status);
    }
    midi_transfer_in_progress = false;
}

static esp_err_t find_midi_interface(usb_device_handle_t dev_hdl, uint8_t *interface_num, uint8_t *alt_setting, uint8_t *out_ep, uint16_t *ep_out_mps)
{
	
const usb_config_desc_t *config_desc;
    esp_err_t ret = usb_host_get_active_config_descriptor(dev_hdl, &config_desc);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao obter descritor de configuração: %s", esp_err_to_name(ret));
        return ret;
    }

    const usb_standard_desc_t *desc = (const usb_standard_desc_t *)config_desc;
    const usb_intf_desc_t *intf = NULL;
    const usb_ep_desc_t *ep = NULL;
    uint8_t found_out_ep = 0;
    int offset = 0;

    ESP_LOGI(TAG, "Descritores USB encontrados (wTotalLength=%d):", config_desc->wTotalLength);
    while ((desc = usb_parse_next_descriptor(desc, config_desc->wTotalLength, &offset)) != NULL) {
        if (desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            intf = (const usb_intf_desc_t *)desc;
            ESP_LOGI(TAG, "Interface: bInterfaceNumber=%d, bInterfaceClass=0x%02X, bInterfaceSubClass=0x%02X, bAlternateSetting=%d",
                     intf->bInterfaceNumber, intf->bInterfaceClass, intf->bInterfaceSubClass, intf->bAlternateSetting);
            if ((intf->bInterfaceClass == USB_CLASS_AUDIO && intf->bInterfaceSubClass == USB_SUBCLASS_MIDISTREAMING) ||
                (intf->bInterfaceClass == 0xFF && intf->bInterfaceSubClass == 0x03)) { // Suporte para interface proprietária da GT-1
                *interface_num = intf->bInterfaceNumber;
                *alt_setting = intf->bAlternateSetting;
                ESP_LOGI(TAG, "Interface MIDI encontrada: Número=%d, AltSetting=%d", *interface_num, *alt_setting);
                found_out_ep = 0;
                
            } else {
                intf = NULL;
            }
        } else if (desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT && intf != NULL) {
            ep = (const usb_ep_desc_t *)desc;
            ESP_LOGI(TAG, "Endpoint: bEndpointAddress=0x%02X, bmAttributes=0x%02X, wMaxPacketSize=%d",
                     ep->bEndpointAddress, ep->bmAttributes, ep->wMaxPacketSize);
            if ((ep->bmAttributes & 0x03) == 0x02 || (ep->bmAttributes & 0x03) == 0x03) { // Bulk ou Interrupt
                if (!(ep->bEndpointAddress & 0x80)) { // Endpoint OUT
                    if (ep->wMaxPacketSize > MAX_PACKET_SIZE_SUPPORTED) {
                        ESP_LOGW(TAG, "Endpoint OUT com MaxPacketSize=%d excede o limite suportado (%d)", ep->wMaxPacketSize, MAX_PACKET_SIZE_SUPPORTED);
                        continue;
                    }
                    *out_ep = ep->bEndpointAddress;
                    *ep_out_mps = ep->wMaxPacketSize;
                    found_out_ep = 1;
                    ESP_LOGI(TAG, "Endpoint OUT encontrado: 0x%02X, MaxPacketSize=%d", *out_ep, *ep_out_mps);
                    return ESP_OK;
                }
            }
        }
    }

    if (found_out_ep) {
        return ESP_OK;
    } else {
        ESP_LOGE(TAG, "Não foi possível encontrar o endpoint MIDI OUT necessário");
        return ESP_ERR_NOT_FOUND;
    }
}

static esp_err_t midi_device_init(void)
{
    esp_err_t ret;
    uint8_t interface_num, alt_setting, out_ep;
    uint16_t ep_out_mps;
    
    ret = find_midi_interface(s_midi_dev.dev_hdl, &interface_num, &alt_setting, &out_ep, &ep_out_mps);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao encontrar interface MIDI: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = usb_host_interface_claim(client_hdl, s_midi_dev.dev_hdl, interface_num, alt_setting);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao reivindicar interface: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = usb_host_transfer_alloc(ep_out_mps, 0, &s_midi_dev.out_transfer);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao alocar transferência OUT: %s", esp_err_to_name(ret));
        return ret;
    }
   
    s_midi_dev.out_transfer->device_handle = s_midi_dev.dev_hdl;
    s_midi_dev.out_transfer->bEndpointAddress = out_ep;
    s_midi_dev.out_transfer->callback = midi_out_transfer_cb;
    s_midi_dev.out_transfer->context = NULL;
    s_midi_dev.out_transfer->num_bytes = ep_out_mps;
    
    ESP_LOGI(TAG, "Inicialização MIDI concluída com sucesso");
    return ESP_OK;
   
}

static void send_midi_message(uint8_t *message, size_t length)
{
    midi_message_t midi_msg;
    memcpy(midi_msg.message, message, length);
    midi_msg.length = length;
    if (xQueueSend(midi_queue, &midi_msg, portMAX_DELAY) != pdTRUE) {
        ESP_LOGE(TAG, "Falha ao adicionar mensagem MIDI na fila");
    }
}

void convert_and_send_midi_message(uint8_t *midi_msg, size_t length)
{
    uint8_t usb_midi_packet[4];
    uint8_t status = midi_msg[0];
    uint8_t cin = 0;

    if ((status & 0xF0) == 0xC0) {
        cin = 0xC; // Program Change
        usb_midi_packet[1] = midi_msg[0];
        usb_midi_packet[2] = midi_msg[1];
        usb_midi_packet[3] = 0;
    } else if ((status & 0xF0) == 0xB0) {
        // Control Change
        cin = 0xB;
        usb_midi_packet[1] = midi_msg[0];
        usb_midi_packet[2] = midi_msg[1];
        usb_midi_packet[3] = midi_msg[2];
    } else {
        ESP_LOGW(TAG, "Status MIDI não suportado para este caso: 0x%02X", status);
        return;
    }

    usb_midi_packet[0] = (0 << 4) | cin; // Cable Number = 0
    send_midi_message(usb_midi_packet, 4);
     vTaskDelay(pdMS_TO_TICKS(30));
}

// Adiciona função para enviar SysEx via USB-MIDI
void send_sysex_message(const uint8_t *sysex, size_t length)
{
    size_t i = 0;
    while (i < length) {
        uint8_t usb_midi_packet[4] = {0};
        size_t remaining = length - i;
        if (i == 0 && remaining <= 3) {
            // SysEx ends in this packet
            if (remaining == 1) usb_midi_packet[0] = 0x5;
            else if (remaining == 2) usb_midi_packet[0] = 0x6;
            else usb_midi_packet[0] = 0x7;
        } else if (i == 0) {
            usb_midi_packet[0] = 0x4; // SysEx start
        } else if (remaining <= 3) {
            if (remaining == 1) usb_midi_packet[0] = 0x5;
            else if (remaining == 2) usb_midi_packet[0] = 0x6;
            else usb_midi_packet[0] = 0x7;
        } else {
            usb_midi_packet[0] = 0x4; // SysEx continue
        }
        for (int j = 0; j < 3 && i < length; ++j, ++i) {
            usb_midi_packet[j + 1] = sysex[i];
        }
        send_midi_message(usb_midi_packet, 4);
         
    }
}

static void midi_sender_task(void *arg)
{
    midi_message_t midi_msg;
    while (1) {
        if (xQueueReceive(midi_queue, &midi_msg, portMAX_DELAY) == pdTRUE) {
            while (midi_transfer_in_progress) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            if (xSemaphoreTake(midi_mutex, portMAX_DELAY) == pdTRUE) {
                if (s_midi_dev.dev_hdl && s_midi_dev.out_transfer) {
                    midi_transfer_in_progress = true;
                    s_midi_dev.out_transfer->num_bytes = midi_msg.length;
                    memcpy(s_midi_dev.out_transfer->data_buffer, midi_msg.message, midi_msg.length);
                    esp_err_t ret = usb_host_transfer_submit(s_midi_dev.out_transfer);
                    if (ret != ESP_OK) {
                        ESP_LOGE(TAG, "usb_host_transfer_submit falhou: %s", esp_err_to_name(ret));
                        midi_transfer_in_progress = false;
                    }
                }
                xSemaphoreGive(midi_mutex);
            }
        }
    }
}


void sendmidipc(uint8_t num, uint8_t channel){
	
uint8_t midi_msg[2] = {(0xC0| (channel & 0x0F)), num}; // Canal 1 (0xC0)
convert_and_send_midi_message(midi_msg, 2);

}

void sendmidicc(uint8_t channel,uint8_t num, uint8_t pr){
	
uint8_t midi_msg[3] = {(0xB0 | (channel & 0x0F)), num, pr}; // Canal 1 (0xC0)
convert_and_send_midi_message(midi_msg, 3);

}


static void midi_device_cleanup(void)
{
    if (xSemaphoreTake(midi_mutex, portMAX_DELAY) == pdTRUE) {
        if (s_midi_dev.out_transfer) {
            usb_host_transfer_free(s_midi_dev.out_transfer);
            s_midi_dev.out_transfer = NULL;
        }
        if (s_midi_dev.dev_hdl) {
            usb_host_interface_release(client_hdl, s_midi_dev.dev_hdl, 0xFF);
            usb_host_device_close(client_hdl, s_midi_dev.dev_hdl);
            s_midi_dev.dev_hdl = NULL;
        }
        s_midi_dev.dev_addr = 0;
        midi_transfer_in_progress = false;
        xSemaphoreGive(midi_mutex);
    }
}


static void init_usb_comms_host(void *arg)
{
    esp_log_level_set(TAG, ESP_LOG_DEBUG);
    esp_log_set_vprintf(uart_vprintf);

  
    esp_err_t ret;


    // Cria mutex MIDI
    midi_mutex = xSemaphoreCreateMutex();
    if (midi_mutex == NULL) {
        ESP_LOGE(TAG, "Falha ao criar mutex MIDI");
        return;
    }

    // Cria fila MIDI
    midi_queue = xQueueCreate(50, sizeof(midi_message_t));
    if (midi_queue == NULL) {
        ESP_LOGE(TAG, "Falha ao criar fila MIDI");
        return;
    }

    // Configuração do host USB
    usb_host_config_t host_config = {
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    ESP_ERROR_CHECK(usb_host_install(&host_config));

    // Configuração do cliente USB
    usb_host_client_config_t client_config = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = {
            .client_event_callback = usb_event_callback,
            .callback_arg = NULL,
        }
    };
    ESP_ERROR_CHECK(usb_host_client_register(&client_config, &client_hdl));

    // Inicia tarefas
    xTaskCreate(usb_lib_task, "usb_lib", 3 * 1024, NULL, USB_HOST_PRIORITY, NULL);
    xTaskCreate(usb_client_task, "usb_client_task", 3 * 1024, NULL, USB_HOST_PRIORITY - 1, NULL);
    xTaskCreate(midi_sender_task, "midi_sender_task", 3 * 1024, NULL, USB_HOST_PRIORITY, NULL);
   
    bool device_was_connected = false;
    while (1) {
        if (s_midi_dev.dev_hdl == NULL) {
            uint8_t dev_addr_list[1];
            int num_dev;
            ret = usb_host_device_addr_list_fill(1, dev_addr_list, &num_dev);
            if (ret == ESP_OK && num_dev > 0) {
                s_midi_dev.dev_addr = dev_addr_list[0];
                ret = usb_host_device_open(client_hdl, s_midi_dev.dev_addr, &s_midi_dev.dev_hdl);
                if (ret == ESP_OK) {
                    ret = midi_device_init();
                    if (ret != ESP_OK) {
                        midi_device_cleanup();
                    } else {
                        device_was_connected = true;
                    }
                }
            }
         
          vTaskDelay(pdMS_TO_TICKS(500));
        } else {
        device_was_connected = true;
         vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
}



void usb_host_task(void){
	
	    xTaskCreate(init_usb_comms_host, "init_usb_comms_host", 8 * 1024, NULL, 10, NULL);
	    vTaskDelay(pdMS_TO_TICKS(500));
	    
   }
