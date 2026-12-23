/**
  ******************************************************************************
  * @file    dev_info_service.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   Device Information Service（DIS，0x180A）实现。
  *          维护 PnP ID、制造商名称与型号名称等可运行期改写的特征值，
  *          并按 DIS_FEATURES 条件编译出属性表后注册到 ATT 数据库。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  * 原始版本版权信息：Copyright (c) 2019, Freqchip，All rights reserved.
  *
  ******************************************************************************
  */

/*
 * INCLUDES (包含头文件)
 */
#include <stdio.h>
#include <string.h>

#include "gap_api.h"
#include "gatt_api.h"
#include "gatt_sig_uuid.h"
#include "sys_utils.h"

#include "dev_info_service.h"


/*
 * MACROS (宏定义)
 */
/// Maximal length for Characteristic values - 128 bytes
/* 各字符串特征值的最大长度（128 字节），同时是属性表里申请的缓冲区上限。 */
#define DIS_VAL_MAX_LEN                         (128)

/*
 * CONSTANTS (常量定义)
 */


// Device Information Service UUID: 0x180A
/* 设备信息服务的主服务 UUID。 */
static const uint8_t dis_svc_uuid[UUID_SIZE_2] = UUID16_ARR(DEVINFO_SERV_UUID);


/*
 * TYPEDEFS (类型定义)
 */

/*
 * GLOBAL VARIABLES (全局变量)
 */


/*
 * LOCAL VARIABLES (本地变量)
 */
/* DIS PnP ID 运行期可改写：字节 1..2=VID LE、3..4=PID LE，其余保持默认。 */
static uint8_t dis_pnp_id_value[DIS_PNP_ID_LEN] = {
    0x01u, 0x27u, 0x3Au, 0xC0u, 0xFFu, 0x10u, 0x24u
};

/* DIS 制造商名称 / 型号名称运行期可改写。 */
static char dis_manufacturer_value[DIS_NAME_MAX_LEN] = DIS_MANUFACTURER_NAME;
static uint8_t dis_manufacturer_len = DIS_MANUFACTURER_NAME_LEN;
static char dis_model_value[DIS_NAME_MAX_LEN] = DIS_MODEL_NB_STR;
static uint8_t dis_model_len = DIS_MODEL_NB_STR_LEN;

/**
  * @fn      dis_set_pnp_id
  * @brief   改写 DIS 的 PnP ID 特征值中的 VID/PID。
  * @param   vid: USB 厂商 ID（小端写入字节 1..2）
  * @param   pid: USB 产品 ID（小端写入字节 3..4）
  * @retval  None
  * @note    其余字节（版本号、厂商来源）保持默认值不变。
  */
void dis_set_pnp_id(uint16_t vid, uint16_t pid)
{
    dis_pnp_id_value[1] = (uint8_t)(vid & 0xFFu);
    dis_pnp_id_value[2] = (uint8_t)(vid >> 8);
    dis_pnp_id_value[3] = (uint8_t)(pid & 0xFFu);
    dis_pnp_id_value[4] = (uint8_t)(pid >> 8);
}

/**
  * @fn      dis_set_manufacturer_name
  * @brief   改写 DIS 的制造商名称特征值。
  * @param   name: 名称字符串（非 NULL）
  * @param   length: 名称长度，超过 DIS_NAME_MAX_LEN 时被截断
  * @retval  None
  */
void dis_set_manufacturer_name(const char *name, uint8_t length)
{
    if (name == NULL) {
        return;
    }
    if (length > DIS_NAME_MAX_LEN) {
        length = DIS_NAME_MAX_LEN;
    }
    memcpy(dis_manufacturer_value, name, length);
    dis_manufacturer_len = length;
}

/**
  * @fn      dis_set_model_name
  * @brief   改写 DIS 的型号名称特征值。
  * @param   name: 名称字符串（非 NULL）
  * @param   length: 名称长度，超过 DIS_NAME_MAX_LEN 时被截断
  * @retval  None
  */
void dis_set_model_name(const char *name, uint8_t length)
{
    if (name == NULL) {
        return;
    }
    if (length > DIS_NAME_MAX_LEN) {
        length = DIS_NAME_MAX_LEN;
    }
    memcpy(dis_model_value, name, length);
    dis_model_len = length;
}



/*********************************************************************
 * Profile Attributes - Table
 * 每一项都是一个attribute的定义。
 * 第一个attribute为Service 的的定义。
 * 每一个特征值(characteristic)的定义，都至少包含三个attribute的定义；
 * 1. 特征值声明(Characteristic Declaration)
 * 2. 特征值的值(Characteristic value)
 * 3. 特征值描述符(Characteristic description)
 * 如果有notification 或者indication 的功能，则会包含四个attribute的定义，除了前面定义的三个，还会有一个特征值客户端配置(client characteristic configuration)。
 *
 * 本表为整表中文说明：每个特征是否参与编译由 DIS_FEATURES 的特性位决定，
 * 因此 DIS_IDX_* 与 dis_att_table[] 必须严格保持同一顺序；
 * 表内的值域与长度不再逐项注释。
 */

static const gatt_attribute_t dis_att_table[] =
{
    // Device information Service Declaration
    [DIS_IDX_SERVICE] = { { UUID_SIZE_2, UUID16_ARR(GATT_PRIMARY_SERVICE_UUID)},
        GATT_PROP_READ,UUID_SIZE_2,(uint8_t *)dis_svc_uuid,
    },

#if ((DIS_FEATURES & DIS_MANUFACTURER_NAME_CHAR_SUP) == DIS_MANUFACTURER_NAME_CHAR_SUP)
    // Manufacturer name Declaration
    [DIS_IDX_MANUFACTURER_NAME_CHAR_DECLARATION] = { { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ,0,NULL,
    },
    [DIS_IDX_MANUFACTURER_NAME_VALUE] = { { UUID_SIZE_2, UUID16_ARR(MANUFACTURER_NAME_UUID)},
        GATT_PROP_READ,DIS_VAL_MAX_LEN,NULL,
    },
#endif

#if ((DIS_FEATURES & DIS_MODEL_NB_STR_CHAR_SUP) == DIS_MODEL_NB_STR_CHAR_SUP)
    // Model Number String Declaration
    [DIS_IDX_MODEL_NUMBER_CHAR_DECLARATION] = { { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ, 0,NULL,
    },
    [DIS_IDX_MODEL_NUMBER_VALUE] = { { UUID_SIZE_2, UUID16_ARR(MODEL_NUMBER_UUID)},
        GATT_PROP_READ,DIS_VAL_MAX_LEN,NULL,
    },
#endif

#if ((DIS_FEATURES & DIS_SERIAL_NB_STR_CHAR_SUP) == DIS_SERIAL_NB_STR_CHAR_SUP)
    // Serial Number String Declaration
    [DIS_IDX_SERIAL_NUMBER_CHAR_DECLARATION] = { { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ,0,NULL,
    },
    [DIS_IDX_SERIAL_NUMBER_VALUE] = { { UUID_SIZE_2, UUID16_ARR(SERIAL_NUMBER_UUID)},
        GATT_PROP_READ,DIS_VAL_MAX_LEN,NULL,
    },
#endif

#if ((DIS_FEATURES & DIS_HARD_REV_STR_CHAR_SUP) == DIS_HARD_REV_STR_CHAR_SUP)
    // Hardware Revision String Declaration
    [DIS_IDX_HARDWARE_REVISION_CHAR_DECLARATION] = { { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ,0,NULL,
    },
    [DIS_IDX_HARDWARE_REVISION_VALUE]= { { UUID_SIZE_2, UUID16_ARR(HARDWARE_REV_UUID)},
        GATT_PROP_READ,DIS_VAL_MAX_LEN,NULL,
    },
#endif

#if ((DIS_FEATURES & DIS_FIRM_REV_STR_CHAR_SUP) == DIS_FIRM_REV_STR_CHAR_SUP)
    // Firmware Revision String Declaration
    [DIS_IDX_FIRMWARE_REVISION_CHAR_DECLARATION] = { { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ,0,NULL,
    },
    [DIS_IDX_FIRMWARE_REVISION_VALUE] = { { UUID_SIZE_2, UUID16_ARR(FIRMWARE_REV_UUID)},
        GATT_PROP_READ,DIS_VAL_MAX_LEN,NULL,
    },
#endif

#if ((DIS_FEATURES & DIS_SW_REV_STR_CHAR_SUP) == DIS_SW_REV_STR_CHAR_SUP)
    // Software Revision String Declaration
    [DIS_IDX_SOFTWARE_REVISION_CHAR_DECLARATION] = { { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ,0,NULL,
    },
    [DIS_IDX_SOFTWARE_REVISION_VALUE] = { { UUID_SIZE_2, UUID16_ARR(SOFTWARE_REV_UUID)},
        GATT_PROP_READ,DIS_VAL_MAX_LEN,NULL,
    },
#endif

#if ((DIS_FEATURES & DIS_SYSTEM_ID_CHAR_SUP) == DIS_SYSTEM_ID_CHAR_SUP)
    // System ID Declaration
    [DIS_IDX_SYSTEM_ID_CHAR_DECLARATION] = { { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ,0,NULL,
    },
    // System ID Value
    [DIS_IDX_SYSTEM_ID_VALUE] = {{ UUID_SIZE_2, UUID16_ARR(SYSTEM_ID_UUID) },
        GATT_PROP_READ,DIS_VAL_MAX_LEN,NULL,
    },
#endif

#if ((DIS_FEATURES & DIS_IEEE_CHAR_SUP) == DIS_IEEE_CHAR_SUP)
    // IEEE 11073-20601 Regulatory Certification Data List Characteristic Declaration
    [DIS_IDX_IEEE_11073_CHAR_DECLARATION] = { { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ,0,NULL,
    },
    [DIS_IDX_IEEE_11073_VALUE] = { { UUID_SIZE_2, UUID16_ARR(IEEE_11073_CERT_DATA_UUID)},
        GATT_PROP_READ,DIS_VAL_MAX_LEN,NULL,
    },
#endif

#if ((DIS_FEATURES & DIS_PNP_ID_CHAR_SUP) == DIS_PNP_ID_CHAR_SUP)
    // PNP ID Declaration
    [DIS_IDX_PNP_ID_CHAR_DECLARATION] = { { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ,0,NULL,
    },
    // PNP ID Value
    [DIS_IDX_PNP_ID_VALUE] = {{ UUID_SIZE_2, UUID16_ARR(PNP_ID_UUID) },
        GATT_PROP_READ,DIS_VAL_MAX_LEN,NULL,
    },
#endif
};


/**
  * @fn      dis_gatt_op_cmp_handler
  * @brief   DIS 的 GATT 操作完成处理；DIS 只有只读特征，故本实现为空。
  * @param   p_operation: 已完成的操作描述
  * @retval  None
  */
void dis_gatt_op_cmp_handler(gatt_op_cmp_t *p_operation)
{
    if (p_operation->status == 0)
    {}
}


/**
  * @fn      dis_gatt_msg_handler
  * @brief   设备信息服务的 GATT 消息处理：按属性下标返回对应特征值。
  * @param   p_msg: GATT 层上报的消息
  * @retval  读取时返回填入的字节数；写请求与未知事件返回 0
  * @note    每个分支都受 DIS_FEATURES 条件编译保护，
  *          与属性表的编译裁剪保持一致。
  */
static uint16_t dis_gatt_msg_handler(gatt_msg_t *p_msg)
{
    switch(p_msg->msg_evt)
    {
        case GATTC_MSG_READ_REQ:
            co_printf("dis read:%d\r\n",p_msg->att_idx);
#if ((DIS_FEATURES & DIS_MANUFACTURER_NAME_CHAR_SUP) == DIS_MANUFACTURER_NAME_CHAR_SUP)
            if(p_msg->att_idx == DIS_IDX_MANUFACTURER_NAME_VALUE)
            {
                memcpy(p_msg->param.msg.p_msg_data, dis_manufacturer_value, dis_manufacturer_len);
                return dis_manufacturer_len;
            }
#endif
#if ((DIS_FEATURES & DIS_MODEL_NB_STR_CHAR_SUP) == DIS_MODEL_NB_STR_CHAR_SUP)
            else if(p_msg->att_idx == DIS_IDX_MODEL_NUMBER_VALUE)
            {
                memcpy(p_msg->param.msg.p_msg_data, dis_model_value, dis_model_len);
                return dis_model_len;
            }
#endif
#if ((DIS_FEATURES & DIS_SERIAL_NB_STR_CHAR_SUP) == DIS_SERIAL_NB_STR_CHAR_SUP)
            else if(p_msg->att_idx == DIS_IDX_SERIAL_NUMBER_VALUE)
            {
                memcpy(p_msg->param.msg.p_msg_data, DIS_SERIAL_NB_STR, DIS_SERIAL_NB_STR_LEN);
                return DIS_SERIAL_NB_STR_LEN;
            }
#endif
#if ((DIS_FEATURES & DIS_HARD_REV_STR_CHAR_SUP) == DIS_HARD_REV_STR_CHAR_SUP)
            else if(p_msg->att_idx == DIS_IDX_HARDWARE_REVISION_VALUE)
            {
                memcpy(p_msg->param.msg.p_msg_data, DIS_HARD_REV_STR, DIS_HARD_REV_STR_LEN);
                return DIS_HARD_REV_STR_LEN;
            }
#endif
#if ((DIS_FEATURES & DIS_FIRM_REV_STR_CHAR_SUP) == DIS_FIRM_REV_STR_CHAR_SUP)
            else if(p_msg->att_idx == DIS_IDX_FIRMWARE_REVISION_VALUE)
            {
                memcpy(p_msg->param.msg.p_msg_data, DIS_FIRM_REV_STR, DIS_FIRM_REV_STR_LEN);
                return DIS_FIRM_REV_STR_LEN;
            }
#endif
#if ((DIS_FEATURES & DIS_SW_REV_STR_CHAR_SUP) == DIS_SW_REV_STR_CHAR_SUP)
            else if(p_msg->att_idx == DIS_IDX_SOFTWARE_REVISION_VALUE)
            {
                memcpy(p_msg->param.msg.p_msg_data, DIS_SW_REV_STR, DIS_SW_REV_STR_LEN);
                return DIS_SW_REV_STR_LEN;
            }
#endif
#if ((DIS_FEATURES & DIS_SYSTEM_ID_CHAR_SUP) == DIS_SYSTEM_ID_CHAR_SUP)
            else if(p_msg->att_idx == DIS_IDX_SYSTEM_ID_VALUE)
            {
                memcpy(p_msg->param.msg.p_msg_data, DIS_SYSTEM_ID, DIS_SYSTEM_ID_LEN);
                return DIS_SYSTEM_ID_LEN;
            }
#endif
#if ((DIS_FEATURES & DIS_IEEE_CHAR_SUP) == DIS_IEEE_CHAR_SUP)
            else if(p_msg->att_idx == DIS_IDX_IEEE_11073_VALUE)
            {
                memcpy(p_msg->param.msg.p_msg_data, DIS_IEEE, DIS_IEEE_LEN);
                return DIS_IEEE_LEN;
            }
#endif
#if ((DIS_FEATURES & DIS_PNP_ID_CHAR_SUP) == DIS_PNP_ID_CHAR_SUP)
            else if(p_msg->att_idx == DIS_IDX_PNP_ID_VALUE)
            {
                memcpy(p_msg->param.msg.p_msg_data, dis_pnp_id_value, DIS_PNP_ID_LEN);
                return DIS_PNP_ID_LEN;
            }
#endif            
            break;

        case GATTC_MSG_WRITE_REQ:

            break;

        case GATTC_MSG_CMP_EVT:
            dis_gatt_op_cmp_handler((gatt_op_cmp_t*)&(p_msg->param.op));
            break;

        default:
            break;
    }
    return 0;
}


/**
  * @fn      dis_gatt_add_service
  * @brief   把设备信息服务添加到 ATT 数据库。
  * @param   None
  * @retval  None
  * @note    属性表指针、属性个数与消息回调必须一起填，
  *          缺任何一项都会让该服务的读写失效。
  */
void dis_gatt_add_service(void)
{
    gatt_service_t dis_profie_svc;

    dis_profie_svc.p_att_tb = dis_att_table;
    dis_profie_svc.att_nb = DIS_IDX_NB;
    dis_profie_svc.gatt_msg_handler = dis_gatt_msg_handler;


    gatt_add_service(&dis_profie_svc);
}




