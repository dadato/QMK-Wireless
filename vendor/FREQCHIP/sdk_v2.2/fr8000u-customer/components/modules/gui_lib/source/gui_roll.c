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
#include "os_mem.h"
#include "math.h"
#include "app_section.h"
#include "gui_roll.h"
#include "gui_lcd_callback.h"

static uint8_t dot_width;
static uint8_t font_width;

DATA_RAM_FUNCTION
uint8_t rtl_gui_show_string_roll(UI_WidgetTypeDef *icon_font, int16_t detal_x, int16_t detal_y,
                                 int Zs,
                                 int Ze, uint8_t *writebuf)
{
    int xs = icon_font->x + detal_x + STRING_X_POS - WIDGET_X_POS;
    int ys = icon_font->y + detal_y + STRING_Y_POS - WIDGET_Y_POS;
    uint16_t hight = STRING_HIGHT;
    uint16_t width = STRING_WIDTH;
    if (icon_font->u.string_mem.font_string_addr == NULL)
    {
        return 0;
    }
    if ((ys >= Ze) || ((ys + hight) <= Zs) || (xs >= LCD_WIDTH) ||
        ((xs + width) <= 0) || (width > LCD_WIDTH))
    {
        return 0;
    }
    uint8_t font_height = icon_font->u.string_mem.single_font_height;
    uint32_t font_addr;
    uint16_t *uincode = (uint16_t *)icon_font->u.string_mem.font_string_addr;
    int16_t start_x = xs;
    int16_t string_y_end = ys + hight;
    int16_t row_start = 0;
    uint16_t i;
    uint32_t color = icon_font->u.string_mem.font_color;

    if (icon_font->active_ys || icon_font->active_ye)
    {
        if (icon_font->active_ys > (Zs + LCD_SECTION_HEIGHT))
        {
            return 0;
        }
        if (icon_font->active_ye < Ze)
        {
            return 0;
        }

        if ((icon_font->u.string_mem.current_number == 0) && ((Zs - ys) / font_height > 0))
        {
            for (i = 0; i < icon_font->u.string_mem.total_count; i++)
            {
                if (rtl_gui_get_font_dot(uincode[i], &font_addr, &dot_width, &font_width))
                {
                    xs += font_width;
                    if (xs > (start_x + width))
                    {
                        xs = start_x + font_width;
                        row_start++;
                        if (ys + (row_start + 1) * font_height > Zs)
                        {
                            icon_font->u.string_mem.current_number = i;
                            break;
                        }
                    }
                }
            }
            if (i == icon_font->u.string_mem.total_count)
            {
                return 0;
            }
        }
    }

    row_start = (Zs - ys) / font_height;
    xs = start_x;

    if (Zs < ys)
    {
        row_start = 0;
    }
    ys += font_height * row_start;


    for (i = icon_font->u.string_mem.current_number; i < icon_font->u.string_mem.total_count; i++)
    {
        if (rtl_gui_get_font_dot(uincode[i], &font_addr, &dot_width, &font_width))
        {
            if ((xs + font_width) > (start_x + width))
            {
                if (ys + font_height > Ze)
                {
                    break;
                }
                else if (ys + font_height < Ze)
                {
                    xs = start_x;
                    ys += font_height;
                    icon_font->u.string_mem.current_number = i;
                    if (ys >= string_y_end)
                    {
                        break;
                    }
                }
                else
                {
                    icon_font->u.string_mem.current_number = i;
                    break;
                }
            }

            if ((uincode[i] < 0x80) && (uincode[i] >= 0x20))
            {
                rtl_show_char(dot_width, font_height, (const unsigned char *)font_addr, xs, ys,
                              color, Zs, Ze,
                              writebuf);
                xs = xs + font_width;
            }
            else if ((uincode[i] <= 0xFFE5) && (uincode[i] >= 0x00A1))
            {
                rtl_show_char(dot_width, font_height, (const unsigned char *)font_addr, xs, ys,
                              color, Zs, Ze,
                              writebuf);
                xs = xs + font_width;
            }
        }
    }

    if (icon_font->u.string_mem.total_count == i)
    {
        if (ys + font_height <= Ze)
        {
            icon_font->u.string_mem.current_number = i;
        }
    }

    return 0;
}



