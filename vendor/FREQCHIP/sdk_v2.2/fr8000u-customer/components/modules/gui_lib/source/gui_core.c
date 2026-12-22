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
#include "string.h"
#include "os_timer.h"
#include "os_mem.h"
#include <string.h>
#include "wristband_gui.h"
#include "gui_core.h"
#include "app_section.h"
#include "rtl876x.h"
#include "flash_adv_cfg.h"
#include "app_msg.h"
#include "gui_bmp.h"
#include "gui_graph.h"
#include "gui_string.h"
#include "gui_string_num.h"
#include "gui_qrcode.h"
#include "gui_line.h"
#include "gui_rotation.h"
#include "gui_psram.h"
#include "gui_lcd_callback.h"
#include "gui_roll.h"
#include "gui_utils.h"

#if (LCD_SECTION_HEIGHT * PIXEL_BYTES * 3 < 20)
#error "GUI CORE BUFFER LITTER THAN LINK LIST BUFFER!"
#endif

#if (LCD_SECTION_HEIGHT/LCD_HIGHT != 0)
#error "GUI LCD_SECTION_HEIGHT ERROR, WE MUST DIVIDE BY LCD_HIGHT!"
#endif


#define GUI_GLOBAL_WIDGET_MAX       29
#define GUI_GLOBAL_BMP_MAX       50


GUI_ConfigDef rtl_gui_config = {false, false};
uint8_t __attribute__((aligned(4))) rtl_gui_core_buff[LCD_WIDTH * LCD_SECTION_HEIGHT * PIXEL_BYTES *
                                                                3];
uint8_t *disp_write_buff1 = rtl_gui_core_buff;
uint8_t *disp_write_buff2 = NULL;
uint8_t *disp_read_buff = NULL;
uint8_t *dma_link_list_buff = rtl_gui_core_buff;

bool lcd_screen_updating_flag = false;
GUI_FRAMEBUFFER_MODE FrameBufferMode = FRAMEBUFFER_MODE_NONE_PSRAM;

static UI_WidgetTypeDef  g_cur_widget[GUI_GLOBAL_WIDGET_MAX];
static UI_WidgetTypeDef  g_sub_widget[GUI_GLOBAL_WIDGET_MAX];
static UI_WidgetTypeDef  g_par_widget[GUI_GLOBAL_WIDGET_MAX];

static UI_BMPTypeDef  g_cur_bmp[GUI_GLOBAL_BMP_MAX];
static UI_BMPTypeDef  g_sub_bmp[GUI_GLOBAL_BMP_MAX];
static UI_BMPTypeDef  g_par_bmp[GUI_GLOBAL_BMP_MAX];

UI_MenuTypeDef g_cur_menu =
{
    /* change Here for UI */
    .name = (const char *)"g_cur_menu",
    .MenuParent = NULL,
    .MenuSub = NULL,
    .button_func = NULL,
    .touch_func = NULL,
    .pWidgetList = g_cur_widget,
    .pBMPList = g_cur_bmp,
    .current_max_widget = 0,
};
UI_MenuTypeDef g_sub_menu =
{
    /* change Here for UI */
    .name = (const char *)"g_sub_menu",
    .MenuParent = NULL,
    .MenuSub = NULL,
    .button_func = NULL,
    .touch_func = NULL,
    .pWidgetList = g_sub_widget,
    .pBMPList = g_sub_bmp,
    .current_max_widget = 0,
};
UI_MenuTypeDef g_par_menu =
{
    /* change Here for UI */
    .name = (const char *)"g_par_menu",
    .MenuParent = NULL,
    .MenuSub = NULL,
    .button_func = NULL,
    .touch_func = NULL,
    .pWidgetList = g_par_widget,
    .pBMPList = g_par_bmp,
    .current_max_widget = 0,
};



void gui_init(void)
{
    disp_write_buff1 = rtl_gui_core_buff;
    disp_write_buff2 = disp_write_buff1 + LCD_WIDTH * LCD_SECTION_HEIGHT * PIXEL_BYTES;
    disp_read_buff = disp_write_buff1 + LCD_WIDTH * LCD_SECTION_HEIGHT * PIXEL_BYTES * 2;
#if FEATURE_PSRAM
    psram_frame_buffer_init();
#endif
}

void gui_set_te_function(bool flag)
{
    rtl_gui_config.te_enable = flag;
}


DATA_RAM_FUNCTION
void rtl_gui_refresh_by_dma_internal(uint8_t *readbuf, uint32_t count_for_section)
{
    uint32_t length = LCD_WIDTH * LCD_SECTION_HEIGHT * PIXEL_BYTES;
    uint16_t y_start = count_for_section * LCD_SECTION_HEIGHT;

    if (count_for_section % MAX_SECTION_COUNT == 0)
    {
        if (count_for_section)
        {
//            rtl_gui_wait_lcd_control_transfer(LCD_WIDTH * LCD_SECTION_HEIGHT * MAX_SECTION_COUNT * PIXEL_BYTES);
			rtl_gui_wait_psram_dma_transfer();
        }

//        uint16_t y_start = count_for_section * LCD_SECTION_HEIGHT;
        uint16_t y_end = count_for_section * LCD_SECTION_HEIGHT;

        if ((TOTAL_SECTION_COUNT - count_for_section) > MAX_SECTION_COUNT)
        {
            y_end += MAX_SECTION_COUNT * LCD_SECTION_HEIGHT - 1;
        }
        else
        {
            y_end += LCD_HIGHT - count_for_section * LCD_SECTION_HEIGHT - 1;

            if ((y_end - y_start + 1) < LCD_SECTION_HEIGHT)
            {
                length = (y_end - y_start + 1) * LCD_WIDTH * PIXEL_BYTES;
            }
        }
        rtl_gui_lcd_sectionconfig(0, y_start, LCD_WIDTH - 1, y_end);
        rtl_gui_dma_single_block_start((uint32_t)0x22000000+LCD_WIDTH*PIXEL_BYTES*y_start, (uint32_t)readbuf, length);
//        memcpy((uint8_t *)0x22000000+LCD_WIDTH*PIXEL_BYTES*y_start, readbuf, length);

        if (count_for_section == TOTAL_SECTION_COUNT - 1)
        {
            rtl_gui_wait_lcd_control_transfer((y_end - y_start + 1) * LCD_WIDTH * PIXEL_BYTES);
        }
    }
    else if (count_for_section == TOTAL_SECTION_COUNT - 1)
    {
//        rtl_gui_wait_dma_transfer();
		rtl_gui_wait_psram_dma_transfer();

        if ((LCD_HIGHT - count_for_section * LCD_SECTION_HEIGHT) % LCD_SECTION_HEIGHT)
        {
            length = ((LCD_HIGHT - count_for_section * LCD_SECTION_HEIGHT) % LCD_SECTION_HEIGHT) *
                     LCD_WIDTH * PIXEL_BYTES;
        }
        rtl_gui_dma_single_block_start((uint32_t)0x22000000+LCD_WIDTH*PIXEL_BYTES*y_start, (uint32_t)readbuf, length);
//        memcpy((uint8_t *)0x22000000+LCD_WIDTH*PIXEL_BYTES*y_start, readbuf, length);

        uint32_t count = (LCD_HIGHT - (count_for_section / MAX_SECTION_COUNT) * MAX_SECTION_COUNT *
                          LCD_SECTION_HEIGHT) * LCD_WIDTH * PIXEL_BYTES;
        rtl_gui_wait_lcd_control_transfer(count);
    }
    else  
    {
//        rtl_gui_wait_dma_transfer();
		rtl_gui_wait_psram_dma_transfer();
        rtl_gui_dma_single_block_start((uint32_t)0x22000000+LCD_WIDTH*PIXEL_BYTES*y_start, (uint32_t)readbuf, length);
//        memcpy((uint8_t *)0x22000000+LCD_WIDTH*PIXEL_BYTES*y_start, readbuf, length);
    }

}


DATA_RAM_FUNCTION
static void rtl_gui_lcd_real_update_x(UI_MenuTypeDef *p_show_menu)
{
    /* cache buffer for dma source address */
    uint8_t *pWriteBuf = NULL;
    p_show_menu->MenuSub->detal_x = p_show_menu->detal_x + LCD_WIDTH;
    p_show_menu->MenuParent->detal_x = p_show_menu->detal_x - LCD_WIDTH;

    UI_MenuTypeDef *local_cur_menu = p_show_menu;
    UI_WidgetTypeDef *local_cur_widget_list = p_show_menu->pWidgetList;
    UI_BMPTypeDef *local_cur_bmp_list = p_show_menu->pBMPList;

    UI_MenuTypeDef *local_sub_menu = p_show_menu->MenuSub;
    UI_WidgetTypeDef *local_sub_widget_list = p_show_menu->MenuSub->pWidgetList;
    UI_BMPTypeDef *local_sub_bmp_list = p_show_menu->MenuSub->pBMPList;

    UI_MenuTypeDef *local_par_menu = p_show_menu->MenuParent;
    UI_WidgetTypeDef *local_par_widget_list = p_show_menu->MenuParent->pWidgetList;
    UI_BMPTypeDef *local_par_bmp_list = p_show_menu->MenuParent->pBMPList;

    for (uint8_t i = 0; i < TOTAL_SECTION_COUNT; i++)
    {
        if (i % 2)
        {
            pWriteBuf = disp_write_buff2;
        }
        else
        {
            pWriteBuf = disp_write_buff1;
        }

        gui_memclr(pWriteBuf, 0x00, LCD_SECTION_HEIGHT * LCD_WIDTH * PIXEL_BYTES);

        for (uint8_t j = 0; j < local_cur_menu->current_max_widget; j++)
        {
            if (((local_cur_widget_list + j)->y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                (((local_cur_widget_list + j)->y + (local_cur_widget_list + j)->hight) <= i * LCD_SECTION_HEIGHT))
            {
                continue;
            }

            if ((local_cur_widget_list + j)->widget_id_type == ICON_WIDGET)
            {
                rtl_gui_show_bmp_sector(local_cur_widget_list + j, \
                                        local_cur_menu->detal_x, 0, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                        pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_BACKGROUND)
            {
                rtl_gui_show_background(local_cur_widget_list + j, \
                                        local_cur_menu->detal_x, 0, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                        pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_STRING)
            {
                rtl_gui_show_string(local_cur_widget_list + j, \
                                    local_cur_menu->detal_x, 0, \
                                    i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                    pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_CLOCK_POINTER)
            {
                rtl_gui_show_clock_pointer(local_cur_widget_list + j, \
                                           local_cur_menu->detal_x, 0, \
                                           i * LCD_SECTION_HEIGHT,
                                           (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_NUM)
            {
                rtl_gui_show_string_num(local_cur_widget_list + j, local_cur_menu->detal_x, 0,
                                        i * LCD_SECTION_HEIGHT,
                                        (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_RECT)
            {
                rtl_gui_show_rect(local_cur_widget_list + j, local_cur_menu->detal_x, 0, i * LCD_SECTION_HEIGHT,
                                  (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_QRCODE)
            {
                rtl_gui_show_qrcode(local_cur_widget_list + j, local_cur_menu->detal_x, 0, i * LCD_SECTION_HEIGHT,
                                    (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_LINE)
            {
                rtl_gui_show_line(local_cur_widget_list + j, local_cur_menu->detal_x, 0, i * LCD_SECTION_HEIGHT,
                                  (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_ROLL)
            {
                rtl_gui_show_bmp_sector(local_cur_widget_list + j, \
                                        local_cur_menu->detal_x, 0, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                        pWriteBuf);
                rtl_gui_show_string_roll(local_cur_widget_list + j, \
                                         local_cur_menu->detal_x, 0, \
                                         i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                         pWriteBuf);
            }
        }
        for (uint8_t j = 0; j < local_cur_menu->current_max_bmp; j++)
        {
            if (((local_cur_bmp_list + j)->y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                (((local_cur_bmp_list + j)->y + (local_cur_bmp_list + j)->hight) <= i * LCD_SECTION_HEIGHT))
            {
                continue;
            }
            rtl_gui_show_bmp_simple(local_cur_bmp_list + j, \
                                    local_cur_menu->detal_x, 0, \
                                    i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                    pWriteBuf);
        }

        if (local_sub_menu->detal_x < LCD_WIDTH)
        {
            for (uint8_t j = 0; j < local_sub_menu->current_max_widget; j++)
            {
                if (((local_sub_widget_list + j)->y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                    (((local_sub_widget_list + j)->y + (local_sub_widget_list + j)->hight) <= i * LCD_SECTION_HEIGHT))
                {
                    continue;
                }

                if ((local_sub_widget_list + j)->widget_id_type == ICON_WIDGET)
                {
                    rtl_gui_show_bmp_sector(local_sub_widget_list + j, \
                                            local_sub_menu->detal_x, 0, \
                                            i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                            pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_BACKGROUND)
                {
                    rtl_gui_show_background(local_sub_widget_list + j, \
                                            local_sub_menu->detal_x, 0, \
                                            i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                            pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_STRING)
                {
                    rtl_gui_show_string(local_sub_widget_list + j, \
                                        local_sub_menu->detal_x, 0, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_CLOCK_POINTER)
                {
                    rtl_gui_show_clock_pointer(local_sub_widget_list + j, local_sub_menu->detal_x, 0,
                                               i * LCD_SECTION_HEIGHT,
                                               (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_NUM)
                {
                    rtl_gui_show_string_num(local_sub_widget_list + j, local_sub_menu->detal_x, 0,
                                            i * LCD_SECTION_HEIGHT,
                                            (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_RECT)
                {
                    rtl_gui_show_rect(local_sub_widget_list + j, local_sub_menu->detal_x, 0, i * LCD_SECTION_HEIGHT,
                                      (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_QRCODE)
                {
                    rtl_gui_show_qrcode(local_sub_widget_list + j, local_sub_menu->detal_x, 0, i * LCD_SECTION_HEIGHT,
                                        (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_LINE)
                {
                    rtl_gui_show_line(local_sub_widget_list + j, local_sub_menu->detal_x, 0, i * LCD_SECTION_HEIGHT,
                                      (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_ROLL)
                {
                    rtl_gui_show_bmp_sector(local_sub_widget_list + j, \
                                            local_sub_menu->detal_x, 0, \
                                            i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                            pWriteBuf);
                    rtl_gui_show_string_roll(local_sub_widget_list + j, \
                                             local_sub_menu->detal_x, 0, \
                                             i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                             pWriteBuf);
                }
            }
            for (uint8_t j = 0; j < local_sub_menu->current_max_bmp; j++)
            {
                if (((local_sub_bmp_list + j)->y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                    (((local_sub_bmp_list + j)->y + (local_sub_bmp_list + j)->hight) <= i * LCD_SECTION_HEIGHT))
                {
                    continue;
                }
                rtl_gui_show_bmp_simple(local_sub_bmp_list + j, \
                                        local_sub_menu->detal_x, 0, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                        pWriteBuf);
            }
        }

        if (local_par_menu->detal_x > -LCD_WIDTH)
        {
            for (uint8_t j = 0; j < local_par_menu->current_max_widget; j++)
            {
                if (((local_par_widget_list + j)->y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                    (((local_par_widget_list + j)->y + (local_par_widget_list + j)->hight) <= i * LCD_SECTION_HEIGHT))
                {
                    continue;
                }
                if ((local_par_widget_list + j)->widget_id_type == ICON_WIDGET)
                {
                    rtl_gui_show_bmp_sector(local_par_widget_list + j, \
                                            local_par_menu->detal_x, 0, \
                                            i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                            pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_BACKGROUND)
                {
                    rtl_gui_show_background(local_par_widget_list + j, \
                                            local_par_menu->detal_x, 0, \
                                            i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                            pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_STRING)
                {
                    rtl_gui_show_string(local_par_widget_list + j, \
                                        local_par_menu->detal_x, 0, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_CLOCK_POINTER)
                {
                    rtl_gui_show_clock_pointer(local_par_widget_list + j, local_par_menu->detal_x, 0,
                                               i * LCD_SECTION_HEIGHT,
                                               (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_NUM)
                {
                    rtl_gui_show_string_num(local_par_widget_list + j, local_par_menu->detal_x, 0,
                                            i * LCD_SECTION_HEIGHT,
                                            (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_RECT)
                {
                    rtl_gui_show_rect(local_par_widget_list + j, local_par_menu->detal_x, 0, i * LCD_SECTION_HEIGHT,
                                      (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_QRCODE)
                {
                    rtl_gui_show_qrcode(local_par_widget_list + j, local_par_menu->detal_x, 0, i * LCD_SECTION_HEIGHT,
                                        (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_LINE)
                {
                    rtl_gui_show_line(local_par_widget_list + j, local_par_menu->detal_x, 0, i * LCD_SECTION_HEIGHT,
                                      (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_ROLL)
                {
                    rtl_gui_show_bmp_sector(local_par_widget_list + j, \
                                            local_par_menu->detal_x, 0, \
                                            i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                            pWriteBuf);
                    rtl_gui_show_string_roll(local_par_widget_list + j, \
                                             local_par_menu->detal_x, 0, \
                                             i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                             pWriteBuf);
                }
            }
            for (uint8_t j = 0; j < local_par_menu->current_max_bmp; j++)
            {
                if (((local_par_bmp_list + j)->y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                    (((local_par_bmp_list + j)->y + (local_par_bmp_list + j)->hight) <= i * LCD_SECTION_HEIGHT))
                {
                    continue;
                }
                rtl_gui_show_bmp_simple(local_par_bmp_list + j, \
                                        local_par_menu->detal_x, 0, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                        pWriteBuf);
            }
        }
        rtl_gui_refresh_by_dma_internal(pWriteBuf, i);
    }
}

DATA_RAM_FUNCTION
static void rtl_gui_lcd_real_update_y(UI_MenuTypeDef *p_show_menu)
{
    /* cache buffer for dma source address */
    uint8_t *pWriteBuf = NULL;
    p_show_menu->MenuSub->detal_y = p_show_menu->detal_y + LCD_HIGHT;
    p_show_menu->MenuParent->detal_y = p_show_menu->detal_y - LCD_HIGHT;

    UI_MenuTypeDef *local_cur_menu = p_show_menu;
    UI_WidgetTypeDef *local_cur_widget_list = p_show_menu->pWidgetList;
    UI_BMPTypeDef *local_cur_bmp_list = p_show_menu->pBMPList;

    UI_MenuTypeDef *local_sub_menu = p_show_menu->MenuSub;
    UI_WidgetTypeDef *local_sub_widget_list = p_show_menu->MenuSub->pWidgetList;
    UI_BMPTypeDef *local_sub_bmp_list = p_show_menu->MenuSub->pBMPList;

    UI_MenuTypeDef *local_par_menu = p_show_menu->MenuParent;
    UI_WidgetTypeDef *local_par_widget_list = p_show_menu->MenuParent->pWidgetList;
    UI_BMPTypeDef *local_par_bmp_list = p_show_menu->MenuParent->pBMPList;

    for (uint8_t i = 0; i < TOTAL_SECTION_COUNT; i++)
    {
        if (i % 2)
        {
            pWriteBuf = disp_write_buff2;
        }
        else
        {
            pWriteBuf = disp_write_buff1;
        }

        gui_memclr(pWriteBuf, 0x00, LCD_SECTION_HEIGHT * LCD_WIDTH * PIXEL_BYTES);

        for (uint8_t j = 0; j < local_cur_menu->current_max_widget; j++)
        {
            if (((local_cur_widget_list + j)->y + local_cur_menu->detal_y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                (((local_cur_widget_list + j)->y + local_cur_menu->detal_y + (local_cur_widget_list + j)->hight) <=
                 i *
                 LCD_SECTION_HEIGHT))
            {
                continue;
            }
            if ((local_cur_widget_list + j)->widget_id_type == ICON_WIDGET)
            {
                rtl_gui_show_bmp_sector(local_cur_widget_list + j, \
                                        0, local_cur_menu->detal_y, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                        pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_BACKGROUND)
            {
                rtl_gui_show_background(local_cur_widget_list + j, \
                                        0, local_cur_menu->detal_y, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                        pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_STRING)
            {
                rtl_gui_show_string(local_cur_widget_list + j, \
                                    0, local_cur_menu->detal_y, \
                                    i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_CLOCK_POINTER)
            {
                rtl_gui_show_clock_pointer(local_cur_widget_list + j, 0, local_cur_menu->detal_y,
                                           i * LCD_SECTION_HEIGHT,
                                           (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_NUM)
            {
                rtl_gui_show_string_num(local_cur_widget_list + j, 0, local_cur_menu->detal_y,
                                        i * LCD_SECTION_HEIGHT,
                                        (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_RECT)
            {
                rtl_gui_show_rect(local_cur_widget_list + j, 0, local_cur_menu->detal_y, i * LCD_SECTION_HEIGHT,
                                  (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_QRCODE)
            {
                rtl_gui_show_qrcode(local_cur_widget_list + j, 0, local_cur_menu->detal_y, i * LCD_SECTION_HEIGHT,
                                    (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
            else if ((local_cur_widget_list + j)->widget_id_type == ICON_LINE)
            {
                rtl_gui_show_line(local_cur_widget_list + j, 0, local_cur_menu->detal_y, i * LCD_SECTION_HEIGHT,
                                  (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
            }
        }
        for (uint8_t j = 0; j < local_cur_menu->current_max_bmp; j++)
        {
            if (((local_cur_bmp_list + j)->y + local_cur_menu->detal_y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                (((local_cur_bmp_list + j)->y + local_cur_menu->detal_y + (local_cur_bmp_list + j)->hight) <= i *
                 LCD_SECTION_HEIGHT))
            {
                continue;
            }
            rtl_gui_show_bmp_simple(local_cur_bmp_list + j, \
                                    0, local_cur_menu->detal_y, \
                                    i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                    pWriteBuf);
        }

        if (local_sub_menu->detal_y < LCD_HIGHT)
        {
            for (uint8_t j = 0; j < local_sub_menu->current_max_widget; j++)
            {
                if (((local_sub_widget_list + j)->y + local_sub_menu->detal_y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                    (((local_sub_widget_list + j)->y + local_sub_menu->detal_y + (local_sub_widget_list + j)->hight) <=
                     i *
                     LCD_SECTION_HEIGHT))
                {
                    continue;
                }
                if ((local_sub_widget_list + j)->widget_id_type == ICON_WIDGET)
                {
                    rtl_gui_show_bmp_sector(local_sub_widget_list + j, \
                                            0, local_sub_menu->detal_y, \
                                            i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                            pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_BACKGROUND)
                {
                    rtl_gui_show_background(local_sub_widget_list + j, \
                                            0, local_sub_menu->detal_y, \
                                            i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                            pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_STRING)
                {
                    rtl_gui_show_string(local_sub_widget_list + j, \
                                        0, local_sub_menu->detal_y, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_CLOCK_POINTER)
                {
                    rtl_gui_show_clock_pointer(local_sub_widget_list + j, 0, local_sub_menu->detal_y,
                                               i * LCD_SECTION_HEIGHT,
                                               (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_NUM)
                {
                    rtl_gui_show_string_num(local_sub_widget_list + j, 0, local_sub_menu->detal_y,
                                            i * LCD_SECTION_HEIGHT,
                                            (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_RECT)
                {
                    rtl_gui_show_rect(local_sub_widget_list + j, 0, local_sub_menu->detal_y, i * LCD_SECTION_HEIGHT,
                                      (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_QRCODE)
                {
                    rtl_gui_show_qrcode(local_sub_widget_list + j, 0, local_sub_menu->detal_y, i * LCD_SECTION_HEIGHT,
                                        (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_sub_widget_list + j)->widget_id_type == ICON_LINE)
                {
                    rtl_gui_show_line(local_sub_widget_list + j, 0, local_sub_menu->detal_y, i * LCD_SECTION_HEIGHT,
                                      (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
            }
            for (uint8_t j = 0; j < local_sub_menu->current_max_bmp; j++)
            {
                if (((local_sub_bmp_list + j)->y + local_sub_menu->detal_y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                    (((local_sub_bmp_list + j)->y + local_sub_menu->detal_y + (local_sub_bmp_list + j)->hight) <= i *
                     LCD_SECTION_HEIGHT))
                {
                    continue;
                }
                rtl_gui_show_bmp_simple(local_sub_bmp_list + j, \
                                        0, local_sub_menu->detal_y, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                        pWriteBuf);
            }
        }

        if (local_par_menu->detal_y > -LCD_HIGHT)
        {
            for (uint8_t j = 0; j < local_par_menu->current_max_widget; j++)
            {
                if (((local_par_widget_list + j)->y + local_par_menu->detal_y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                    (((local_par_widget_list + j)->y + local_par_menu->detal_y + (local_par_widget_list + j)->hight) <=
                     i *
                     LCD_SECTION_HEIGHT))
                {
                    continue;
                }
                if ((local_par_widget_list + j)->widget_id_type == ICON_WIDGET)
                {
                    rtl_gui_show_bmp_sector(local_par_widget_list + j, \
                                            0, local_par_menu->detal_y, \
                                            i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                            pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_BACKGROUND)
                {
                    rtl_gui_show_background(local_par_widget_list + j, \
                                            0, local_par_menu->detal_y, \
                                            i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                            pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_STRING)
                {
                    rtl_gui_show_string(local_par_widget_list + j, \
                                        0, local_par_menu->detal_y, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_CLOCK_POINTER)
                {
                    rtl_gui_show_clock_pointer(local_par_widget_list + j, 0, local_par_menu->detal_y,
                                               i * LCD_SECTION_HEIGHT,
                                               (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_NUM)
                {
                    rtl_gui_show_string_num(local_par_widget_list + j, 0, local_par_menu->detal_y,
                                            i * LCD_SECTION_HEIGHT,
                                            (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_RECT)
                {
                    rtl_gui_show_rect(local_par_widget_list + j, 0, local_par_menu->detal_y, i * LCD_SECTION_HEIGHT,
                                      (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_QRCODE)
                {
                    rtl_gui_show_qrcode(local_par_widget_list + j, 0, local_par_menu->detal_y, i * LCD_SECTION_HEIGHT,
                                        (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
                else if ((local_par_widget_list + j)->widget_id_type == ICON_LINE)
                {
                    rtl_gui_show_line(local_par_widget_list + j, 0, local_par_menu->detal_y, i * LCD_SECTION_HEIGHT,
                                      (i + 1)*LCD_SECTION_HEIGHT, pWriteBuf);
                }
            }
            for (uint8_t j = 0; j < local_par_menu->current_max_bmp; j++)
            {
                if (((local_par_bmp_list + j)->y + local_par_menu->detal_y >= (i + 1)*LCD_SECTION_HEIGHT) ||
                    (((local_par_bmp_list + j)->y + local_par_menu->detal_y + (local_par_bmp_list + j)->hight) <= i *
                     LCD_SECTION_HEIGHT))
                {
                    continue;
                }
                rtl_gui_show_bmp_simple(local_par_bmp_list + j, \
                                        0, local_par_menu->detal_y, \
                                        i * LCD_SECTION_HEIGHT, (i + 1)*LCD_SECTION_HEIGHT, \
                                        pWriteBuf);
            }
        }
        rtl_gui_refresh_by_dma_internal(pWriteBuf, i);
    }
}

DATA_RAM_FUNCTION
void rtl_gui_lcd_real_update_from_internal_ram(UI_MenuTypeDef *p_show_menu)
{
    if (p_show_menu == NULL)
    {
        return;
    }
    rtl_gui_dma_single_block_init(0x00000001);

//    flash_ioctl(flash_ioctl_set_seq_trans_enable, 1, 0);

    if (p_show_menu->detal_y == 0)
    {
        rtl_gui_lcd_real_update_x(p_show_menu);
    }
    else
    {
        rtl_gui_lcd_real_update_y(p_show_menu);
    }

//    flash_ioctl(flash_ioctl_set_seq_trans_enable, 0, 0);

    display_set_window(0,LCD_WIDTH-1,0,LCD_HIGHT-1);
    display_update(LCD_WIDTH*LCD_HIGHT,(void *)0x22000000, NULL);
}



void rtl_gui_lcd_update_internal(void)
{
    uint32_t old_stamp = system_get_curr_time();
    lcd_screen_updating_flag = true;
    if (rtl_gui_config.te_enable == true)
    {
        rtl_gui_lcd_te_disable();
    }


    if (FrameBufferMode == FRAMEBUFFER_MODE_NONE_PSRAM)
    {
        rtl_gui_lcd_real_update_from_internal_ram(&g_cur_menu);
    }
#if FEATURE_PSRAM
    else
    {
        rtl_gui_lcd_update_from_psram();
    }
#endif

    lcd_screen_updating_flag = false;
    uint32_t new_stamp = system_get_curr_time();
#if 1
    extern uint32_t SystemCpuClock;
    APP_PRINT_INFO2("[rtl_gui_lcd_update SystemCpuClock = %dM; t=%ld ms]", \
                    SystemCpuClock / 1000000, (new_stamp - old_stamp));
#endif
}

DATA_RAM_FUNCTION
void rtl_gui_menu_update(UI_MenuTypeDef *ui_cur, void *p_ui_cur_argv, \
                         UI_MenuTypeDef *ui_sub, void *p_ui_sub_argv, \
                         UI_MenuTypeDef *ui_par, void *p_ui_par_argv, \
                         int16_t detal_x, int16_t detal_y)
{
    FrameBufferMode = FRAMEBUFFER_MODE_NONE_PSRAM;
    if (ui_cur != NULL)
    {
        g_cur_menu.current_max_widget = ui_cur->current_max_widget;
        g_cur_menu.current_max_bmp = ui_cur->current_max_bmp;
        memcpy(g_cur_menu.pWidgetList, ui_cur->pWidgetList,
               ui_cur->current_max_widget * sizeof(UI_WidgetTypeDef));
        memcpy(g_cur_menu.pBMPList, ui_cur->pBMPList,
               ui_cur->current_max_bmp * sizeof(UI_BMPTypeDef));

        ui_cur->cur_display_info(ui_cur, &g_cur_menu, p_ui_cur_argv);

    }
    else
    {
        g_cur_menu.current_max_widget = 0;
        g_cur_menu.current_max_bmp = 0;
    }
    if (ui_sub != NULL)
    {
        g_sub_menu.current_max_widget = ui_sub->current_max_widget;
        g_sub_menu.current_max_bmp = ui_sub->current_max_bmp;
        memcpy(g_sub_menu.pWidgetList, ui_sub->pWidgetList,
               ui_sub->current_max_widget * sizeof(UI_WidgetTypeDef));
        memcpy(g_sub_menu.pBMPList, ui_sub->pBMPList,
               ui_sub->current_max_bmp * sizeof(UI_BMPTypeDef));
        ui_sub->cur_display_info(ui_sub, &g_sub_menu, p_ui_sub_argv);
    }
    else
    {
        g_sub_menu.current_max_widget = 0;
        g_sub_menu.current_max_bmp = 0;
    }
    if (ui_par != NULL)
    {
        g_par_menu.current_max_widget = ui_par->current_max_widget;
        g_par_menu.current_max_bmp = ui_par->current_max_bmp;
        memcpy(g_par_menu.pWidgetList, ui_par->pWidgetList,
               ui_par->current_max_widget * sizeof(UI_WidgetTypeDef));
        memcpy(g_par_menu.pBMPList, ui_par->pBMPList,
               ui_par->current_max_bmp * sizeof(UI_BMPTypeDef));
        ui_par->cur_display_info(ui_par, &g_par_menu, p_ui_par_argv);
    }
    else
    {
        g_par_menu.current_max_widget = 0;
        g_par_menu.current_max_bmp = 0;
    }
    g_cur_menu.detal_x = detal_x;
    if (detal_x)
    {
        g_cur_menu.detal_y = 0;
    }
    else
    {
        g_cur_menu.detal_y = detal_y;
    }

    g_cur_menu.MenuSub = &g_sub_menu;
    g_cur_menu.MenuParent = &g_par_menu;

    if (rtl_gui_config.te_enable == true)
    {
        rtl_gui_lcd_te_enable();
    }
    else
    {
        rtl_gui_lcd_update_internal();
    }
}


DATA_RAM_FUNCTION
void rtl_gui_prepare_frame_buffer(UI_MenuTypeDef *pCurMenu, \
                                  UI_MenuTypeDef *pLoadMenu, \
                                  void *p_ui_cur_argv, \
                                  UI_PSRAMBufferTypeDef *pPSRAM)
{
    FrameBufferMode = FRAMEBUFFER_MODE_PSRAM;
    if (pLoadMenu == NULL)
    {
        return;
    }
    lcd_screen_updating_flag = true;
    if (pPSRAM == &FrameBufferOrigin)
    {
        if (pCurMenu->psram_has_center_cache == false)
        {
            g_cur_menu.current_max_widget = pLoadMenu->current_max_widget;
            g_cur_menu.current_max_bmp = pLoadMenu->current_max_bmp;
            memcpy(g_cur_menu.pWidgetList, pLoadMenu->pWidgetList,
                   pLoadMenu->current_max_widget * sizeof(UI_WidgetTypeDef));
            memcpy(g_cur_menu.pBMPList, pLoadMenu->pBMPList,
                   pLoadMenu->current_max_bmp * sizeof(UI_BMPTypeDef));
            pLoadMenu->cur_display_info(pLoadMenu, &g_cur_menu, p_ui_cur_argv);
            rtl_gui_update_to_psram_framebuffer(&g_cur_menu, pPSRAM);
            pCurMenu->psram_has_center_cache = true;
        }
    }
    else if (pPSRAM == &FrameBufferLeft)
    {
        if (pCurMenu->psram_has_left_cache == false)
        {
            g_cur_menu.current_max_widget = pLoadMenu->current_max_widget;
            g_cur_menu.current_max_bmp = pLoadMenu->current_max_bmp;
            memcpy(g_cur_menu.pWidgetList, pLoadMenu->pWidgetList,
                   pLoadMenu->current_max_widget * sizeof(UI_WidgetTypeDef));
            memcpy(g_cur_menu.pBMPList, pLoadMenu->pBMPList,
                   pLoadMenu->current_max_bmp * sizeof(UI_BMPTypeDef));
            pLoadMenu->cur_display_info(pLoadMenu, &g_cur_menu, p_ui_cur_argv);
            rtl_gui_update_to_psram_framebuffer(&g_cur_menu, pPSRAM);
            pCurMenu->psram_has_left_cache = true;
        }
    }
    else if (pPSRAM == &FrameBufferRight)
    {
        if (pCurMenu->psram_has_right_cache == false)
        {
            g_cur_menu.current_max_widget = pLoadMenu->current_max_widget;
            g_cur_menu.current_max_bmp = pLoadMenu->current_max_bmp;
            memcpy(g_cur_menu.pWidgetList, pLoadMenu->pWidgetList,
                   pLoadMenu->current_max_widget * sizeof(UI_WidgetTypeDef));
            memcpy(g_cur_menu.pBMPList, pLoadMenu->pBMPList,
                   pLoadMenu->current_max_bmp * sizeof(UI_BMPTypeDef));
            pLoadMenu->cur_display_info(pLoadMenu, &g_cur_menu, p_ui_cur_argv);
            rtl_gui_update_to_psram_framebuffer(&g_cur_menu, pPSRAM);
            pCurMenu->psram_has_right_cache = true;
        }
    }
    else if (pPSRAM == &FrameBufferDown)
    {
        if (pCurMenu->psram_has_down_cache == false)
        {
            g_cur_menu.current_max_widget = pLoadMenu->current_max_widget;
            g_cur_menu.current_max_bmp = pLoadMenu->current_max_bmp;
            memcpy(g_cur_menu.pWidgetList, pLoadMenu->pWidgetList,
                   pLoadMenu->current_max_widget * sizeof(UI_WidgetTypeDef));
            memcpy(g_cur_menu.pBMPList, pLoadMenu->pBMPList,
                   pLoadMenu->current_max_bmp * sizeof(UI_BMPTypeDef));
            pLoadMenu->cur_display_info(pLoadMenu, &g_cur_menu, p_ui_cur_argv);
            rtl_gui_update_to_psram_framebuffer(&g_cur_menu, pPSRAM);
            pCurMenu->psram_has_down_cache = true;
        }
    }
    else if (pPSRAM == &FrameBufferUp)
    {
        if (pCurMenu->psram_has_up_cache == false)
        {
            g_cur_menu.current_max_widget = pLoadMenu->current_max_widget;
            g_cur_menu.current_max_bmp = pLoadMenu->current_max_bmp;
            memcpy(g_cur_menu.pWidgetList, pLoadMenu->pWidgetList,
                   pLoadMenu->current_max_widget * sizeof(UI_WidgetTypeDef));
            memcpy(g_cur_menu.pBMPList, pLoadMenu->pBMPList,
                   pLoadMenu->current_max_bmp * sizeof(UI_BMPTypeDef));
            pLoadMenu->cur_display_info(pLoadMenu, &g_cur_menu, p_ui_cur_argv);
            rtl_gui_update_to_psram_framebuffer(&g_cur_menu, pPSRAM);
            pCurMenu->psram_has_up_cache = true;
        }
    }

    lcd_screen_updating_flag = false;
}



void rtl_gui_lcd_update(bool force_update)
{
    if (force_update)
    {
        rtl_gui_lcd_update_internal();
        APP_PRINT_WARN0("[GUI CORE] Be careful this case!");
    }
    else
    {
        if (rtl_gui_config.te_enable == true)
        {
            rtl_gui_lcd_te_enable();
        }
        else
        {
            rtl_gui_lcd_update_internal();
        }
    }
}

DATA_RAM_FUNCTION
void rtl_gui_update_detal(int16_t x, int16_t y) //this api only for psram mode
{
    psram_detal_x = x;
    psram_detal_y = y;

    if (rtl_gui_config.te_enable == true)
    {
        rtl_gui_lcd_te_enable();
    }
    else
    {
        rtl_gui_lcd_update_internal();
    }
}


