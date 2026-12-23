/**
  ******************************************************************************
  * @file    usb_hid_ota.c
  * @author  QMK-Wireless（原始版本 FreqChip Firmware Team）
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   厂商旧式 USB OTA 例程实现：OS 任务入口、暂存区地址推导与
  *          查询/擦除/写入/重启四类 OTA 命令的同步处理。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  * 厂商旧式USB OTA例程，保留其OS任务/命令结构，非桥AA55 BOOT升级入口。
  * 当前usb_hid_user的EP3接收回调不投递此任务；本文件不提供自动接入能力。
  * 若由其他调用者使用，必须在任务上下文提供完整、已验证长度的OTA命令；
  * 本实现无接收长度参数、无完整边界校验，不能当作任意USB字节流解析器。
  * 响应走EP3旧发送接口，忙时可能跳过，不具有桥EP4持久队列交付语义。
  */
#include "usb_hid_ota.h"
#include "ota.h"
#include "os_mem.h"
#include "sys_utils.h"
#include "usb_hid.h"
#include "driver_flash.h"
#include "crc32.h"
#include "os_timer.h"
#include "os_task.h"
#include "driver_uart.h"
#include "co_log.h"
#undef LOG_LOCAL_LEVEL
#define LOG_LOCAL_LEVEL        (LOG_LEVEL_NONE)
/* 厂商日志标签；本文件将本地日志级别设为NONE，保留原日志调用。 */
static const char *app_tag = "usb_ota";

/* first_loop由外部管理，首次命令置OTA状态并按需分配512B缓冲；
 * ota_recving_buffer在本文件后续未使用/释放。at_data_idx为命令计数，非字节偏移。
 * task_id是OS任务句柄，供外部投递事件，本文件不自行注册USB接收事件源。 */
extern  uint8_t first_loop;
static uint8_t *ota_recving_buffer = NULL;
static uint16_t at_data_idx;
uint16_t usb_hid_ota_task_id;




/* OS事件入口：event->param为OTA命令指针，接收事件调用同步处理函数；
 * 测试事件只输出字符。返回EVT_CONSUMED，未识别事件也消费；不释放param。 */
/* ------------------------------ OS 任务 ------------------------------ */
/**
  * @fn      usb_hid_ota_task_func
  * @brief   OTA 任务入口：接收事件调用同步处理函数，测试事件仅输出字符。
  * @param   event: OS 事件指针，param 为 OTA 命令指针
  * @retval  固定返回 EVT_CONSUMED，未识别事件同样消费
  * @note    不释放 param；命令处理为同步执行，期间占用本任务上下文。
  */
static int usb_hid_ota_task_func(os_event_t *event)
{
    switch(event->event_id)
    {
        case USB_HID_OTA_REC:
            uart_putc_noint_no_wait(UART0 ,'R');
            usb_hid_otas_recv_data((uint8_t *)event->param);
            break;
        case USB_TASK_TEST:
            uart_putc_noint_no_wait(UART0 ,'U');
            break;
    }

    return EVT_CONSUMED;
}
/* 无参数/返回值；创建厂商OS任务并保存句柄，不配置USB或启动桥BOOT。 */
/**
  * @fn      usb_hid_ota_task_init
  * @brief   创建厂商 OTA OS 任务并保存任务句柄。
  * @param   None
  * @retval  None
  * @note    不配置 USB，也不启动桥 BOOT；事件源需外部投递。
  */
void usb_hid_ota_task_init(void )
{
    usb_hid_ota_task_id = os_task_create(usb_hid_ota_task_func);
}
/* 无参数；从A区信息中的image_size推导暂存区起点，返回Flash字节偏移，
 * 不是QSPI映射绝对地址；此处不验证A区信息或暂存空间容量。 */
/**
  * @fn      app_otas_get_storage_address
  * @brief   由 A 区镜像信息中的 image_size 推导暂存区起始偏移。
  * @param   None
  * @retval  暂存区起点，单位为 Flash 字节偏移（非 QSPI 映射绝对地址）
  * @note    不校验 A 区信息有效性，也不检查暂存空间容量。
  */
static uint32_t app_otas_get_storage_address(void)
{
    struct image_info_t *image_info = (struct image_info_t *)(QSPI0_DAC_ADDRESS+A_ZONE_INFO_OFFSET);
    return (image_info->jump_table.image_size + A_ZONE_IMAGE_OFFSET);  //partA, then return partB flash Addr
}

/* 同步处理一条厂商OTA命令，仅任务上下文调用；p_data指向完整命令结构及尾随数据，
 * 地址字段为Flash字节偏移，length/firmware_length单位B；调用方保证结构与长度有效。
 * 返回无；函数不释放p_data，只释放自己分配的响应。可能擦写Flash或直接复位。
 * 流程：查询暂存基址→按页擦除→按地址写入→REBOOT生成B区镜像信息并复位；
 * OTA_CRC_CHECK才启用超时、地址连续性检查及主机提供的整包CRC32比较。
 * 基础响应为原操作码/长度/结果加命令相关结构，分配尾部64B供EP3固定报表发送；
 * “发送”仅尝试写FIFO，不等待主机确认，也不能保证擦写失败均转为错误结果。 */
/* ---------------------------- 命令处理主流程 ---------------------------- */
/**
  * @fn      usb_hid_otas_recv_data
  * @brief   同步处理一条厂商 OTA 命令：查询暂存基址 / 按页擦除 / 按地址写入 / 重启生效。
  * @param   p_data: 完整 OTA 命令结构首地址（含尾随数据），由调用方保证有效
  * @retval  None
  * @note    只释放自己分配的响应缓冲，不释放 p_data；可能擦写 Flash 或直接复位；
  *          响应仅尝试写 EP3 FIFO，不等待主机确认。
  */
void usb_hid_otas_recv_data(uint8_t *p_data)
{
    struct app_ota_cmd_hdr_t *cmd_hdr = (struct app_ota_cmd_hdr_t *)p_data;
    struct app_ota_rsp_hdr_t *rsp_hdr;
    uint16_t rsp_data_len = (OTA_HDR_OPCODE_LEN+OTA_HDR_LENGTH_LEN+OTA_HDR_RESULT_LEN);


    if(first_loop)
    {
        first_loop = false;
        app_set_ota_state(1);

        if(ota_recving_buffer == NULL) {
            ota_recving_buffer = os_malloc(512);
        }
#ifdef OTA_CRC_CHECK
        //printf("ota_start1111\r\n");
        ota_start();
#endif
    }

    LOG_INFO(app_tag,"app_otas_recv_data[%d]: %d\r\n",at_data_idx, cmd_hdr->cmd.write_data.length);
    show_reg(p_data,sizeof(struct app_ota_cmd_hdr_t),LOG_LOCAL_LEVEL);
#ifdef OTA_CRC_CHECK
    os_timer_stop(&os_timer_ota);
    os_timer_start(&os_timer_ota, OTA_TIMEOUT, 0);
#endif
    at_data_idx++;
	ota_change_flash_pin();
    switch(cmd_hdr->opcode){
        case OTA_CMD_GET_STR_BASE:
            at_data_idx = 0;
            
            rsp_data_len += sizeof(struct storage_baseaddr);
            break;
		case OTA_CMD_PAGE_ERASE:
            rsp_data_len += sizeof(struct page_erase_rsp);
            break;
        case OTA_CMD_WRITE_DATA:
            rsp_data_len += sizeof(struct write_data_rsp);
            break;
    }

    struct otas_send_rsp *req =os_zalloc(sizeof(struct otas_send_rsp)+64); //os_malloc(sizeof(struct otas_send_rsp) + rsp_data_len);
    uint16_t base_length;


    req->length = rsp_data_len;
    rsp_hdr = (struct app_ota_rsp_hdr_t *)&req->buffer[0];
    rsp_hdr->result = OTA_RSP_SUCCESS;
    rsp_hdr->org_opcode = cmd_hdr->opcode;
    rsp_hdr->length = rsp_data_len - (OTA_HDR_OPCODE_LEN+OTA_HDR_LENGTH_LEN+OTA_HDR_RESULT_LEN);

    switch(cmd_hdr->opcode){
        case OTA_CMD_GET_STR_BASE:
            rsp_hdr->rsp.baseaddr.baseaddr = app_otas_get_storage_address();
#ifdef OTA_CRC_CHECK
            ota_addr_check = rsp_hdr->rsp.baseaddr.baseaddr;
#endif
            break;
        case OTA_CMD_PAGE_ERASE:
        {
            /* 只检查不低于推导出的暂存区；低地址分支直接break，result仍保留SUCCESS，
             * 此处没有Flash上界/扇区对齐校验，不能据响应推断完整擦除验证。 */
            rsp_hdr->rsp.page_erase.base_address = cmd_hdr->cmd.page_erase.base_address;
#if 1
            ///co_printf("cur_code_addr:%x\r\n",new_bin_base);
            if(rsp_hdr->rsp.page_erase.base_address < app_otas_get_storage_address())
            {
                LOG_INFO(app_tag,"Err:%x\r\n",rsp_hdr->rsp.page_erase.base_address );
                break;
            }
#endif
			LOG_INFO(app_tag,"erase addr:0x%x\r\n",rsp_hdr->rsp.page_erase.base_address);
            app_otas_erase(rsp_hdr->rsp.page_erase.base_address);
			LOG_INFO(app_tag,"erase end \r\n");
        }
        break;
		case OTA_CMD_WRITE_DATA:
        {
            /* 写入数据紧跟命令头和write_data_cmd结构；长度取自命令，非USB包边界。
             * 可选CRC路径允许连续地址或同一块重发，地址异常会停止OTA并提前返回。 */
            rsp_hdr->rsp.write_data.base_address = cmd_hdr->cmd.write_data.base_address;
            rsp_hdr->rsp.write_data.length = cmd_hdr->cmd.write_data.length;
//write user data.
#ifdef OTA_CRC_CHECK
            if((rsp_hdr->rsp.write_data.base_address !=(ota_addr_check + ota_addr_check_len)) &&
                (rsp_hdr->rsp.write_data.base_address !=ota_addr_check)){//for OTA write addr error  no req
                LOG_INFO(app_tag,"rsp_hdr->rsp.write_data.base_address = %x\r\nota_addr_check=%x,\r\nSUM=%x\r\n",rsp_hdr->rsp.write_data.base_address,ota_addr_check,rsp_hdr->rsp.write_data.base_address +55);
                os_free(req);
                ota_stop(OTA_ADDR_ERROR);
                return;
            }else{
                ota_addr_check = rsp_hdr->rsp.write_data.base_address;
                ota_addr_check_len = rsp_hdr->rsp.write_data.length;
            }
#endif
            app_otas_save_data(rsp_hdr->rsp.write_data.base_address,
                               p_data + (OTA_HDR_OPCODE_LEN+OTA_HDR_LENGTH_LEN)+sizeof(struct write_data_cmd),
                               rsp_hdr->rsp.write_data.length);
        }
        break;
		case OTA_CMD_REBOOT:
            {
                /* 从暂存镜像头读取大小，计算镜像CRC/跳转表CRC，构造有效B区信息；
                 * 可选整包CRC通过才写B区信息。失败分支尝试回错误后停止并复位；
                 * 正常分支尝试响应、退出OTA状态、延时约10ms后复位，不等USB ACK。 */
                uint32_t check_crc = 0;
                LOG_INFO(app_tag,"REBOOT\r\n\r\n");
                uint32_t image_offset, image_length;
                struct image_info_t image_info_tmp = {0};
                flash_read(app_otas_get_storage_address(), sizeof(struct jump_table_t), (uint8_t *)&image_info_tmp);
                image_offset = app_otas_get_storage_address() + B_ZONE_IMAGE_OFFSET;
                image_length = image_info_tmp.jump_table.image_size - B_ZONE_IMAGE_OFFSET;
                
                image_info_tmp.compressed_info.compressed_label = 0xFFFFFFFF;
                image_info_tmp.compressed_info.compressed_image_crc = 0;

                image_info_tmp.crc.image_crc = crc32(0xffffffff, (const uint8_t *)(QSPI0_DAC_ADDRESS + image_offset), image_length);
                LOG_INFO(app_tag,"CRC:0x%x   addr:0x%x   len=%d\r\n",image_info_tmp.crc.image_crc,QSPI0_DAC_ADDRESS + image_offset,image_length);
                image_info_tmp.crc.jump_table_crc 
                    = crc32(0xffffffff, (const uint8_t *)(&image_info_tmp),(uint32_t)&(((struct jump_table_t *)0)->checkword)); 

                image_info_tmp.image_storage_offset = image_offset;
                image_info_tmp.image_length = image_length;
                
                image_info_tmp.flash_protect_mask = 0x7C;//0xFFFFFFFF;
                image_info_tmp.image_valid = JUMP_TABLE_OTA_IMAGE_VALID;
                
#ifdef OTA_CRC_CHECK
				//printf("rec: crc = 0x%x, fw_len = %d",cmd_hdr->cmd.fir_crc_data.CRC32_data,cmd_hdr->cmd.fir_crc_data.firmware_length);
				check_crc = crc32(0xffffffff, (const uint8_t *)(QSPI0_DAC_ADDRESS + app_otas_get_storage_address()), cmd_hdr->cmd.fir_crc_data.firmware_length);
				LOG_INFO(app_tag,"check_crc = 0x%x  rec_crc = 0x%x\r\n",check_crc,cmd_hdr->cmd.fir_crc_data.CRC32_data);
				rsp_hdr->rsp.firmware_check.CRC32_data = check_crc;
                if(check_crc == cmd_hdr->cmd.fir_crc_data.CRC32_data ){
#endif      
                app_otas_erase(B_ZONE_INFO_OFFSET);
                app_otas_save_data(B_ZONE_INFO_OFFSET,(uint8_t *)&image_info_tmp,sizeof(struct image_info_t));
/*
                co_printf("image_storage_offset:0x%x,image_length:0x%x\r\n\r\n",image_info_tmp.image_storage_offset,image_info_tmp.image_length);
                uint32_t crc = crc32(0xffffffff, (const uint8_t *)(QSPI0_DAC_ADDRESS + B_ZONE_INFO_OFFSET),
                        (uint32_t)&(((struct jump_table_t *)0)->checkword));
                co_printf("check1,crc:0x%x,jump_table_crc:0x%x\r\n\r\n",crc,image_info_tmp.crc.jump_table_crc);
                crc = crc32(0xffffffff, (const uint8_t *)(QSPI0_DAC_ADDRESS + image_offset), image_length);
                co_printf("check2,crc:0x%x,image_crc:0x%x\r\n\r\n",crc,image_info_tmp.crc.image_crc);
                show_reg((uint8_t *)(QSPI0_DAC_ADDRESS + B_ZONE_INFO_OFFSET),80,1);
*/
#ifdef OTA_CRC_CHECK    
                }
                else{
					rsp_hdr->result = OTA_RSP_ERROR;
					usb_hid_send_custom_report1(req->buffer);
                    co_printf("crc32 check fail\r\n\r\n");
                    os_free(req);
                    ota_stop(OTA_CHECK_FAIL);
					co_delay_100us(100);
                    platform_reset(0);
                }
#endif  
            }
			usb_hid_send_custom_report1(req->buffer);
            app_set_ota_state(0);
            //uart_finish_transfers(UART1_BASE);
			co_delay_100us(100);
            platform_reset(0);
            break;
        default:
            rsp_hdr->result = OTA_RSP_UNKNOWN_CMD;
            break;
    } 
    usb_hid_send_custom_report1(req->buffer);
	ota_recover_flash_pin();
    os_free(req);
}