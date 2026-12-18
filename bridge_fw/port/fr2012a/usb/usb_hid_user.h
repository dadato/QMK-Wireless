#ifndef __USB_HID_USER_H__
#define __USB_HID_USER_H__

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "usb_core.h"
#include "usb_dev.h"

#define HID_GET_REPORT   0x01
#define HID_GET_IDLE     0x02
#define HID_GET_PROTOCOL 0x03
#define HID_SET_REPORT   0x09
#define HID_SET_IDLE     0x0A
#define HID_SET_PROTOCOL 0x0B
#define USB_RAW_REPORT_SIZE 32u
#define USB_RAW_QUEUE_DEPTH 8u

void usb_hid_init(void);
uint8_t usb_hid_led_state(void);
uint8_t usb_hid_take_led_change(void);
bool usb_hid_send_report(uint8_t rid, const uint8_t *data, uint8_t len);
bool usb_hid_raw_in(const uint8_t *data, uint8_t len);
bool usb_hid_raw_out_peek(uint8_t data[USB_RAW_REPORT_SIZE]);
void usb_hid_raw_out_release(void);
void usb_hid_raw_poll(void);
void usb_hid_get_diagnostics(uint32_t counters[4]);
void usb_hid_link_disconnected(void);

#endif
