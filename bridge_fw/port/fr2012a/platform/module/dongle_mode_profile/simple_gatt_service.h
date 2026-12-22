#ifndef SP_GATT_PROFILE_H
#define SP_GATT_PROFILE_H

#include "gatt_api.h"
#include "gatt_sig_uuid.h"

enum {
    SP_IDX_SERVICE,
    SP_IDX_RX_DECLARATION,
    SP_IDX_RX_VALUE,
    SP_IDX_TX_DECLARATION,
    SP_IDX_TX_VALUE,
    SP_IDX_TX_CFG,
    SP_IDX_NB,
};

#define SP_SVC_UUID 0xFFF0
#define SP_RX_UUID  0xFFF1
#define SP_TX_UUID  0xFFF2

extern const gatt_attribute_t simple_profile_att_table[];
extern uint16_t nb_report;
void sp_gatt_add_service(void);
uint8_t dongle_mode_sent_data(const uint8_t *data, uint8_t len);

#endif
