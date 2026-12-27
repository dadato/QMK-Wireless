/* 兼容转发：协议码表已拆分。
 * 帧格式见 src/proto/wb_frame.h，命令字见模组层（当前 FR2012）。
 * 仅为仍在直接使用 WB_CMD_* 的旧键盘保留此头。
 */
#pragma once
#include "src/proto/wb_frame.h"
#include "src/core/wb_types.h"
#include "src/module/fr2012/wb_fr2012.h"
