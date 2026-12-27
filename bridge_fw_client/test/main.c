#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wb_fr2012.h"
#include "wb_session.h"
#include "wb_host.h"
#include "wb_transport.h"
#include "host.h"
#include "quantum/keycode_config.h"
#ifndef WB_TX_QUEUE_SIZE
#define WB_TX_QUEUE_SIZE 32u
#endif
keymap_config_t keymap_config;
static host_driver_t *driver;
host_driver_t *host_get_driver(void) { return driver; }
void host_set_driver(host_driver_t *value) { driver = value; }
static uint32_t now;
static uint32_t last_rx;
static bool accept = true, usb;
static wb_frame_t sent[256];
static unsigned count, received, cancelled, restarted;
const wb_board_config_t wb_board_config = {0};
static bool usb_present(void) { return usb; }
static bool sample;
static bool batt_sample(uint16_t *mv, uint8_t *pct, bool *charging) {
    if (!sample) { return false; }
    *mv=3900; *pct=72; *charging=true; return true;
}
const wb_board_ops_t wb_board_ops = {.usb_present = usb_present, .batt_sample=batt_sample};
uint32_t wb_now_ms(void) { return now; }
void wb_uart_start(void) {}
void wb_uart_stop(void) {}
void wb_uart_restart(void) { ++restarted; }
void wb_uart_cancel_pending(void) { ++cancelled; }
void wb_uart_note_rx(void) { last_rx = now; }
uint32_t wb_uart_rx_age_ms(void) { return now - last_rx; }
bool wb_uart_poll(wb_frame_t *out) { (void)out; return false; }
void clear_keyboard(void) {}
uint16_t wb_uart_send(uint8_t type, uint8_t seq, const uint8_t *pl, uint8_t len) {
    if (!accept) { return 0; }
    assert(count < 256);
    sent[count].type = type; sent[count].seq = seq; sent[count].len = len;
    memcpy(sent[count++].payload, pl, len);
    return len + WB_FRAME_OVERHEAD;
}
void raw_hid_receive(uint8_t *data, uint8_t len) {
    ++received;
    assert(wb_tx_raw(data, len) == 32u);
}
static void acknowledge(const wb_frame_t *f, uint8_t status) {
    wb_frame_t ack = {.type=WB_TYPE_ACK, .len=3,
                     .payload={f->type, f->seq, status}};
    wb_on_frame(&ack);
}
static void drain(void) {
    for (unsigned i = 0; i < 40; ++i) {
        unsigned before = count;
        wb_task();
        if (count > before) { acknowledge(&sent[count-1], 0); }
    }
}
/* 推进时间并逐帧确认，确保队列彻底排空（含重传与周期轮询）。 */
static void settle(void) {
    for (unsigned i = 0; i < 80; ++i) {
        unsigned before = count;
        wb_task();
        if (count > before) { acknowledge(&sent[count-1], 0); }
        now += 121u;
    }
}
static void stop_and_wait(void) {
    uint8_t key[8] = {1}, raw[32] = {0};
    count=0;
    assert(wb_tx_hid(WB_HID_KEYBOARD,key,8)==8 && wb_tx_raw(raw,32)==32);
    wb_task(); assert(count==1 && sent[0].type==WB_TYPE_HID);
    for (unsigned i=0;i<10;++i) { wb_task(); }
    assert(count==1);
    wb_frame_t ack={.type=WB_TYPE_ACK,.len=3,
                   .payload={WB_TYPE_RAW,sent[0].seq,0}};
    wb_on_frame(&ack); wb_task(); assert(count==1);
    ack.payload[0]=sent[0].type; ++ack.payload[1];
    wb_on_frame(&ack); wb_task(); assert(count==1);
    ack.payload[1]=sent[0].seq; ack.len=2;
    wb_on_frame(&ack); wb_task(); assert(count==1);
    acknowledge(&sent[0],6); wb_task(); assert(count==1);
    now=119; wb_task(); assert(count==1);
    now=120; wb_task();
    assert(count==2 && !memcmp(&sent[0],&sent[1],sizeof(sent[0])));
    acknowledge(&sent[0],0); wb_task();
    assert(count==3 && sent[2].type==WB_TYPE_RAW);
    acknowledge(&sent[0],0); wb_task(); assert(count==3);
    acknowledge(&sent[2],0); drain(); assert(count==3);
    now=0; count=0;
    assert(wb_tx_hid(WB_HID_KEYBOARD,key,8)==8); wb_task(); assert(count==1);
    wb_mode_request(WB_MODE_BLE);
    wb_task(); assert(count==1); /* 切换也不能越过在途帧。 */
    acknowledge(&sent[0],0); drain();
    assert(count==7 && sent[6].payload[0]==WB_CMD_SET_MODE);
    count=0; now=UINT32_MAX-50u;
    assert(wb_tx_hid(WB_HID_KEYBOARD,key,8)==8); /* 同步活动时间，避免触发OFFLINE。 */
    assert(wb_cmd_enqueue(WB_CMD_GET_STATUS,NULL,0));
    wb_task(); assert(count==1);
    for (unsigned i=0;i<6;++i) {
        now+=120u; wb_task();
        assert(count==i+2 && !memcmp(&sent[0],&sent[count-1],sizeof(sent[0])));
    }
    acknowledge(&sent[0],0); wb_task(); assert(count==8);
    assert(sent[7].seq!=sent[0].seq);
    acknowledge(&sent[7],0); drain(); assert(count==8);
    count=0; now=0;
}
static bool decode(const uint8_t *b, unsigned n, wb_frame_t *f) {
    bool result = false;
    for (unsigned i = 0; i < n; ++i) { result = wb_rx_byte(b[i], f) || result; }
    return result;
}
static void framing(void) {
    uint8_t b[WB_FRAME_MAX], pl[65] = {0};
    wb_frame_t f;
    assert(wb_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u);
    unsigned n = wb_encode(b, sizeof(b), WB_TYPE_COMMAND, 7, (uint8_t[]){0x38,0}, 2);
    assert(n == 12 && b[0] == 0xD3 && b[1] == 0x91 && b[2] == 3 && b[3] == 0x22 && b[4] == 7 && b[5] == 2);
    wb_rx_reset(); assert(decode(b,n,&f)); assert(f.len == 2 && f.payload[0] == 0x38);
    b[n-1] ^= 1; assert(!decode(b,n,&f)); b[n-1] ^= 1; assert(decode(b,n,&f));
    for (unsigned len = 0; len <= 64; ++len) {
        n = wb_encode(b,sizeof(b),WB_TYPE_RAW,1,pl,len); assert(n == len+10);
        assert(decode(b,n,&f) && f.len == len);
    }
    for (uint8_t t = WB_TYPE_STATUS; t <= WB_TYPE_MAX; ++t) {
        n = wb_encode(b, sizeof(b), t, 1, pl, 2);
        assert(n == 12);
        wb_rx_reset();
        assert(decode(b, n, &f) && f.type == t && f.len == 2);
    }
    assert(!wb_encode(b, sizeof(b), (uint8_t)(WB_TYPE_MAX + 1u), 1, pl, 2));
    assert(!wb_encode(b,sizeof(b),WB_TYPE_RAW,1,pl,65));
    assert(!wb_encode(b,9,WB_TYPE_RAW,1,NULL,0));
    assert(!wb_encode(b,sizeof(b),WB_TYPE_RAW,1,NULL,1));
    uint8_t old[] = {0xAA,0x55,0,0,0,0,0,0}; assert(!decode(old,sizeof(old),&f));
    n=wb_encode(b,sizeof(b),WB_TYPE_STATUS,1,pl,8);
    wb_rx_reset(); assert(!decode(b,6,&f));
    now+=21u; assert(decode(b,n,&f));
    wb_rx_reset();
    uint8_t broken[]={WB_SOF0,WB_SOF1,WB_VERSION,WB_TYPE_RAW,9,8};
    assert(!decode(broken,sizeof(broken),&f));
    assert(decode(b,n,&f) && f.type==WB_TYPE_STATUS);
    now=0;
    for(unsigned len=0;len<=WB_MAX_PAYLOAD;++len) {
        uint8_t payload[WB_MAX_PAYLOAD];
        for(unsigned i=0;i<len;++i) payload[i]=(uint8_t)(i*37u+len);
        uint8_t frame[WB_FRAME_MAX];
        unsigned size=wb_encode(frame,sizeof(frame),WB_TYPE_RAW,(uint8_t)len,payload,(uint8_t)len);
        wb_rx_reset(); assert(decode(frame,size,&f) && f.len==len && !memcmp(f.payload,payload,len));
        frame[size-1]^=1u; wb_rx_reset(); assert(!decode(frame,size,&f));
        assert(decode(b,n,&f) && f.type==WB_TYPE_STATUS);
    }
    b[2]=2; assert(!decode(b,n,&f)); b[2]=3;
    b[5]=65; assert(!decode(b,6,&f));
    wb_rx_reset(); wb_rx_byte(0xD3,NULL); b[5]=8; assert(decode(b,n,&f));
}
int main(void) {
    framing();
    uint8_t seq=wb_seq_peek();
    for(unsigned i=0;i<256;++i) { seq=(uint8_t)(seq+1u); assert(wb_seq_next()==seq); }
    wb_init(); drain(); count=0;
    stop_and_wait();
    uint8_t key[8]={1}, zero[8]={0}, raw[32]; memset(raw,0xA5,32);
    uint8_t old_nkro[16] = {0};
    assert(!wb_tx_hid(WB_HID_NKRO, old_nkro, sizeof(old_nkro)));
    report_nkro_t nkro = {.mods=2};
    nkro.bits[200u / 8u] = 1u << (200u % 8u);
    uint32_t hid_drops = wb_hid_dropped;
    assert(driver && driver->send_nkro);
    driver->send_nkro(&nkro); drain();
    assert(wb_hid_dropped==hid_drops && count==1 && sent[0].len==34);
    assert(sent[0].payload[0]==2 && sent[0].payload[2]==31 && sent[0].payload[3]==2);
    assert(sent[0].payload[4u + 200u / 8u]==1);
    count=0;
    accept=false;
    assert(wb_tx_hid(WB_HID_KEYBOARD,key,8)==8); assert(wb_tx_hid(WB_HID_KEYBOARD,zero,8)==8);
    assert(wb_tx_raw(raw,32)==32); wb_cmd(WB_CMD_GET_STATUS,NULL,0);
    wb_task(); assert(count==0); accept=true; drain();
    assert(count==4 && sent[0].len==11 && sent[1].len==11);
    assert(!memcmp(sent[0].payload,(uint8_t[]){1,0,8,1,0,0,0,0,0,0,0},11));
    assert(!memcmp(sent[1].payload,(uint8_t[]){1,0,8,0,0,0,0,0,0,0,0},11));
    assert(sent[2].type==WB_TYPE_RAW && sent[2].len==32 && !memcmp(sent[2].payload,raw,32));
    assert(sent[3].type==WB_TYPE_COMMAND && sent[3].payload[0]==0x38 && sent[3].payload[1]==0);
    count=0; wb_tx_hid(WB_HID_KEYBOARD,key,8); wb_tx_raw(raw,32); wb_profile_request(2); drain();
    assert(count==6 && sent[5].payload[0]==0x32 && sent[5].payload[2]==1);
    for(unsigned i=0;i<5;++i)assert(sent[i].type==WB_TYPE_HID && sent[i].payload[3]==0);
    count=0; wb_tx_hid(WB_HID_KEYBOARD,key,8); accept=false; wb_task();
    unsigned cancels = cancelled;
    wb_mode_request(WB_MODE_BLE); assert(cancelled==cancels+1); accept=true; drain();
    assert(count==6 && sent[0].payload[3]==0 && sent[5].payload[0]==0x31);
    count=0; assert(wb_tx_raw(raw,32)==32); accept=false; wb_task();
    cancels=cancelled;
    wb_profile_request(2); assert(cancelled==cancels+1); accept=true; drain();
    assert(count==6 && sent[5].payload[0]==0x32);
    for(unsigned i=0;i<5;++i)assert(sent[i].type==WB_TYPE_HID && sent[i].payload[3]==0);
    count=0; wb_profile_request(3); wb_profile_request(4); drain();
    assert(count==6 && sent[5].payload[0]==0x32 && sent[5].len==3 && sent[5].payload[1]==1 && sent[5].payload[2]==2);
    wb_profile_request(1); wb_profile_prev(); assert(wb_profile()==3); drain();
    count=0; wb_tx_hid(WB_HID_KEYBOARD,key,8); wb_tx_raw(raw,32);
    wb_cmd(WB_CMD_SET_CHANNEL,(uint8_t[]){2},1);
    wb_cmd(WB_CMD_PAIR,NULL,0);
    wb_mode_request(WB_MODE_2G4_PAIR); drain();
    assert(count==6); /* 旧RAW丢弃；STATUS确认前不得发送PAIR */
    const uint8_t sizes[]={8,31,4,2,1};
    for (unsigned i=0;i<5;++i) {
        assert(sent[i].type==WB_TYPE_HID && sent[i].len==sizes[i]+3);
        assert(sent[i].payload[0]==i+1 && sent[i].payload[1]==0 && sent[i].payload[2]==sizes[i]);
        for(unsigned j=3;j<sent[i].len;++j)assert(sent[i].payload[j]==0);
    }
    assert(sent[5].payload[0]==0x31 && sent[5].payload[2]==1);
    wb_frame_t status={.type=WB_TYPE_STATUS,.len=8,.payload={1,2,3,5,77,6,7,8}};
    count=0; status.payload[0]=0; wb_on_frame(&status); drain(); assert(count==0);
    status.payload[0]=1; wb_on_frame(&status); drain();
    assert(count==1 && sent[0].payload[0]==0x34 && sent[0].len==2);
    assert(wb_linked() && wb_profile()==3 && wb_led()==5 && wb_batt_pct()==77);
    status.payload[2]=2; wb_on_frame(&status); assert(!wb_linked());
    wb_frame_t led={.type=WB_TYPE_LED,.len=1,.payload={3}};
    wb_on_frame(&led); assert(wb_led()==3);
    led.len=4; led.payload[0]=7; wb_on_frame(&led); assert(wb_led()==3);
    count=0; wb_frame_t r={.type=WB_TYPE_RAW,.len=32}; memcpy(r.payload,raw,32);
    uint32_t transition_drops=wb_raw_dropped;
    now=24; wb_on_frame(&r); drain();
    assert(received==0 && count==0 && wb_raw_dropped==transition_drops+1);
    now=25; wb_on_frame(&r); drain();
    assert(received==1 && count==1 && sent[0].type==WB_TYPE_RAW);
    uint32_t drops=wb_raw_dropped; r.len=31; wb_on_frame(&r); assert(wb_raw_dropped==drops+1);
    count=0; accept=false; for(unsigned i=0;i<WB_TX_QUEUE_SIZE;++i)assert(wb_tx_raw(raw,32)==32);
    assert(!wb_tx_raw(raw,32) && wb_raw_dropped==drops+2 && wb_tx_overflow);
    accept=true; drain(); assert(count==WB_TX_QUEUE_SIZE);
    count=0; sample=true; now=1001; wb_task(); drain();
    bool battery=false;
    for(unsigned i=0;i<count;++i) {
        if(sent[i].type==WB_TYPE_COMMAND && sent[i].payload[0]==0x3A) {
            assert(sent[i].len==4 && !memcmp(sent[i].payload,(uint8_t[]){0x3A,2,72,1},4)); battery=true;
        }
    }
    assert(battery); sample=false;
    count=0; now=300026; wb_task(); drain(); bool offline=false;
    for(unsigned i=0;i<count;++i)if(sent[i].payload[0]==0x39 && sent[i].payload[2]==1)offline=true;
    assert(offline); count=0;
    uint32_t offline_drops=wb_raw_dropped; r.len=32; wb_on_frame(&r); drain();
    assert(received==1 && count==0 && wb_raw_dropped==offline_drops+1);
    assert(wb_tx_hid(WB_HID_KEYBOARD,key,8)==8); drain();
    assert(sent[0].payload[0]==0x39 && sent[0].payload[2]==0 && sent[1].type==WB_TYPE_HID);
    count=0; wb_profile_unpair(); drain();
    assert(count==1 && sent[0].type==0x22 && sent[0].len==2 && !memcmp(sent[0].payload,(uint8_t[]){0x35,0},2));
    wb_mode_request(WB_MODE_USB); drain();
    assert(sent[count-1].payload[0]==0x31 && sent[count-1].len==3 && sent[count-1].payload[1]==1 && sent[count-1].payload[2]==2);
    count=0; uint32_t usb_drops=wb_raw_dropped;
    now+=25u; r.len=32; wb_on_frame(&r); drain();
    assert(received==1 && count==0 && wb_raw_dropped==usb_drops+1);
    assert(!wb_tx_raw(raw,32));
    wb_mode_request(WB_MODE_BLE); drain(); count=0;
    wb_on_frame(&r); assert(received==1);
    now+=25u; wb_on_frame(&r); drain();
    assert(received==2 && count==1 && sent[0].type==WB_TYPE_RAW);
    count=0; accept=false;
    for(unsigned i=0;i<WB_TX_QUEUE_SIZE;++i)assert(wb_cmd_enqueue(WB_CMD_GET_STATUS,NULL,0));
    uint8_t old_mode=wb_mode(), old_profile=wb_profile();
    uint32_t old_overflow=wb_tx_overflow; cancels=cancelled;
    wb_mode_request(WB_MODE_USB);
    assert(wb_mode()==old_mode && cancelled==cancels && wb_tx_overflow==old_overflow+1);
    wb_profile_request(2);
    assert(wb_profile()==old_profile && cancelled==cancels && wb_tx_overflow==old_overflow+2);
    accept=true; drain(); assert(count==WB_TX_QUEUE_SIZE);
    for(unsigned i=0;i<count;++i)assert(sent[i].payload[0]==WB_CMD_GET_STATUS);
    count=0; now+=300001u; wb_task(); drain(); count=0;
    assert(!wb_tx_raw(NULL,32)); wb_mode_request(WB_MODE_USB); drain();
    assert(count==7 && sent[0].payload[0]==WB_CMD_OFFLINE && sent[0].payload[2]==0);
    for(unsigned i=1;i<=5;++i)assert(sent[i].type==WB_TYPE_HID && sent[i].payload[0]==i);
    assert(sent[6].payload[0]==WB_CMD_SET_MODE && sent[6].payload[2]==WB_WIRE_MODE_USB);
    wb_mode_request(WB_MODE_BLE); drain(); count=0;
    wb_frame_t alive={.type=WB_TYPE_STATUS,.len=8,.payload={0,0,3,0,50,0,0,0}};
    /* 永久拒绝：保留队首、连续拒绝标记、STATUS解除后同序号重试。 */
    assert(wb_tx_hid(WB_HID_KEYBOARD,key,8)==8 && wb_tx_raw(raw,32)==32);
    wb_task(); assert(count==1);
    for (unsigned i=1;i<=3;++i) {
        acknowledge(&sent[count-1],2);
        assert(wb_tx_error==2);
        if (i==3) { assert(wb_tx_blocked); }
        wb_on_frame(&alive);
        assert(!wb_tx_error);
        if (i<3) { assert(!wb_tx_blocked); }
        wb_task();
        assert(sent[count-1].type==WB_TYPE_HID && sent[count-1].seq==sent[0].seq);
    }
    /* 停发期间用GET_STATUS探测，探测帧不占队首也不参与ACK匹配。 */
    acknowledge(&sent[count-1],2);
    unsigned before_probe=count;
    now+=2000; wb_task();
    assert(count==before_probe+1 && sent[count-1].type==WB_TYPE_COMMAND &&
           sent[count-1].payload[0]==WB_CMD_GET_STATUS && sent[count-1].seq!=sent[0].seq);
    wb_on_frame(&alive); assert(!wb_tx_error);
    wb_task(); assert(sent[count-1].type==WB_TYPE_HID && sent[count-1].seq==sent[0].seq);
    acknowledge(&sent[count-1],0);
    assert(!wb_tx_blocked);
    wb_task(); assert(sent[count-1].type==WB_TYPE_RAW);
    unsigned restart0=restarted;
    now+=1000; wb_task(); assert(restarted==restart0+1);
    acknowledge(&sent[count-1],0); drain();
    /* 模式切换：确认前不改状态，被拒时回退。 */
    count=0; wb_mode_request(WB_MODE_USB);
    assert(wb_mode()==WB_MODE_BLE && wb_mode_switching());
    bool saw=false;
    for (unsigned i=0;i<24 && !saw;++i) {
        wb_task();
        if (!count) { continue; }
        if (sent[count-1].type==WB_TYPE_COMMAND && sent[count-1].payload[0]==WB_CMD_SET_MODE) { saw=true; break; }
        acknowledge(&sent[count-1],0);
    }
    assert(saw && wb_mode()==WB_MODE_BLE);
    acknowledge(&sent[count-1],2);
    assert(wb_mode()==WB_MODE_BLE && !wb_mode_switching() && wb_tx_error==2);
    wb_on_frame(&alive); assert(!wb_tx_error);
    wb_task(); assert(sent[count-1].payload[0]==WB_CMD_SET_MODE);
    acknowledge(&sent[count-1],0);
    assert(wb_mode()==WB_MODE_USB && !wb_mode_switching());
    wb_mode_request(WB_MODE_BLE); drain();
    assert(wb_mode()==WB_MODE_BLE);
    /* 失联：超时置断开并重开本地串口，收到帧后恢复。 */
    uint32_t restores=wb_tx_recoveries;
    now+=1001; wb_task();
    assert(wb_comm_lost && !wb_linked() && wb_tx_recoveries==restores+1);
    wb_on_frame(&alive); wb_task();
    assert(!wb_comm_lost && wb_linked());
    /* 长帧双槽：两个长命令可同时排队，按序发出且载荷不串。 */
    settle(); count=0;
    uint8_t long_param[62]; memset(long_param,0x5A,sizeof(long_param));
    assert(wb_cmd_enqueue(WB_CMD_BLE_NAME,long_param,sizeof(long_param)));
    long_param[0]=0xA5;
    assert(wb_cmd_enqueue(WB_CMD_BLE_NAME,long_param,sizeof(long_param)));
#if WB_TX_QUEUE_SIZE <= 8u
    assert(!wb_cmd_enqueue(WB_CMD_BLE_NAME,long_param,sizeof(long_param)));
#endif
    for (unsigned i=0;i<2;++i) {
        for (unsigned k=0;k<3 && count==i;++k) { wb_task(); }
        assert(count==i+1);
        assert(sent[count-1].len==64 && sent[count-1].payload[2]==(i?0xA5:0x5A));
        acknowledge(&sent[count-1],0);
    }
    drain();
    count=0;
    for(unsigned i=0;i<WB_TX_QUEUE_SIZE;++i) assert(wb_tx_raw(raw,32)==32);
    report_keyboard_t pressed={.mods=1}, released={0};
    driver->send_keyboard(&pressed); driver->send_keyboard(&released);
    report_mouse_t mouse={.buttons=1,.x=100,.y=-80,.v=30};
    for(unsigned i=0;i<10;++i) driver->send_mouse(&mouse);
    mouse.buttons=0; mouse.x=0; mouse.y=0; mouse.v=0; driver->send_mouse(&mouse);
    for(unsigned i=0;i<100;++i) { unsigned before=count; wb_task(); if(count>before) acknowledge(&sent[count-1],0); }
    int sum_x=0,sum_y=0,sum_v=0; bool key_release=false,mouse_release=false;
    for(unsigned i=WB_TX_QUEUE_SIZE;i<count;++i) {
        if(sent[i].type!=WB_TYPE_HID) continue;
        if(sent[i].payload[0]==1 && sent[i].payload[3]==0) key_release=true;
        if(sent[i].payload[0]==3) {
            sum_x+=(int8_t)sent[i].payload[4]; sum_y+=(int8_t)sent[i].payload[5]; sum_v+=(int8_t)sent[i].payload[6];
            mouse_release=sent[i].payload[3]==0;
        }
    }
    assert(key_release && mouse_release && sum_x==1000 && sum_y==-800 && sum_v==300);
    drain(); count=0;
    for(unsigned i=0;i<WB_TX_QUEUE_SIZE;++i) assert(wb_tx_raw(raw,32)==32);
    unsigned host_depth=WB_TX_QUEUE_SIZE<=8u?1u:8u;
    uint32_t rejected=wb_host_raw_rejected;
    for(unsigned i=0;i<host_depth+1u;++i) { raw[0]=(uint8_t)i; driver->send_raw_hid(raw,32); }
    assert(wb_host_raw_rejected==rejected+1u);
    for(unsigned i=0;i<100;++i) { unsigned before=count; wb_task(); if(count>before) acknowledge(&sent[count-1],0); }
    assert(count==WB_TX_QUEUE_SIZE+host_depth);
    for(unsigned i=0;i<host_depth;++i) assert(sent[WB_TX_QUEUE_SIZE+i].payload[0]==i);
    drain(); count=0;
    for(unsigned i=0;i<WB_TX_QUEUE_SIZE;++i) assert(wb_tx_raw(raw,32)==32);
    driver->send_raw_hid(raw,32); driver->send_keyboard(&pressed);
    wb_mode_request(WB_MODE_USB); drain();
    assert(count==6 && sent[count-1].payload[0]==WB_CMD_SET_MODE);
    /* USB ID/名称/厂商名/自动同步：命令白名单、载荷编码与非法参数拒绝。 */
    settle(); count=0;
    assert(wb_set_usb_name("SK32 Wireless", 13));
    assert(wb_set_usb_ids(0x3A27u, 0xFFC1u));
    assert(wb_set_usb_manufacturer("3Thihk", 6));
    assert(wb_set_usb_auto_sync(true));
    assert(wb_set_usb_auto_sync(false));
    drain();
    assert(count==5);
    for (unsigned i=0;i<5;++i) assert(sent[i].type==WB_TYPE_COMMAND);
    assert(sent[0].len==15 && !memcmp(sent[0].payload,(uint8_t[]){WB_CMD_SET_USB_NAME,13,'S','K','3','2',' ','W','i','r','e','l','e','s','s'},15));
    assert(sent[1].len==6 && !memcmp(sent[1].payload,(uint8_t[]){WB_CMD_SET_USB_IDS,4,0x27,0x3A,0xC1,0xFF},6));
    assert(sent[2].len==8 && !memcmp(sent[2].payload,(uint8_t[]){WB_CMD_SET_USB_MANUFACTURER,6,'3','T','h','i','h','k'},8));
    assert(sent[3].len==3 && !memcmp(sent[3].payload,(uint8_t[]){WB_CMD_SET_USB_AUTO_SYNC,1,1},3));
    assert(sent[4].len==3 && !memcmp(sent[4].payload,(uint8_t[]){WB_CMD_SET_USB_AUTO_SYNC,1,0},3));
    unsigned before_usb=count;
    uint32_t usb_id_drops=wb_command_dropped;
    assert(!wb_set_usb_name(NULL,1));
    assert(!wb_set_usb_name("   ",3));
    assert(!wb_set_usb_name("1234567890123456789012",22));
    assert(!wb_set_usb_name("a\n",2));
    assert(!wb_set_usb_manufacturer(NULL,1));
    assert(!wb_set_usb_manufacturer(" ",1));
    assert(!wb_set_usb_manufacturer("1234567890123456789012",22));
    assert(!wb_set_usb_ids(0,1));
    assert(!wb_set_usb_ids(1,0));
    assert(!wb_cmd_enqueue(0x3F,raw,1));
    assert(wb_command_dropped==usb_id_drops+10 && count==before_usb);
    puts("PASS: CRC32/resync, ACK stop-and-wait/BUSY, permanent-error probe recovery + blocked, deferred mode switch, link-loss detect, dual long-frame slots, HID/mouse/RAW backlog, STATUS/LED/OFFLINE, USB identity/auto-sync");
    return 0;
}
