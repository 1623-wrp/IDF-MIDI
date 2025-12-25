/*
 * midi_usb.h
 *
 *  Created on: 30 de jul. de 2025
 *      Author: Paulo
 */

#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#ifndef MAIN_MIDI_USB_H_
#define MAIN_MIDI_USB_H_


void usb_host_task(void);
void convert_and_send_midi_message(uint8_t *midi_msg, size_t length);
void send_sysex_message(const uint8_t *sysex, size_t length);
void sendmidipc(uint8_t num, uint8_t channel);
void sendmidicc(uint8_t channel,uint8_t num, uint8_t pr);


#endif /* MAIN_MIDI_USB_H_ */
