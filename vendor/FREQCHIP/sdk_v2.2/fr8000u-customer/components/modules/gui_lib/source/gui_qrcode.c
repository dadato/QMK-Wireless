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
#include "app_section.h"
#include "gui_string.h"
#include "gui_qrcode.h"
#include "trace.h"

DATA_RAM_FUNCTION
void EnlargeDrawPoint(uint8_t *buf, uint8_t *displaybuffer)
{
    uint16_t pos;
    uint8_t row_bytes = (21 + 7) >> 3;
    for (uint8_t row = 0; row < 21; row++)
    {
        for (uint8_t col = 0; col < 21; col++)
        {
            if ((buf[row * row_bytes + col / 8] >> (7 - col % 8)) & 0x01)
            {
                pos = (row) * 21 * 8 + (col);
                for (uint16_t i = pos; i <= pos + 21 * 7; i = i + 21)
                {
                    displaybuffer[i] = 0xFF;
                }
            }
        }
    }
}

DATA_RAM_FUNCTION
void rtl_gui_show_qrcode(UI_WidgetTypeDef *icon_qrcode, int16_t detal_x, int16_t detal_y, int Zs,
                         int Ze, uint8_t *buf)
{
    int xs = icon_qrcode->x + detal_x;
    int ys = icon_qrcode->y + detal_y;

    uint16_t font_width = icon_qrcode->width;
    uint16_t font_height = icon_qrcode->hight;
    uint16_t colour = icon_qrcode->u.graph_color;

    if ((ys >= Ze) || ((ys + font_height) <= Zs) || (xs >= LCD_WIDTH) || (xs + font_width <= 0))
    {
        return;
    }
    uint8_t *pBMP;
    uint8_t row_bytes = (font_width + 7) >> 3;
    pBMP = (uint8_t *)icon_qrcode->addr;
    uint8_t loopx;
    uint8_t loopy;
    uint8_t addr_hs;
    uint8_t addr_hh;
    uint8_t looph;
    uint16_t write_off;

    uint16_t *writebuf = (uint16_t *)buf;

    if (ys > Zs)
    {
        addr_hs = 0;
        addr_hh = Ze - ys;
        addr_hh = (addr_hh > font_height) ? font_height : addr_hh;
        ys = ys - Zs;
    }
    else
    {
        if ((ys + font_height) < Ze)
        {
            addr_hs = Zs - ys;
            addr_hh = (ys + font_height) - Zs;
        }
        else
        {
            addr_hs = Zs - ys;
            addr_hh = Ze - Zs;
        }
        ys = 0;
    }
    looph = ys;
    pBMP = pBMP + row_bytes * addr_hs;

    if (xs < 0)
    {
        if (xs + font_width < 0)
        {
            return;
        }
        int width_cache;
        width_cache = font_width + xs;
        for (loopy = 0; loopy < addr_hh; looph ++, loopy ++)
        {
            write_off = looph * LCD_WIDTH;
            for (loopx = 0; loopx < width_cache; loopx ++)
            {
                if ((pBMP[loopy * row_bytes + (loopx - xs) / 8] >> (7 - (loopx - xs) % 8)) & 0x01)
                {
                    writebuf[write_off + loopx]  = colour;
                }
            }
        }
    }
    else if ((xs + font_width) > LCD_WIDTH)
    {
        int width_cache;
        width_cache = LCD_WIDTH - xs;
        for (loopy = 0; loopy < addr_hh; looph ++, loopy ++)
        {
            write_off = looph * LCD_WIDTH;
            for (loopx = 0; loopx < width_cache; loopx ++)
            {
                if ((pBMP[loopy * row_bytes + loopx / 8] >> (7 - loopx % 8)) & 0x01)
                {
                    writebuf[write_off + xs + loopx]  = colour;
                }
            }
        }
    }
    else
    {
        for (loopy = 0; loopy < addr_hh; loopy ++, looph ++)
        {
            for (loopx = 0; loopx < font_width; loopx ++)
            {
                write_off = looph * LCD_WIDTH;
                if ((pBMP[loopy * row_bytes + loopx / 8] >> (7 - loopx % 8)) & 0x01)
                {
                    writebuf[write_off + xs + loopx]  = colour;
                }
            }
        }
    }
}

