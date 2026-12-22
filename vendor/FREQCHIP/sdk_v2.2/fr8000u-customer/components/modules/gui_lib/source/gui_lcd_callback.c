/*********************************************************************************************************
*               Copyright(c) 2018, Realtek Semiconductor Corporation. All rights reserved.
**********************************************************************************************************
* @file
* @brief
* @details
* @author
* @date
* @version
*********************************************************************************************************
*/
#include "trace.h"
#include "os_timer.h"
#include "os_mem.h"
#include "board.h"
#include "wristband_gui.h"
#include "gui_lcd_callback.h"

#include "driver_display.h"
#include "driver_dma.h"

rtl_gui_lcd_power_on_cb                 user_lcd_power_on_cb = NULL;
rtl_gui_lcd_power_off_cb                user_lcd_power_off_cb = NULL;
rtl_gui_lcd_set_window_cb               user_lcd_set_window_cb = NULL;
rtl_gui_lcd_init_cb                     user_lcd_init_cb = NULL;
rtl_gui_lcd_te_enable_cb                user_lcd_te_enable_cb = NULL;
rtl_gui_lcd_te_disable_cb               user_lcd_te_disable_cb = NULL;
rtl_gui_lcd_clear_cb                    user_lcd_clear_cb = NULL;
rtl_gui_dma_single_block_init_cb        user_dma_single_block_init_cb = NULL;
rtl_gui_dma_single_block_start_cb       user_dma_single_block_start_cb = NULL;
rtl_gui_wait_dma_transfer_cb            user_wait_dma_transfer_cb = NULL;
rtl_gui_wait_lcd_transfer_cb            user_wait_lcd_transfer_cb = NULL;
rtl_gui_dma_set_multi_block_for_x_cb    user_dma_set_multi_block_for_x_cb = NULL;
rtl_gui_dma_set_multi_block_for_y_cb    user_dma_set_multi_block_for_y_cb = NULL;
rtl_gui_get_font_dot_cb                 user_lcd_get_font_dot_cb = NULL;
rtl_gui_show_char_cb                    user_show_char_cb = NULL;
rtl_gui_lcd_frame_rate_cb               user_lcd_frame_rate_cb = NULL;

#if 0
#undef APP_PRINT_INFO0
#undef APP_PRINT_INFO1
#undef APP_PRINT_INFO2
#undef APP_PRINT_INFO3
#undef APP_PRINT_INFO4
#define APP_PRINT_INFO0(fmt)
#define APP_PRINT_INFO1(fmt, arg0)
#define APP_PRINT_INFO2(fmt, arg0, arg1)
#define APP_PRINT_INFO3(fmt, arg0, arg1, arg2)
#define APP_PRINT_INFO4(fmt, arg0, arg1, arg2, arg3)
#endif

extern DMA_HandleTypeDef PSRAM_DMA_Handle;

void rtl_gui_dma_single_block_init(uint32_t dir_type)
{
    APP_PRINT_INFO1("rtl_gui_dma_single_block_init dir_type=%d.", dir_type);
    if (user_dma_single_block_init_cb != NULL)
    {
        user_dma_single_block_init_cb(dir_type);
    }
}


void rtl_gui_dma_single_block_start(uint32_t destination_addr, uint32_t source_addr, uint32_t len)
{
    APP_PRINT_INFO3("rtl_gui_dma_single_block_start dst=%08x, src=%08x, len=%d.", destination_addr, source_addr, len);
    if((destination_addr & 0xFF000000) == 0x22000000) {
//        memcpy((void *)destination_addr, (void *)source_addr, len);
        dma_start(&PSRAM_DMA_Handle, (uint32_t)source_addr, (uint32_t)destination_addr, len/sizeof(uint32_t), DMA_BURST_LEN_4, DMA_BURST_LEN_4);
    }
    else {
        display_update(len / 2, (uint16_t *)source_addr, NULL);
    }
    if (user_dma_single_block_start_cb != NULL)
    {
        user_dma_single_block_start_cb(destination_addr, source_addr, len);
    }
}


void rtl_gui_dma_set_multi_block_for_x(uint32_t picture0_addr, uint32_t picture1_addr,
                                       uint32_t offset,
                                       uint32_t yStart, uint32_t yEnd)//offset mean left menu not display in current menu
{
    APP_PRINT_INFO3("rtl_gui_dma_set_multi_block_for_x p0=%08x, p1=%08x, offset=%d.", picture0_addr, picture1_addr, offset);
//    if(offset & 0x01) {
//        return;
//    }
    offset &= (~0x01);
    if(offset != LCD_WIDTH) {
        uint16_t count = LCD_WIDTH-offset;
        display_set_window(0, LCD_WIDTH-1-offset, 0, LCD_HIGHT-1);
        display_gather_update(count*LCD_HIGHT, ((uint16_t *)picture0_addr)+offset, LCD_WIDTH, count, NULL);
        display_wait_transfer_done();
    }
    if(offset != 0) {
        uint16_t count = offset;
        display_set_window(LCD_WIDTH-offset, LCD_WIDTH-1, 0, LCD_HIGHT-1);
        display_gather_update(count*LCD_HIGHT, ((uint16_t *)picture1_addr), LCD_WIDTH, count, NULL);
        display_wait_transfer_done();
    }
    if (user_dma_set_multi_block_for_x_cb != NULL)
    {
        user_dma_set_multi_block_for_x_cb(picture0_addr, picture1_addr, offset, yStart, yEnd);
    }
}

void rtl_gui_dma_set_multi_block_for_y(uint32_t picture0_addr, uint32_t picture1_addr,
                                       uint32_t offset,
                                       uint32_t yStart, uint32_t yEnd)//offset mean up menu not display in current menu
{
    APP_PRINT_INFO3("rtl_gui_dma_set_multi_block_for_y p0=%08x, p1=%08x, offset=%d.", picture0_addr, picture1_addr, offset);
//    if(offset & 0x01) {
//        return;
//    }
    if(offset != LCD_HIGHT) {
        uint16_t line_count = LCD_HIGHT-offset;
        display_set_window(0, LCD_WIDTH-1, 0, line_count-1);
        display_update(LCD_WIDTH*line_count, ((uint16_t *)picture0_addr)+offset*LCD_WIDTH, NULL);
        display_wait_transfer_done();
    }
    if(offset != 0) {
        uint16_t line_count = offset;
        display_set_window(0, LCD_WIDTH-1, LCD_HIGHT-line_count, LCD_HIGHT-1);
        display_update(line_count*LCD_WIDTH, ((uint16_t *)picture1_addr), NULL);
        display_wait_transfer_done();
    }
    if (user_dma_set_multi_block_for_y_cb != NULL)
    {
        user_dma_set_multi_block_for_y_cb(picture0_addr, picture1_addr, offset, yStart, yEnd);
    }
}

void rtl_gui_wait_dma_transfer(void)
{
    APP_PRINT_INFO0("rtl_gui_wait_dma_transfer.");
    display_wait_transfer_done();
    if (user_wait_dma_transfer_cb != NULL)
    {
        user_wait_dma_transfer_cb();
    }
}

void rtl_gui_wait_psram_dma_transfer(void)
{
    APP_PRINT_INFO0("rtl_gui_wait_psram_dma_transfer.");
    /* wait for DMA transfer done */
    while(!dma_get_tfr_Status(PSRAM_DMA_Handle.Channel));
    dma_clear_tfr_Status(PSRAM_DMA_Handle.Channel);
}

void rtl_gui_wait_lcd_control_transfer(uint32_t count)
{
    APP_PRINT_INFO1("rtl_gui_wait_lcd_control_transfer count=%d.", count);
    display_wait_transfer_done();
    if (user_wait_lcd_transfer_cb != NULL)
    {
        user_wait_lcd_transfer_cb(count);
    }
}


void rtl_gui_lcd_sectionconfig(uint16_t xStart, uint16_t yStart, uint16_t xEnd, uint16_t yEnd)
{
    APP_PRINT_INFO4("rtl_gui_lcd_sectionconfig xStart=%d, yStart=%d, xEnd=%d, yEnd=%d.", xStart, yStart, xEnd, yEnd);
    display_set_window(xStart, xEnd, yStart, yEnd);
    if (user_lcd_set_window_cb != NULL)
    {
        user_lcd_set_window_cb(xStart, yStart, xEnd, yEnd);
    }
}


void rtl_gui_lcd_clear(uint16_t xStart, uint16_t yStart, uint16_t xEnd, uint16_t yEnd,
                       uint16_t color)
{
    APP_PRINT_INFO4("rtl_gui_lcd_clear xStart=%d, yStart=%d, xEnd=%d, yEnd=%d.", xStart, yStart, xEnd, yEnd);
    if (user_lcd_clear_cb != NULL)
    {
        user_lcd_clear_cb(xStart, yStart, xEnd, yEnd, color);
    }
}



void rtl_gui_lcd_power_on(void)
{
    if (user_lcd_power_on_cb != NULL)
    {
        user_lcd_power_on_cb();
    }
}

void rtl_gui_lcd_power_off(void)
{
    if (user_lcd_power_off_cb != NULL)
    {
        user_lcd_power_off_cb();
    }
}

void rtl_gui_lcd_te_enable(void)
{
    if (user_lcd_te_enable_cb != NULL)
    {
        user_lcd_te_enable_cb();
    }
}

void rtl_gui_lcd_te_disable(void)
{
    if (user_lcd_te_disable_cb != NULL)
    {
        user_lcd_te_disable_cb();
    }
}

bool rtl_gui_get_font_dot(uint16_t unicode, uint32_t *addr, uint8_t *dot_width, uint8_t *font_width)
{
    if (user_lcd_get_font_dot_cb != NULL)
    {
        return user_lcd_get_font_dot_cb(unicode, addr, dot_width, font_width);
    }
    return false;
}

void rtl_show_char(uint16_t font_width, uint16_t font_height,
                   const unsigned char BMP[], int16_t xs,
                   int16_t ys, \
                   uint32_t colour, int16_t Zs, int16_t Ze, uint8_t *buf)
{
    if (user_show_char_cb != NULL)
    {
        user_show_char_cb(font_width, font_height, BMP, xs, ys, colour, Zs, Ze, buf);
    }
}

void rtl_frame_rate(uint8_t RTNA, uint8_t FPA, uint8_t BPA)
{
    if (user_lcd_frame_rate_cb != NULL)
    {
        user_lcd_frame_rate_cb(RTNA, FPA, BPA);
    }
}

void wristband_display_power_on(void)
{
}

void wristband_display_power_off(void)
{
}

void wristband_display_enable(void)
{
}
