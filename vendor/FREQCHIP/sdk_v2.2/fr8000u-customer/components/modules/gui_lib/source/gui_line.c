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
#include "gui_line.h"

static uint16_t col_cur = 0;

DATA_RAM_FUNCTION
void DrawPoint(uint16_t col, uint16_t row, uint16_t pos_x, uint16_t pos_y, uint16_t width,
               uint16_t hight, uint16_t color_line, uint16_t color_graph, uint8_t *displaybuf)
{
    uint32_t pos;
    uint16_t *BMP = (uint16_t *)displaybuf;

    pos = (row - pos_y) * width + (col - pos_x);
    BMP[pos] = color_line;
    if (col_cur != col)
    {
        col_cur = col;
    }
    else
    {
        return;
    }
    for (uint32_t i = pos + width; i < width * hight; i = i + width)
    {
        BMP[i] = color_graph;
    }
}

DATA_RAM_FUNCTION
void DrawLine(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t pos_x,
              uint16_t pos_y, uint16_t width, uint16_t hight, uint16_t color_line, uint16_t color_graph,
              uint8_t *displaybuf)
{
    uint16_t len;
    uint16_t x;
    uint16_t y;
    uint16_t dx;
    uint16_t dy;
    if (y0 == y1)
    {
        uint16_t large_x;
        uint16_t small_x;
        if (x1 >= x0)
        {
            large_x = x1;
            small_x = x0;
        }
        else
        {
            large_x = x0;
            small_x = x1;
        }

        len = large_x - small_x + 1;

        for (uint16_t i = 0; i < len; i++)
        {
            DrawPoint(small_x + i, y0, pos_x, pos_y, width, hight, color_line, color_graph, displaybuf);
        }
        return;
    }
    else if (y0 > y1)
    {
        dy = y0 - y1;
    }
    else
    {
        dy = y1 - y0;
    }
    if (x0 == x1)
    {
        uint16_t large_y;
        uint16_t small_y;
        if (y1 >= y0)
        {
            large_y = y1;
            small_y = y0;
        }
        else
        {
            large_y = y0;
            small_y = y1;
        }

        len = large_y - small_y + 1;
        for (uint16_t i = 0; i < len; i++)
        {
            DrawPoint(x0, small_y + i, pos_x, pos_y, width, hight, color_line, color_graph, displaybuf);
        }
        return;
    }
    else if (x0 > x1)
    {
        dx = x0 - x1;
        x = x1;
        x1 = x0;
        y = y1;
        y1 = y0;
    }
    else
    {
        dx = x1 - x0;
        x = x0;
        y = y0;
    }
    if (dx == dy)
    {
        while (x <= x1)
        {
            DrawPoint(x, y, pos_x, pos_y, width, hight, color_line, color_graph, displaybuf);
            x++;
            if (y > y1)
            {
                y--;
            }
            else
            {
                y++;
            }
        }
    }
    else
    {
        DrawPoint(x, y, pos_x, pos_y, width, hight, color_line, color_graph, displaybuf);
        if (y < y1)
        {
            if (dx > dy)
            {
                int16_t p = dy * 2 - dx;
                int16_t twoDy = 2 * dy;
                int16_t twoDyMinusDx = 2 * (dy - dx);
                while (x < x1)
                {
                    x++;
                    if (p < 0)
                    {
                        p += twoDy;
                    }
                    else
                    {
                        y++;
                        p += twoDyMinusDx;
                    }
                    DrawPoint(x, y, pos_x, pos_y, width, hight, color_line, color_graph, displaybuf);
                }
            }
            else
            {
                int16_t p = dx * 2 - dy;
                int16_t twoDx = 2 * dx;
                int16_t twoDxMinusDy = 2 * (dx - dy);
                while (y < y1)
                {
                    y++;
                    if (p < 0)
                    {
                        p += twoDx;
                    }
                    else
                    {
                        x++;
                        p += twoDxMinusDy;
                    }
                    DrawPoint(x, y, pos_x, pos_y, width, hight, color_line, color_graph, displaybuf);
                }
            }
        }
        else
        {
            if (dx > dy)
            {
                int16_t p = dy * 2 - dx;
                int16_t twoDy = 2 * dy;
                int16_t twoDyMinusDx = 2 * (dy - dx);
                while (x < x1)
                {
                    x++;
                    if (p < 0)
                    {
                        p += twoDy;
                    }
                    else
                    {
                        y--;
                        p += twoDyMinusDx;
                    }
                    DrawPoint(x, y, pos_x, pos_y, width, hight, color_line, color_graph, displaybuf);
                }
            }
            else
            {
                int16_t p = dx * 2 - dy;
                int16_t twoDx = 2 * dx;
                int16_t twoDxMinusDy = 2 * (dx - dy);
                while (y1 < y)
                {
                    y--;
                    if (p < 0)
                    {
                        p += twoDx;
                    }
                    else
                    {
                        x++;
                        p += twoDxMinusDy;
                    }
                    DrawPoint(x, y, pos_x, pos_y, width, hight, color_line, color_graph, displaybuf);
                }
            }
        }
    }
}

DATA_RAM_FUNCTION
uint8_t rtl_gui_show_line(UI_WidgetTypeDef *widget, int16_t detal_x, int16_t detal_y, int Zs,
                          int Ze, uint8_t *buf)
{
    int xs = widget->x + detal_x;
    int ys = widget->y + detal_y;
    int width = widget->width;
    int height = widget->hight;
    unsigned char *BMP = (unsigned char *)widget->addr;
    int y_start = widget->active_ys;
    int y_end = widget->active_ye;
    if (BMP == 0)
    {
        return 0;
    }
    if ((y_start == 0) && (y_end == 0))
    {
        y_start = 0;
        y_end = LCD_HIGHT;
    }

    if (y_start > (Zs + LCD_SECTION_HEIGHT))
    {
        return 0;
    }
    if (y_end < Ze)
    {
        return 0;
    }

    uint16_t loopk;
    uint16_t loopj;
    uint16_t loopy;
    uint16_t addr_hs;
    uint16_t addr_hh;
    uint16_t read_off;
    uint16_t write_off;
    uint8_t *bmp_data;

#if PIXEL_FORMAT == RGB16BIT_565
    uint16_t *writebuf = (uint16_t *)buf;
    uint16_t tempcolour;
#elif PIXEL_FORMAT == RGB24BIT_888
    uint8_t *writebuf = buf;
#endif

    if ((ys >= Ze) || (xs >= LCD_WIDTH) || ((ys + height) <= Zs) || ((xs + width) <= 0) ||
        (width > LCD_WIDTH))
    {
        return 0;
    }

    if (ys > Zs)
    {
        addr_hs = 0;
        addr_hh = Ze - ys;
        addr_hh = (addr_hh > height) ? height : addr_hh;
        ys = ys - Zs;
    }
    else
    {
        if ((ys + height) < Ze)
        {
            addr_hs = Zs - ys;
            addr_hh = (ys + height) - Zs;
        }
        else
        {
            addr_hs = Zs - ys;
            addr_hh = Ze - Zs;
        }
        ys = 0;
    }
    loopy = ys;

    bmp_data = (uint8_t *)(BMP + width * PIXEL_BYTES * addr_hs);

    if ((xs < 0) && ((xs + width) > 0))
    {
        int width_cache;
        width_cache = width + xs;
        for (loopk = 0; loopk < addr_hh; loopk ++, loopy ++)
        {
            read_off = loopk * width;
            write_off = loopy * LCD_WIDTH;
            for (loopj = 0; loopj < width_cache; loopj ++)
            {
#if PIXEL_FORMAT == RGB16BIT_565
                tempcolour = *((uint16_t *)bmp_data + read_off + (loopj - xs));
                if (tempcolour  != 0)
                {
                    writebuf[write_off + loopj] = tempcolour;
                }
#elif PIXEL_FORMAT == RGB24BIT_888
                uint8_t *pixel = bmp_data + (read_off + loopj - xs) * PIXEL_BYTES;
                if ((*pixel) || (*(pixel + 1)) || (*(pixel + 2)))
                {
                    writebuf[(write_off + loopj) * PIXEL_BYTES] = *pixel;
                    writebuf[(write_off + loopj) * PIXEL_BYTES + 1] = *(pixel + 1);
                    writebuf[(write_off + loopj) * PIXEL_BYTES + 2] = *(pixel + 2);
                }
#endif
            }
        }
    }
    else if (((xs + width) > LCD_WIDTH) && (xs <= LCD_WIDTH))
    {
        int width_cache;
        width_cache = LCD_WIDTH - xs;
        for (loopk = 0; loopk < addr_hh; loopk ++, loopy ++)
        {
            read_off = loopk * width;
            write_off = loopy * LCD_WIDTH;
            for (loopj = 0; loopj < width_cache; loopj ++)
            {
#if PIXEL_FORMAT == RGB16BIT_565
                tempcolour = *((uint16_t *)bmp_data + read_off + loopj);
                if (tempcolour  != 0)
                {
                    writebuf[write_off + xs + loopj] = tempcolour;
                }
#elif PIXEL_FORMAT == RGB24BIT_888
                uint8_t *pixel = bmp_data + (read_off + loopj) * PIXEL_BYTES;
                if ((*pixel) || (*(pixel + 1)) || (*(pixel + 2)))
                {
                    writebuf[(write_off + xs + loopj) * PIXEL_BYTES] = *pixel;
                    writebuf[(write_off + xs + loopj) * PIXEL_BYTES + 1] = *(pixel + 1);
                    writebuf[(write_off + xs + loopj) * PIXEL_BYTES + 2] = *(pixel + 2);
                }
#endif

            }
        }
    }
    else if ((xs >= 0) && ((xs + width) <= LCD_WIDTH))
    {
        for (loopk = 0; loopk < addr_hh; loopk ++, loopy ++)
        {
            read_off = loopk * width;
            write_off = loopy * LCD_WIDTH;
            for (loopj = 0; loopj < width; loopj ++)
            {
#if PIXEL_FORMAT == RGB16BIT_565
                tempcolour = *((uint16_t *)bmp_data + read_off + loopj);
                if (tempcolour  != 0)
                {
                    writebuf[write_off + xs + loopj] = tempcolour;
                }
#elif PIXEL_FORMAT == RGB24BIT_888
                uint8_t *pixel = bmp_data + (read_off + loopj) * PIXEL_BYTES;
                if ((*pixel) || (*(pixel + 1)) || (*(pixel + 2)))
                {
                    writebuf[(write_off + xs + loopj) * PIXEL_BYTES] = *pixel;
                    writebuf[(write_off + xs + loopj) * PIXEL_BYTES + 1] = *(pixel + 1);
                    writebuf[(write_off + xs + loopj) * PIXEL_BYTES + 2] = *(pixel + 2);
                }
#endif
            }
        }
    }

    return xs + width;
}



