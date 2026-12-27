/* 板级绑定：应用层在运行时注入配置，旧键盘仍可直接定义 const 全局。
 *
 * 未定义板级全局时的弱默认只在 ARM ELF 上提供（arm-none-eabi 正确处理
 * 弱数据符号覆盖）；PE 链接器对弱数据重定位有缺陷，主机测试由桩文件
 * 提供强定义，保持“板级全局优先”的旧行为。
 */
#include "wb_board.h"

#if defined(__arm__) || defined(__thumb__) || defined(__aarch64__)
__attribute__((weak)) const wb_board_config_t wb_board_config = {0};
__attribute__((weak)) const wb_board_ops_t wb_board_ops = {0};
#endif

static const wb_board_config_t *s_bound_cfg;
static const wb_board_ops_t *s_bound_ops;

void wb_board_bind(const wb_board_config_t *cfg, const wb_board_ops_t *ops) {
    s_bound_cfg = cfg;
    s_bound_ops = ops;
}

const wb_board_config_t *wb_board_get_config(void) {
    return s_bound_cfg ? s_bound_cfg : &wb_board_config;
}

const wb_board_ops_t *wb_board_get_ops(void) {
    return s_bound_ops ? s_bound_ops : &wb_board_ops;
}
