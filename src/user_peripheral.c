/**
 ****************************************************************************************
 *
 * @file user_peripheral.c
 *
 * @brief 外设项目源代码文件，主要实现BLE外设功能、时钟管理、EPD屏幕显示及OTP数据读取等功能
 *
 * Copyright (C) 2015-2023 Renesas Electronics Corporation and/or its affiliates.
 * All rights reserved. Confidential Information.
 *
 *
 ****************************************************************************************
 */

/**
 ****************************************************************************************
 * @addtogroup APP
 * @{
 ****************************************************************************************
 */

/*
 * 包含头文件
 ****************************************************************************************
 */

#include <string.h>
#include "rwip_config.h"             // 软件配置
#include "gattc_task.h"              // GATT客户端任务相关定义
#include "gap.h"                     // GAP层相关定义
#include "app_easy_timer.h"          // 应用层定时器功能
#include "user_peripheral.h"         // 本文件接口声明
#include "user_custs1_impl.h"        // 自定义服务1实现
#include "user_custs1_def.h"         // 自定义服务1定义
#include "co_bt.h"                   // 蓝牙协议协议相关定义
#include "lld_evt.h"                 // BLE 625us 硬件时隙计数器
#include "hw_otpc.h"                 // OTP控制器硬件接口

#include "epd.h"                     // EPD电子纸屏幕驱动

/*
 * 类型定义
 ****************************************************************************************
 */


/*
 * 全局变量定义
 ****************************************************************************************
 */

int app_connection_idx                          __SECTION_ZERO("retention_mem_area0"); // 连接索引，使用 retention 内存区域保存
timer_hnd app_clock_timer_used                  __SECTION_ZERO("retention_mem_area0"); // 时钟定时器句柄，retention内存保存
timer_hnd app_param_update_request_timer_used   __SECTION_ZERO("retention_mem_area0"); // 参数更新请求定时器句柄，retention内存保存
static timer_hnd bt_redraw_timer_used           __SECTION_ZERO("retention_mem_area0");

int adv_state = 0;                          // 广播状态：0-未广播，1-正在广播
static uint8_t adv_fast_burst = 1;          // 1: fast 250ms burst (20s), 0: steady eco beacon
static int otp_btaddr[2];                      // 从OTP读取的蓝牙地址
static int otp_boot;                           // 从OTP读取的启动相关数据
static char adv_name[20];                      // 广播名称缓冲区
char *bt_id = adv_name+12;                     // 蓝牙ID在广播名称中的起始位置
int clock_interval;                            // 时钟更新间隔（秒）
int clock_fixup_value;                         // 时钟修正值 (1/4096 of 10ms per minute)
int clock_fixup_count;                         // 时钟修正计数器 (1/4096 of 625us slot)
static int first_timer_trigger = 0;            // 标志：是否为第一次定时器触发（用于整分钟对齐）
static int first_update_seconds = 0;           // 第一次触发时需要更新的秒数
static uint32_t clock_last_slots               __SECTION_ZERO("retention_mem_area0");
static uint32_t clock_target_slots             __SECTION_ZERO("retention_mem_area0");
static uint8_t  clock_slots_valid              __SECTION_ZERO("retention_mem_area0");

#define BLE_SLOTS_MASK      0x07FFFFFFUL
#define BLE_SLOTS_HALF      0x04000000UL
#define BLE_SLOTS_PER_SEC   1600UL
#define BLE_SLOTS_PER_MIN   96000UL

// EPD版本信息（used/volatile确保不被链接器--gc-sections裁剪，用于OTA/WEB版本检测）
const volatile u32 epd_version[3] __attribute__((used)) = {0xF9A51379, ~0xF9A51379, EPD_VERSION};

extern int year,month,hour,minute; // 当前时间变量
extern int second; // 当前秒数，用于计算到整分钟的剩余时间

/*
 * 函数定义
 ****************************************************************************************
*/


/**
 ****************************************************************************************
 * @brief 在GAPM_START_ADVERTISE_CMD参数结构的广播或扫描响应数据中添加AD结构
 * @param[in] cmd               GAPM_START_ADVERTISE_CMD参数结构
 * @param[in] ad_struct_data    AD结构数据缓冲区
 * @param[in] ad_struct_len     AD结构长度
 * @param[in] adv_connectable   是否为可连接广播事件，控制广播数据最大长度（可连接时28字节，否则31字节）
 ****************************************************************************************
 */
static void app_add_ad_struct(struct gapm_start_advertise_cmd *cmd, void *ad_struct_data, uint8_t ad_struct_len, uint8_t adv_connectable)
{
    // 根据是否可连接确定广播数据最大长度
    uint8_t adv_data_max_size = (adv_connectable) ? (ADV_DATA_LEN - 3) : (ADV_DATA_LEN);

    // 优先添加到广播数据
    if ((adv_data_max_size - cmd->info.host.adv_data_len) >= ad_struct_len)
    {
        memcpy(&cmd->info.host.adv_data[cmd->info.host.adv_data_len], ad_struct_data, ad_struct_len);
        cmd->info.host.adv_data_len += ad_struct_len;
    }
    // 广播数据空间不足时添加到扫描响应数据
    else if ((SCAN_RSP_DATA_LEN - cmd->info.host.scan_rsp_data_len) >= ad_struct_len)
    {
        memcpy(&cmd->info.host.scan_rsp_data[cmd->info.host.scan_rsp_data_len], ad_struct_data, ad_struct_len);
        cmd->info.host.scan_rsp_data_len += ad_struct_len;
    }
    // 空间不足时触发断言警告
    else
    {
        ASSERT_WARNING(0);
    }
}


/**
 ****************************************************************************************
 * @brief 参数更新请求定时器回调函数
 *        当定时器超时，发起连接参数更新请求
 ****************************************************************************************
*/
static void param_update_request_timer_cb()
{
    app_easy_gap_param_update_start(app_connection_idx);  // 发起参数更新
    app_param_update_request_timer_used = EASY_TIMER_INVALID_TIMER;  // 重置定时器句柄
}


/**
 ****************************************************************************************
 * @brief 读取OTP（一次性可编程）存储器中的值
 *        主要读取蓝牙地址和启动信息，并生成广播名称
 ****************************************************************************************
 */
static void read_otp_value(void)
{
	hw_otpc_init();               // 初始化OTP控制器
	hw_otpc_manual_read_on(false); // 关闭手动读取模式
	
	// 从OTP特定地址读取数据
	otp_boot = *(u32*)(0x07f8fe00);    // 读取启动相关数据
	otp_btaddr[0] = *(u32*)(0x07f8ffa8); // 读取蓝牙地址低32位
	otp_btaddr[1] = *(u32*)(0x07f8ffac); // 读取蓝牙地址高32位
	
	hw_otpc_disable();            // 禁用OTP控制器

	// 处理蓝牙地址，生成设备唯一标识
	u32 ba0 = otp_btaddr[0];
	u32 ba1 = otp_btaddr[1];

	ba1 = (ba1<<8)|(ba0>>24);
	ba0 &= 0x00ffffff;
	ba0 ^= ba1;

	// 生成广播名称（格式：DLG-CLOCK-XXYYZZ，XXYYZZ为蓝牙地址后三段）
	u8 *ba = (u8*)&ba0;
	mini_sprintf(adv_name+2, "DLG-CLOCK-%02x%02x%02x", ba[2], ba[1], ba[0]);
	int name_len = strlen(adv_name+2);
	
	// 如果设备名称未设置，则使用生成的名称
	if(device_info.dev_name.length==0){
		device_info.dev_name.length = name_len;
		memcpy(device_info.dev_name.name, adv_name+2, name_len);
	}

	// 构造AD结构：第一个字节为长度，第二个字节为AD类型（完整名称）
	adv_name[0] = name_len+1;
	adv_name[1] = GAP_AD_TYPE_COMPLETE_NAME;
}

// 外部声明的区域表基地址（用于内存相关操作）
extern int Region$$Table$$Base;

/**
 ****************************************************************************************
 * @brief 应用初始化函数
 *        初始化OTP数据、定时器、屏幕、蓝牙等模块
 ****************************************************************************************
 */
void user_app_init(void)
{
	read_otp_value();  // 读取OTP数据，初始化广播名称

	printk("\n\nuser_app_init! %s %08x\n", __TIME__, epd_version[2]);
    app_param_update_request_timer_used = EASY_TIMER_INVALID_TIMER;  // 初始化参数更新定时器
	app_clock_timer_used = EASY_TIMER_INVALID_TIMER;                 // 初始化时钟定时器
	bt_redraw_timer_used = EASY_TIMER_INVALID_TIMER;

	clock_interval = 60; // 时钟更新间隔设置为60秒
	clock_fixup_value = 0; // 初始化时钟修正值
	clock_fixup_count = 0; // 初始化时钟修正计数器

	first_timer_trigger = 0; // 初始化第一次触发标志

	adv_state = 0; // 初始化为未广播状态
	adv_fast_burst = 1; // Fast discovery burst right after boot
	fspi_config(0x00030605); // 配置FSPI接口

	selflash(otp_boot); // 根据OTP启动数据执行自闪存操作
	clock_nv_load(); // 恢复掉电前保存的时间与表盘设置

	// 初始化EPD屏幕（2.13黑白屏，6个测试点）
	epd_hw_init(0x23200700, 0x05210006, detect_w, detect_h, detect_mode | ROTATE_3);
	if(epd_detect()==0){  // 如果检测不到屏幕，尝试另一种配置（5个测试点）
		epd_hw_init(0x23111000, 0x07210120, detect_w, detect_h, detect_mode | ROTATE_3);
		epd_detect();
	}
	if(!(scr_mode&EPD_BWR)){
		// Reuse unused red plane buffer to track the previous BW frame for 0x26 RAM updates.
		memset(fb_rr, 0xff, fb_bytes);
	}

	app_connection_idx = -1; // 初始化连接索引为无效值
    default_app_on_init();   // 执行默认应用初始化
}


/**
 ****************************************************************************************
 * @brief 时钟快慢修正函数
 * @param[in] diff_sec  自上次对时后的误差秒数（正数表示快了，负数表示慢了）
 * @param[in] minutes   自上次对时后经过的分钟数
 * @note 计算并累积时钟修正值，用于调整定时器间隔，补偿时钟误差
 ****************************************************************************************
 */
void clock_fixup_set(int diff_sec, int minutes)
{
	if(minutes <= 0)
		return;
	// 计算新的修正值（基于4096精度的10ms/分计算，使用64位防溢出）
	int new_fixup_value = (int)(((int64_t)diff_sec * 100LL * 4096LL) / (int64_t)minutes);
	clock_fixup_value += new_fixup_value; // 累积修正值
}


/**
 ****************************************************************************************
 * @brief 应用时钟修正值（625us BLE slot 精度，比10ms精确16倍）
 * @return 本次需要调整的 BLE slot 数 (1 slot = 625us)
 ****************************************************************************************
 */
static int clock_fixup_slots(void)
{
	int value;

	clock_fixup_count += clock_fixup_value * 16; // 10ms = 16 BLE slots

	value = clock_fixup_count >> 12; // 除以4096得到整slot调整量
	clock_fixup_count &= 0xfff;      // 保留低12位作为亚slot余数

	return value;
}

int clock_live_second(void)
{
	if(!clock_slots_valid)
		return second;
	uint32_t now_slots = lld_evt_time_get();
	uint32_t elapsed = (now_slots - clock_last_slots) & BLE_SLOTS_MASK;
	if(elapsed >= BLE_SLOTS_HALF)
		return second;
	int live = second + (int)(elapsed / BLE_SLOTS_PER_SEC);
	if(live > 59)
		live = 59;
	return live;
}

extern int adcval;  // ADC电压值变量
/**
 ****************************************************************************************
 * @brief 应用时钟定时器回调函数
 *        锚定 lld_evt_time_get() 625us 硬件时隙网格，彻底消除唤醒延迟累积误差
 ****************************************************************************************
 */
static void app_clock_timer_cb(void)
{
	uint32_t now_slots = lld_evt_time_get();
	int update_seconds;
	int stat;
	int flags;

	if(first_timer_trigger) {
		first_timer_trigger = 0;
		update_seconds = first_update_seconds;
		printk("First trigger: second=%d, update_seconds=%d\n", second, update_seconds);
	} else {
		update_seconds = clock_interval;
	}

	// 更新时钟并打印
	stat = clock_update(update_seconds);

	// 推进硬件锚点到下一个整分钟（含625us精度晶振修正），并自动补齐可能跳过的分钟
	if(!clock_slots_valid) {
		clock_last_slots = now_slots;
		clock_target_slots = (now_slots + (uint32_t)clock_interval * BLE_SLOTS_PER_SEC) & BLE_SLOTS_MASK;
		clock_slots_valid = 1;
	} else {
		int adj_slots = clock_fixup_slots();
		int32_t step = (int32_t)clock_interval * (int32_t)BLE_SLOTS_PER_SEC + adj_slots;
		if(step < (int32_t)BLE_SLOTS_PER_SEC)
			step = (int32_t)BLE_SLOTS_PER_SEC;
		clock_last_slots = clock_target_slots;
		clock_target_slots = (clock_target_slots + (uint32_t)step) & BLE_SLOTS_MASK;

		int guard = 0;
		while((((now_slots - clock_target_slots) & BLE_SLOTS_MASK) < BLE_SLOTS_HALF) && guard < 10) {
			int s2 = clock_update(clock_interval);
			if(s2 > stat) stat = s2;
			adj_slots = clock_fixup_slots();
			step = (int32_t)clock_interval * (int32_t)BLE_SLOTS_PER_SEC + adj_slots;
			if(step < (int32_t)BLE_SLOTS_PER_SEC)
				step = (int32_t)BLE_SLOTS_PER_SEC;
			clock_last_slots = clock_target_slots;
			clock_target_slots = (clock_target_slots + (uint32_t)step) & BLE_SLOTS_MASK;
			guard++;
		}
	}

	// 计算距下一个精确锚点的剩余10ms tick（自动抵消本次唤醒/调度延迟）
	uint32_t rem_slots = (clock_target_slots - now_slots) & BLE_SLOTS_MASK;
	uint32_t delay_10ms = (rem_slots + 8UL) >> 4;
	if(delay_10ms < 1UL)
		delay_10ms = 1UL;
	if(delay_10ms > 6500UL)
		delay_10ms = (uint32_t)clock_interval * 100UL;
	app_clock_timer_used = app_easy_timer(delay_10ms, app_clock_timer_cb);

	clock_print();

	// 如果已连接，则推送时钟数据
	if(app_connection_idx!=-1){
		clock_push();
	}

	// Refresh battery voltage every 10 minutes
	if(stat>=2){
		adc1_update();
	}

	// Persist time & settings hourly (BLE commands save immediately) to protect flash & power
	if(stat>=3){
		clock_nv_save();
	}

	// Keep BLE discoverable even during quiet hours or image transfer.
	if(app_connection_idx==-1 && !adv_state)
		user_app_adv_start();

	// 正在接收图片时不要重绘，避免破坏传输缓冲区（超时后自动恢复）
	if(clock_img_rx){
		clock_img_rx -= 1;
		return;
	}

	// 睡眠时段内暂停屏幕刷新（时间仍在后台更新）
	if(clock_quiet() || anim_active)
		return;

	// Keep minute updates flicker-free; fast-clean hourly and full-clean every 4h or new day.
	if(stat>=4 || (stat>=3 && (hour%4)==0)){
		flags = DRAW_BT | UPDATE_FULL;
	}else if(stat>=3){
		flags = DRAW_BT | UPDATE_FAST;
	}else{
		flags = DRAW_BT | UPDATE_FLY;
	}

	clock_draw(flags);
}


/**
 ****************************************************************************************
 * @brief 重启应用时钟定时器
 *        计算到下一个整分钟的剩余秒数，设置定时器使其在整分钟时触发
 ****************************************************************************************
 */
void app_clock_timer_restart(void)
{
	app_easy_timer_cancel(app_clock_timer_used); // 取消当前定时器
	
	// 计算到下一个整分钟的剩余秒数
	int remaining_seconds = (second == 0) ? 60 : (60 - second);
	
	// 保存第一次触发时需要更新的秒数（使时钟进位到整分钟）
	first_update_seconds = remaining_seconds;
	
	// 标记为第一次触发，用于在回调中正确处理时钟更新
	first_timer_trigger = 1;

	// 记录当前625us硬件时隙锚点，确保后续整分钟零累积漂移
	uint32_t now_slots = lld_evt_time_get();
	clock_last_slots = now_slots;
	clock_target_slots = (now_slots + (uint32_t)remaining_seconds * BLE_SLOTS_PER_SEC) & BLE_SLOTS_MASK;
	clock_slots_valid = 1;
	
	// 第一次在整分钟触发，之后每60秒触发一次
	app_clock_timer_used = app_easy_timer((uint32_t)remaining_seconds * 100UL, app_clock_timer_cb);
}

void app_clock_reset_state(void)
{
	clock_interval = 60;
	clock_fixup_value = 0;
	clock_fixup_count = 0;
	app_clock_timer_restart();
}


/**
 ****************************************************************************************
 * @brief 数据库初始化完成回调函数
 *        当GATT数据库初始化完成后调用，初始化ADC、显示时钟并启动广播
 ****************************************************************************************
 */
void user_app_on_db_init_complete( void )
{
	printk("\nuser_app_on_db_init_complete!\n");

	// 更新ADC值并打印电压
	int adcval = adc1_update();
	printk("Voltage: %d\n", adcval);

	// 打印并推送时钟数据
	clock_print();
	clock_push();

	// 绘制时钟（带蓝牙图标+全量更新）并启动广播
	clock_draw(DRAW_BT|UPDATE_FULL);
	user_app_adv_start();

	// 启动时钟定时器，对齐到整分钟
	app_clock_timer_restart();
}


/**
 ****************************************************************************************
 * @brief 启动应用广播
 *        构造广播数据（包含设备名称和EPD版本），并启动带超时的无向广播
 ****************************************************************************************
 */
void user_app_adv_start(void)
{
	u8 vbuf[4]; // 版本信息AD结构缓冲区

	// Guard against starting advertising while already advertising or connected.
	if(adv_state || app_connection_idx!=-1)
		return;
	adv_state = 1; // 标记为正在广播

    // 获取广播命令结构
	struct gapm_start_advertise_cmd* cmd = app_easy_gap_undirected_advertise_get_active();
	if(adv_fast_burst){
		cmd->intv_min = MS_TO_BLESLOTS(250);
		cmd->intv_max = MS_TO_BLESLOTS(250);
	}else{
		uint16_t eco_intv = clock_quiet() ? MS_TO_BLESLOTS(4000) : MS_TO_BLESLOTS(2500);
		cmd->intv_min = eco_intv;
		cmd->intv_max = eco_intv;
	}

	// 添加设备名称AD结构
	app_add_ad_struct(cmd, adv_name, adv_name[0]+1, 1);

	// 构造版本信息AD结构（长度+类型+版本号低两位）
	vbuf[0] = 0x03;
	vbuf[1] = GAP_AD_TYPE_MANU_SPECIFIC_DATA;
	vbuf[2] = EPD_VERSION&0xff;
	vbuf[3] = (EPD_VERSION>>8)&0xff;
	app_add_ad_struct(cmd, vbuf, vbuf[0]+1, 1);

	if(adv_fast_burst){
		// Fast 250ms burst for 20s after boot/disconnect for instant discovery.
		app_easy_gap_undirected_advertise_with_timeout_start(MS_TO_TIMERUNITS(20000), NULL);
	}else{
		// Continuous eco beacon (1.02s day / 1.52s quiet): low power and never goes deaf.
		app_easy_gap_undirected_advertise_start();
	}
	printk("\nuser_app_adv_start! %s\n", adv_name+2);
}


/**
 ****************************************************************************************
 * @brief 连接事件回调函数
 *        当收到连接请求时调用，更新连接索引，检查连接参数并在需要时请求参数更新
 * @param[in] connection_idx 连接索引
 * @param[in] param          连接请求参数
 ****************************************************************************************
 */
static void bt_redraw_timer_cb(void)
{
	bt_redraw_timer_used = EASY_TIMER_INVALID_TIMER;
	if(app_connection_idx == -1)
		user_app_adv_start();
	if(!clock_quiet() && !anim_active && !clock_img_rx)
		clock_draw(DRAW_BT|UPDATE_FLY);
}

static void bt_schedule_redraw(int delay_10ms)
{
	if(bt_redraw_timer_used != EASY_TIMER_INVALID_TIMER)
		app_easy_timer_cancel(bt_redraw_timer_used);
	bt_redraw_timer_used = app_easy_timer(delay_10ms, bt_redraw_timer_cb);
}

void user_app_connection(uint8_t connection_idx, struct gapc_connection_req_ind const *param)
{
	printk("user_app_connection: %d\n", connection_idx);

    // 检查连接是否有效
    if (app_env[connection_idx].conidx != GAP_INVALID_CONIDX)
    {
        app_easy_gap_advertise_with_timeout_stop();
        app_connection_idx = connection_idx; // 更新连接索引
        adv_state = 0; // Connected stops undirected advertising in controller
        adv_fast_burst = 0;

		// 打印连接参数
		printk("  interval: %d\n", param->con_interval);
		printk("  latency : %d\n", param->con_latency);
		printk("  sup_to  : %d\n", param->sup_to);
        
        // 检查连接参数是否符合预期，不符合则调度参数更新请求
        if ((param->con_interval < user_connection_param_conf.intv_min) ||
            (param->con_interval > user_connection_param_conf.intv_max) ||
            (param->con_latency != user_connection_param_conf.latency) ||
            (param->sup_to != user_connection_param_conf.time_out))
        {
            app_param_update_request_timer_used = app_easy_timer(APP_PARAM_UPDATE_REQUEST_TO, param_update_request_timer_cb);
        }
		
		// Push clock data; defer EPD redraw until BLE link handshake completes
		clock_push();
		bt_schedule_redraw(35);
    } else {
		adv_state = 0; // 连接无效时，标记为未广播
    }

    // 执行默认连接处理
    default_app_on_connection(connection_idx, param);
}

/**
 ****************************************************************************************
 * @brief 无向广播完成回调函数
 *        当广播超时或异常结束时调用，更新广播状态并刷新屏幕
 * @param[in] status 广播结束状态码
 ****************************************************************************************
 */
void user_app_adv_undirect_complete(uint8_t status)
{
	printk("user_app_adv_undirect_complete: %02x\n", status);
	adv_state = 0;
	if(app_connection_idx == -1 && status == GAP_ERR_CANCELED){
		adv_fast_burst = 0;
		user_app_adv_start();
	}
}


/**
 ****************************************************************************************
 * @brief 断开连接回调函数
 *        当连接断开时调用，清理定时器，更新连接状态，并根据断开原因决定是否重启广播
 * @param[in] param 断开连接参数（包含断开原因）
 ****************************************************************************************
 */
void user_app_disconnect(struct gapc_disconnect_ind const *param)
{
	printk("user_app_disconnect! reason=%02x\n", param->reason);

    // 取消参数更新请求定时器
    if (app_param_update_request_timer_used != EASY_TIMER_INVALID_TIMER)
    {
        app_easy_timer_cancel(app_param_update_request_timer_used);
        app_param_update_request_timer_used = EASY_TIMER_INVALID_TIMER;
    }

	app_easy_gap_advertise_with_timeout_stop();
	app_connection_idx = -1; // 重置连接索引为无效值
	adv_state = 0; // 标记为未广播
	adv_fast_burst = 1; // Fast 250ms burst after disconnect for quick reconnect
	clock_img_rx = 0; // 放弃未完成的图片传输
	if(ota_state){
		ota_state = 0; // Ensure failed/aborted OTA unlocks screen updates on disconnect
		fspi_exit();
	}
	if(anim_active)
		anim_stop(0); // 断开时退出动画流模式并恢复屏幕休眠

	// Defer advertising restart + EPD redraw slightly so link teardown finishes cleanly
	bt_schedule_redraw(15);

}


/**
 ****************************************************************************************
 * @brief 未处理消息的捕获处理函数
 *        处理各类未被默认处理的消息，包括特征值读写、参数更新、MTU变更等事件
 * @param[in] msgid   消息ID
 * @param[in] param   消息参数
 * @param[in] dest_id 目标任务ID
 * @param[in] src_id  源任务ID
 ****************************************************************************************
 */
void user_catch_rest_hndl(ke_msg_id_t const msgid,
                          void const *param,
                          ke_task_id_t const dest_id,
                          ke_task_id_t const src_id)
{
    switch(msgid)
    {
        // 特征值写入通知（值已写入数据库）
        case CUSTS1_VAL_WRITE_IND:
        {
            struct custs1_val_write_ind const *msg_param = (struct custs1_val_write_ind const *)(param);

            // 根据句柄分发到对应的处理函数
            switch (msg_param->handle)
            {
                case SVC1_IDX_CONTROL_POINT_VAL:
                    user_svc1_ctrl_wr_ind_handler(msgid, msg_param, dest_id, src_id);
                    break;

                case SVC1_IDX_LONG_VALUE_VAL:
                    user_svc1_long_val_wr_ind_handler(msgid, msg_param, dest_id, src_id);
                    break;

                default:
                    break;
            }
        } break;

        // Notification确认（请求已发出）
        case CUSTS1_VAL_NTF_CFM:
        {
        } break;

        // Indication确认（请求已发出）
        case CUSTS1_VAL_IND_CFM:
        {
        } break;

        // 读ATT_INFO请求（需要返回数据）
        case CUSTS1_ATT_INFO_REQ:
        {
            struct custs1_att_info_req const *msg_param = (struct custs1_att_info_req const *)param;

            // 根据属性索引分发处理
            switch (msg_param->att_idx)
            {
                case SVC1_IDX_LONG_VALUE_VAL:
                    user_svc1_long_val_att_info_req_handler(msgid, msg_param, dest_id, src_id);
                    break;

                default:
                    user_svc1_rest_att_info_req_handler(msgid, msg_param, dest_id, src_id);
                    break;
             }
        } break;

        // 连接参数更新通知
        case GAPC_PARAM_UPDATED_IND:
        {
            struct gapc_param_updated_ind const *msg_param = (struct gapc_param_updated_ind const *)(param);
			printk("GAPC_PARAM_UPDATED_IND!\n");
			// 打印更新后的参数
			printk("  interval: %d\n", msg_param->con_interval);
			printk("  latency : %d\n", msg_param->con_latency);
			printk("  sup_to  : %d\n", msg_param->sup_to);

            // 检查更新后的参数是否符合预期
            if ((msg_param->con_interval >= user_connection_param_conf.intv_min) &&
                (msg_param->con_interval <= user_connection_param_conf.intv_max) &&
                (msg_param->con_latency == user_connection_param_conf.latency) &&
                (msg_param->sup_to == user_connection_param_conf.time_out))
            {
				printk("  match!\n");
            }
        } break;

        // 特征值读取请求
        case CUSTS1_VALUE_REQ_IND:
        {
			printk("CUSTS1_VALUE_REQ_IND!\n");
            struct custs1_value_req_ind const *msg_param = (struct custs1_value_req_ind const *) param;

            // 处理未定义的读取请求，返回错误
            switch (msg_param->att_idx)
            {
                default:
                {
                    struct custs1_value_req_rsp *rsp = KE_MSG_ALLOC(CUSTS1_VALUE_REQ_RSP,
                                                                    src_id,
                                                                    dest_id,
                                                                    custs1_value_req_rsp);

                    rsp->conidx  = app_env[msg_param->conidx].conidx;
                    rsp->att_idx = msg_param->att_idx;
                    rsp->length = 0;
                    rsp->status  = ATT_ERR_APP_ERROR;
                    KE_MSG_SEND(rsp);
                } break;
             }
        } break;

        // GATT事件请求指示（确认未处理的指示以避免超时）
        case GATTC_EVENT_REQ_IND:
        {
            struct gattc_event_ind const *ind = (struct gattc_event_ind const *) param;
            struct gattc_event_cfm *cfm = KE_MSG_ALLOC(GATTC_EVENT_CFM, src_id, dest_id, gattc_event_cfm);
            cfm->handle = ind->handle;
            KE_MSG_SEND(cfm);
        } break;
		
		// MTU（最大传输单元）变更指示
		case GATTC_MTU_CHANGED_IND:
		{
			struct gattc_mtu_changed_ind *ind = (struct gattc_mtu_changed_ind *) param;
			printk("GATTC_MTU_CHANGED_IND: %d\n", ind->mtu);
		} break;

        // 未处理的消息
        default:
		{
			printk("Unhandled msgid=%08x\n", msgid);
		} break;
    }
}

/// @} APP