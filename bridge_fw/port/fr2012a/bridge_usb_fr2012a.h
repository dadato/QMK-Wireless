/* FR2012A 接收器：EP1 Boot 键盘、EP2 RID2..5、EP3 独立 Raw32。 */
#ifndef BRIDGE_USB_FR2012A_H
#define BRIDGE_USB_FR2012A_H

#include <stdint.h>

void bridge_usb_fr2012a_init(void);
void bridge_usb_fr2012a_poll(void);
void bridge_usb_fr2012a_link_disconnected(void);
int bridge_usb_fr2012a_send_report(uint8_t rid, const uint8_t *payload, uint8_t len);
int bridge_usb_fr2012a_raw_in(const uint8_t *payload, uint8_t len);
int bridge_usb_fr2012a_send(const uint8_t *payload, uint8_t len);
int bridge_usb_fr2012a_set_ids(uint16_t vid, uint16_t pid);
int bridge_usb_fr2012a_set_name(const uint8_t *name, uint8_t len);

#endif
