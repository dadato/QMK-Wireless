/*
  ******************************************************************************
  * @file    rgb_demo.h
  * @author  FreqChip Firmware Team
  * @version V1.0.0
  * @date    2021
  * @brief   Header file of RGB module demo.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2021 FreqChip.
  * All rights reserved.
  ******************************************************************************
*/
#ifndef __RGB_DEMO_H__
#define __RGB_DEMO_H__

#include <stdint.h>
#include <stdbool.h>

/* GPIO demo select */
typedef enum
{
	RGB_INTERACTION,
	RGB_INTERACTION_DMA,
}enum_RGB_Demo_t;

/* Exported functions --------------------------------------------------------*/

/* rgb_demo */
void rgb_demo(enum_RGB_Demo_t fe_Demo);

#endif
