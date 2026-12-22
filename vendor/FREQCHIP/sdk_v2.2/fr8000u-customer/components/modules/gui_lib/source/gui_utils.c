#include <stdint.h>

__attribute__((section("ram_code"))) void gui_memclr(void *buffer, uint8_t value, uint32_t length)
{
    uint8_t header, tail;
    uint8_t *ptr_u8 = buffer;
    uint32_t *ptr_u32 = buffer;
    uint32_t length_u32;
    
    header = (uint32_t)buffer & 0x03;
    if(header) {
        header = 4 - header;
        length -= header;
        while(header--) {
            *ptr_u8++ = 0;
        }
        ptr_u32 = (void *)ptr_u8;
    }
    
    length_u32 = length >> 2;
    while(length_u32--) {
        *ptr_u32++ = 0;
    }
    
    tail = length & 0x03;
    if(tail) {
        ptr_u8 = (void *)ptr_u32;
        while(tail--) {
            *ptr_u8++ = 0;
        }
    }
}
