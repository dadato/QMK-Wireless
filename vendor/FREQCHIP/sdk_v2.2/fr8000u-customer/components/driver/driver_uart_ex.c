/*
  ******************************************************************************
  * @file    driver_uart_ex.c
  * @author  FreqChip Firmware Team
  * @version V1.0.0
  * @date    2021
  * @brief   UART module driver.
  *          This file provides firmware functions to manage the 
  *          Universal Asynchronous Receiver/Transmitter (UART) peripheral
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2021 FreqChip.
  * All rights reserved.
  ******************************************************************************
*/
#include "driver_uart_ex.h"

/************************************************************************************
 * @fn      uart_IRQHandler
 *
 * @brief   Handle UART interrupt request.
 *
 * @param   huart: UART handle.
 */
void uart_IRQHandler(UART_HandleTypeDef *huart)
{
    switch (__UART_INT_GET_ID(huart->UARTx))
    {
        case INT_INDEX_TXE: 
        {
            /* Data transit end */
            if (huart->u32_TxCount >= huart->u32_TxSize) 
            {                
                if(__UART_IS_TxFIFO_EMPTY(huart->UARTx))
                {
                    GLOBAL_INT_DISABLE();
                    __UART_INT_TXE_DISABLE(huart->UARTx);
                    GLOBAL_INT_RESTORE();
                
                    huart->b_TxBusy = false;
                    
                    if (huart->TxCpltCallback != NULL) 
                    {
                        huart->TxCpltCallback(huart);
                    }                
                }
            }
            else 
            {
                /* UART_FIFO_ENABLE */
                if (__UART_IS_FIFO_Enable(huart)) 
                {
                    /* Until TxFIFO full */
                    while(!__UART_IS_TxFIFO_FULL(huart->UARTx))
                    {
                        huart->UARTx->DATA_DLL.DATA = huart->p_TxData[huart->u32_TxCount++];

                        /* Data transit end */
                        if (huart->u32_TxCount >= huart->u32_TxSize)
                        {
                            if(__UART_IS_TxFIFO_EMPTY(huart->UARTx))
                            {
                                GLOBAL_INT_DISABLE();
                                __UART_INT_TXE_DISABLE(huart->UARTx);
                                GLOBAL_INT_RESTORE();
                                
                                huart->b_TxBusy = false;
                                
                                if (huart->TxCpltCallback != NULL) 
                                {
                                    huart->TxCpltCallback(huart);
                                }
                            }
                            
                            break;
                        }
                    }
                }
                else 
                {
                    huart->UARTx->DATA_DLL.DATA = huart->p_TxData[huart->u32_TxCount++];
                }
            }
        }break;


        case INT_INDEX_RX: 
        case INT_INDEX_RX_TOUT:
        {
            /* Rx ready */
            while (huart->UARTx->LSR.LSR_BIT.DR)
            {
                huart->p_RxData[huart->u32_RxCount++] = huart->UARTx->DATA_DLL.DATA;

                /* Data receive end */
                if (huart->u32_RxCount >= huart->u32_RxSize)
                {
                    GLOBAL_INT_DISABLE();
                    __UART_INT_RX_DISABLE(huart->UARTx);
                    GLOBAL_INT_RESTORE();

                    huart->b_RxBusy = false;

                    if (huart->RxCpltCallback != NULL) 
                    {
                        huart->RxCpltCallback(huart);
                    }
                            
                    break;
                }
            }
        }break;

        default: break; 
    }
}

/************************************************************************************
 * @fn      uart_init_ex
 *
 * @brief   Initialize the UART according to the specified parameters in the struct_UARTInit_t
 *
 * @param   huart: UART handle.
 */
bool uart_init_ex(UART_HandleTypeDef *huart)
{
    /* stop uart interrupt */
    uart_transmit_IT_stop(huart);
    uart_receive_IT_stop(huart);

    /* Config Data Length */
    huart->UARTx->LCR.DLS  = huart->Init.DataLength;
    /* Config Stop Bits*/
    huart->UARTx->LCR.STOP = huart->Init.StopBits;
    /* Config Parity */
    if (huart->Init.Parity != UART_PARITY_NONE) 
    {
        huart->UARTx->LCR.PEN = 1;

        switch (huart->Init.Parity)
        {
            case UART_PARITY_ODD:  huart->UARTx->LCR.SP = 0; huart->UARTx->LCR.EPS = 0; break;
            case UART_PARITY_EVEN: huart->UARTx->LCR.SP = 0; huart->UARTx->LCR.EPS = 1; break;
            case UART_PARITY_0:    huart->UARTx->LCR.SP = 1; huart->UARTx->LCR.EPS = 1; break;
            case UART_PARITY_1:    huart->UARTx->LCR.SP = 1; huart->UARTx->LCR.EPS = 0; break;

            default: break;
        }
    }
    else 
    {
        huart->UARTx->LCR.PEN = 0;
    }


    /* Config FIFO¡¢DMA¡¢RxFIF/TxFIFO threshold */
    huart->FCR_Shadow = huart->Init.FIFO_Mode | (huart->Init.FIFO_Mode << FCR_DMAM);

    huart->UARTx->FCR_IID.FCR = huart->FCR_Shadow;

    /* Config BaudRate */
    if(uart_config_baudRate(huart) != true)
    {
         return false;
    }
    else
    {
         return true;        
    }
}

/************************************************************************************
 * @fn      uart_transmit
 *
 * @brief   Send an amount of data in blocking mode.
 *
 * @param   huart: UART handle.
 * @param   fp_Data: Pointer to data buffer.
 * @param   fu32_Size: Amount of data to be sent.
 */
void uart_transmit(UART_HandleTypeDef *huart, uint8_t *fp_Data, uint32_t fu32_Size)
{
    /* UART_FIFO_ENABLE */
    if (__UART_IS_FIFO_Enable(huart))
    {
        while (fu32_Size--) 
        {
            /* TxFIFO FULL */
            while(!(huart->UARTx->USR.TFNF));
            /* Send data */
            huart->UARTx->DATA_DLL.DATA = *fp_Data++;
        }
    }
    else 
    {
        while (fu32_Size--) 
        {
            /* Tx not empty */
            while(!(huart->UARTx->LSR.LSR_BIT.THRE));
            /* Send data */
            huart->UARTx->DATA_DLL.DATA = *fp_Data++;
        }
    }
}

/************************************************************************************
 * @fn      uart_receive
 *
 * @brief   Receive an amount of data in blocking mode.
 *
 * @param   huart: UART handle.
 * @param   fp_Data: Pointer to data buffer.
 * @param   fu32_Size: Amount of data to be receive.
 */
void uart_receive(UART_HandleTypeDef *huart, uint8_t *fp_Data, uint32_t fu32_Size)
{
    while (fu32_Size--) 
    {
        /* Rx ready */
        while (!(huart->UARTx->LSR.LSR_BIT.DR));
        /* receive data */
        *fp_Data++ = huart->UARTx->DATA_DLL.DATA;
    }
}

/************************************************************************************
 * @fn      uart_transmit_IT
 *
 * @brief   Send an amount of data in interrupt mode.
 *
 * @param   huart: UART handle.
 * @param   fp_Data: Pointer to data buffer.
 * @param   fu32_Size: Amount of data to be sent.
 */
void uart_transmit_IT(UART_HandleTypeDef *huart, uint8_t *fp_Data, uint32_t fu32_Size)
{
    if (huart->b_TxBusy)
        return;

    huart->p_TxData    = fp_Data;
    huart->u32_TxCount = 0;
    huart->u32_TxSize  = fu32_Size;
    huart->b_TxBusy    = true;

    GLOBAL_INT_DISABLE();
    /* UART_FIFO_ENABLE */
    if (__UART_IS_FIFO_Enable(huart)) 
    {
        /* Tx empty interrupt and fifo enable */
        __UART_INT_TXE_ENABLE_FE(huart->UARTx);
    }
    else 
    {
        /* Tx empty interrupt and fifo disable */
        __UART_INT_TXE_ENABLE_FD(huart->UARTx);
    }
    GLOBAL_INT_RESTORE();
}

/************************************************************************************
 * @fn      uart_transmit_IT_stop
 *
 * @brief   uart transmit IT stop.
 *
 * @param   huart: UART handle.
 */
void uart_transmit_IT_stop(UART_HandleTypeDef *huart)
{
    huart->b_TxBusy = false; 

    GLOBAL_INT_DISABLE();
    __UART_INT_TXE_DISABLE(huart->UARTx);
    GLOBAL_INT_RESTORE();
}

/************************************************************************************
 * @fn      uart_receive_IT
 *
 * @brief   Receive an amount of data in interrupt mode.
 *
 * @param   huart: UART handle.
 * @param   fp_Data: Pointer to data buffer.
 * @param   fu32_Size: Amount of data to be receive.
 */
void uart_receive_IT(UART_HandleTypeDef *huart, uint8_t *fp_Data, uint32_t fu32_Size)
{
    if (huart->b_RxBusy)
        return;

    huart->p_RxData    = fp_Data;
    huart->u32_RxCount = 0;
    huart->u32_RxSize  = fu32_Size;
    huart->b_RxBusy    = true;

    /* data ready, character timeout interrupt enable */
    GLOBAL_INT_DISABLE();
    __UART_INT_RX_ENABLE(huart->UARTx);
    GLOBAL_INT_RESTORE();
}

/************************************************************************************
 * @fn      uart_receive_IT_stop
 *
 * @brief   uart receive IT stop.
 *
 * @param   huart: UART handle.
 */
void uart_receive_IT_stop(UART_HandleTypeDef *huart)
{
    huart->b_RxBusy = false; 

    GLOBAL_INT_DISABLE();
    __UART_INT_RX_DISABLE(huart->UARTx);
    GLOBAL_INT_RESTORE();
}

/************************************************************************************
 * @fn      uart_transmit_DMA
 *
 * @brief   Send an amount of data in DMA mode.
 *
 * @param   huart: UART handle.
 */
void uart_transmit_DMA(UART_HandleTypeDef *huart)
{
    /* UART_FIFO_ENABLE */
    if (__UART_IS_FIFO_Enable(huart)) 
    {
        /* Tx FIFO reset */
        __UART_TxFIFO_Reset(huart);
    }
}

/************************************************************************************
 * @fn      uart_receive_DMA
 *
 * @brief   Receive an amount of data in DMA mode.
 *
 * @param   huart: UART handle.
 */
void uart_receive_DMA(UART_HandleTypeDef *huart)
{
    /* Rx FIFO reset */
    __UART_RxFIFO_Reset(huart);
}

/************************************************************************************
 * @fn      uart_config_baudRate
 *
 * @brief   Config BaudRate
 *
 * @param   huart: UART handle.
 */
bool uart_config_baudRate(UART_HandleTypeDef *huart)
{
    uint32_t i;
    uint32_t lu32_UartClock;
    uint32_t lu32_Integer;
    uint64_t lu64_Fractional;
    uint16_t lu32_TempValue[2];
    
    if (huart->UARTx == Uart0)
    {
        __SYSTEM_GET_UART0_CLK_SELECT(lu32_UartClock);
    }
    else
    {
        lu32_UartClock = system_get_clock();
    }

    /* Calculate the integer part */
    lu32_Integer = lu32_UartClock / (16 * huart->Init.BaudRate);
    
    /* Calculate the fractional part */
    lu64_Fractional = lu32_UartClock % (16 * huart->Init.BaudRate);
    lu64_Fractional = (lu64_Fractional * 10000) / (16 * huart->Init.BaudRate);

    for (i = 0; i < 0xF; i++)
    {
        lu32_TempValue[0] = (i * 10000) / 16;
        lu32_TempValue[1] = ((i + 1) * 10000) / 16;
        
        if (lu64_Fractional >= lu32_TempValue[0] && lu64_Fractional <= lu32_TempValue[1]) 
        {
            if (lu64_Fractional - lu32_TempValue[0] < lu32_TempValue[1] - lu64_Fractional) 
            {
                lu64_Fractional = i;
            }
            else 
            {
                lu64_Fractional = i + 1;
            }

            break;
        }
        else if (i == 0xE)
        {
            lu64_Fractional = 0xF;
        }
    }
    
    /* DLL DLH register access enable */
    __UART_DLL_DLH_ACCESS_ENABLE(huart->UARTx);
    
    if(!(__UART_IS_DLL_DLH_ACCESS(huart->UARTx)))
    {
        return false;  
    } 

    huart->UARTx->DATA_DLL.DLL =  lu32_Integer & 0xFF;
    huart->UARTx->IER_DLH.DLH  = (lu32_Integer >> 8) & 0xFF;
    huart->UARTx->DLF.DLF      =  lu64_Fractional;
    
    /* DLL DLH register access disable */
    __UART_DLL_DLH_ACCESS_DISABLE(huart->UARTx);
    return true;    
}
