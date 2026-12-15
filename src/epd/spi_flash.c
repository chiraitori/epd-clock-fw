
#include "epd.h"




static int spio_clk;
static int spio_cs;
static int spio_di;
static int spio_do;

/******************************************************************************/


#define FSPI_CS(n)  gpio_set(spio_cs,  (n));
#define FSPI_CK(n)  gpio_set(spio_clk, (n));
#define FSPI_SI(n)  gpio_set(spio_di,  (n));
#define FSPI_SO()   gpio_get(spio_do);

#define FSPI_DELAY     10

void fspi_delay(void)
{
	int i;

	for(i=0; i<FSPI_DELAY; i++){
		__asm("nop");
	}
}


int fspi_trans(int byte)
{
	int i, data;

	data = 0;
	for(i=0; i<8; i++){
		FSPI_SI(byte&0x80);
		FSPI_CK(0);
		fspi_delay();

		data <<= 1;
		data |= FSPI_SO();

		FSPI_CK(1);
		fspi_delay();
		byte <<= 1;
	}

	return data;
}


int fspi_config(u32 gpio_word)
{
	spio_clk = (gpio_word>>24)&0xff;
	spio_cs  = (gpio_word>>16)&0xff;
	spio_di  = (gpio_word>> 8)&0xff;
	spio_do  = (gpio_word>> 0)&0xff;

	return 0;
}


int fspi_init(void)
{
	gpio_config(spio_clk, 0x0300, 0);
	gpio_config(spio_cs,  0x0300, 1);
	gpio_config(spio_di,  0x0300, 1);
	gpio_config(spio_do,  0x0100, 1);

	FSPI_CS(0);
	fspi_delay();
	fspi_trans(0xab);
	FSPI_CS(1);

	return 0;
}


int fspi_exit(void)
{
	gpio_config(spio_cs,  0x0300, 1);
	gpio_config(spio_clk, 0x0300, 0);
	gpio_config(spio_do,  0x0300, 0);
	gpio_config(spio_di,  0x0100, 0);
	return 0;
}


/******************************************************************************/
/* SPI flash                                                                  */
/******************************************************************************/ 

int sf_readid(void)
{
	FSPI_CS(0);
	fspi_delay();

	fspi_trans(0x90);
	fspi_trans(0x00);
	fspi_trans(0x00);
	fspi_trans(0x00);

	int mid = fspi_trans(0);
	int pid = fspi_trans(0);
	FSPI_CS(1);
	fspi_delay();

	return (mid<<8)|pid;
}

int sf_status(int id)
{
	int status;
	int cmd = (id)? 0x35 : 0x05;

	FSPI_CS(0);
	fspi_delay();
	fspi_trans(cmd);
	status = fspi_trans(0);
	FSPI_CS(1);
	fspi_delay();

	return status&0xff;
}

int sf_wstat(int id, int stat)
{
	int cmd = (id)? 0x31 : 0x01;

	// status write enable
	FSPI_CS(0);
	fspi_delay();
	fspi_trans(0x50);
	FSPI_CS(1);
	fspi_delay();

	FSPI_CS(0);
	fspi_delay();
	fspi_trans(cmd);
	fspi_trans(stat);
	FSPI_CS(1);
	fspi_delay();

	return 0;
}

int sf_wen(int en)
{
	FSPI_CS(0);
	fspi_delay();
	if(en)
		fspi_trans(0x06);
	else
		fspi_trans(0x04);
	FSPI_CS(1);
	fspi_delay();

	return 0;
}

int sf_wait(void)
{
	int status;

	while(1){
		status = sf_status(0);
		if((status&1)==0)
			break;
		fspi_delay();
	}

	status |= sf_status(1)<<8;
	return status;
}


int sf_sector_erase(int cmd, int addr, int wait)
{
	sf_wen(1);

	FSPI_CS(0);
	fspi_delay();
	fspi_trans(cmd);
	fspi_trans((addr>>16)&0xff);
	fspi_trans((addr>> 8)&0xff);
	fspi_trans((addr>> 0)&0xff);
	FSPI_CS(1);
	fspi_delay();

	if(wait){
		int status = sf_wait();
		return status;
	}else{
		return 0;
	}
}

int sf_erase(int addr, int size, int wait)
{
	int status;

	while(size>0){
		if((addr%0x8000)==0 && size>=0x8000){
			status = sf_sector_erase(ERASE_32K, addr, wait);
			printk("sf_erase: %08x 32K  stat=%04x\n", addr, status);
			addr += 0x8000;
			size -= 0x8000;
		}else
		{
			status = sf_sector_erase(ERASE_4K,  addr, wait);
			printk("sf_erase: %08x  4K  stat=%04x\n", addr, status);
			addr += 0x1000;
			size -= 0x1000;
		}
	}

	return 0;
}


int sf_page_write(int addr, u8 *buf, int size)
{
	int i;

	sf_wen(1);

	FSPI_CS(0);
	fspi_delay();

	fspi_trans(0x02);
	fspi_trans((addr>>16)&0xff);
	fspi_trans((addr>> 8)&0xff);
	fspi_trans((addr>> 0)&0xff);

	for(i=0; i<size; i++){
		fspi_trans(buf[i]);
	}

	FSPI_CS(1);
	fspi_delay();
	return 0;
}


int sf_read(int addr, int len, u8 *buf)
{
	int i;

	FSPI_CS(0);
	fspi_delay();

	fspi_trans(0x0b);
	fspi_trans((addr>>16)&0xff);
	fspi_trans((addr>> 8)&0xff);
	fspi_trans((addr>> 0)&0xff);

	fspi_trans(0);
	for(i=0; i<len; i++){
		buf[i] = fspi_trans(0);
	}

	FSPI_CS(1);
	fspi_delay();

	return len;
}

/******************************************************************************/


uint32_t crc32(uint32_t crc, const void *buf, size_t size)
{
    const uint8_t *p = buf;

    crc = ~crc;
    while (size--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc & 1) ? ((crc >> 1) ^ 0xedb88320u) : (crc >> 1);
    }
    return ~crc;
}


/******************************************************************************/

#ifdef __CC_ARM
extern int Region$$Table$$Base;
#endif
void sf_dumpp(int addr, int size);

int selflash(int otp_boot)
{
	u8 pbuf[256];
	u32 *p32 = (u32*)pbuf;
	int image_addr[2];
	int image_flag[2];

	fspi_init();
	int id = sf_readid();
	printk("Flash  ID: %08x\n", id);

	sf_read(0x39000, 16, pbuf);
	printk("39000: ");
	for(int i=0; i<16; i++){
		printk(" %02x", pbuf[i]);
	}
	printk("\n");
	printk("EPD Type: %02x\n", pbuf[0]);
	if(pbuf[1]==0x01){
		printk("EPD Gpio: %02x %02x %02x %02x %02x %02x %02x %02x\n",
			pbuf[8], pbuf[9], pbuf[10], pbuf[11], pbuf[12], pbuf[13], pbuf[14], pbuf[15]);
	}

	sf_read(0x3a000, 16, pbuf);
	printk("3a000: ");
	for(int i=0; i<16; i++){
		printk(" %02x", pbuf[i]);
	}
	printk("\n");

	int xres = *(u16*)(pbuf+10);
	int yres = *(u16*)(pbuf+12);
	if(xres<512 && yres<512){
		detect_w = xres;
		detect_h = yres;
		detect_mode = pbuf[9]? EPD_BWR : EPD_BW;
		printk("EPD  Res: %dx%d  %d\n", xres, yres, pbuf[9]);
	}

#ifndef __CC_ARM
	return 0;
#else
	int region_table = (int)&Region$$Table$$Base;
	int firm_size = *(u32*)(region_table+0x10) - 0x07fc0000;
	printk("Firm size: %08x\n", firm_size);
	u32 firm_crc = crc32(0, (u8*)0x07fc0000, firm_size);
	printk("Firm  crc: %08x\n", firm_crc);
	printk("Firm  ver: %08x\n", EPD_VERSION);


	memset(pbuf, 0, 256);
	if(otp_boot==0x1234a5a5){
		// 从OTP启动。读product header。
		sf_read(0x38000, 16, pbuf);
		if(pbuf[0]!=0x70 || pbuf[1]!=0x52){
			printk("Build Product header ...\n");
			p32[0] = 0x00005270;
			p32[1] = 0x00004000;
			p32[2] = 0x0001f000;
			sf_sector_erase(ERASE_4K, 0x38000, 1);
			sf_page_write(0x38000, pbuf, 12);
			sf_wait();
		}
		image_addr[0] = p32[1];
		image_addr[1] = p32[2];

		// 读image header
		sf_read(image_addr[0], 32, pbuf+0 );
		sf_read(image_addr[1], 32, pbuf+32);
		printk("Product iamge0: %08x:  %08x %08x %08x %08x\n", image_addr[0], __REV(p32[0]), p32[1], p32[2], p32[7]);
		printk("        iamge1: %08x:  %08x %08x %08x %08x\n", image_addr[1], __REV(p32[8]), p32[9], p32[10],p32[15]);

		// 获取当前使用的image的id
		image_flag[0] = -1;
		image_flag[1] = -1;
		if(pbuf[ 0]==0x70 && pbuf[ 1]==0x51 && pbuf[ 2]==0xaa){
			image_flag[0] = (signed char)pbuf[ 3];
		}
		if(pbuf[32]==0x70 && pbuf[33]==0x51 && pbuf[34]==0xaa){
			image_flag[1] = (signed char)pbuf[35];
		}
		int active = (image_flag[0]>=image_flag[1]) ? 0 : 1;
		printk("Active image: %d  flag: %02x\n", active, image_flag[active]);
		
		if(EPD_VERSION != p32[active*8+7]){
			// 当前运行的固件与flash中的固件不同
			// 将当前固件写入非活动的image中
			int new_flag = image_flag[active]+1;
			int new_id = active^1;
			
			// 擦除flash
			printk("Erase %08x ...\n", image_addr[new_id]);
			sf_erase(image_addr[new_id], firm_size+64, 1);
			// 初始化image header
			memset(pbuf, 0xff, 64);
			p32[0] = (new_flag<<24)|0x00aa5170;
			p32[1] = firm_size;
			p32[2] = firm_crc;
			p32[7] = EPD_VERSION;
			pbuf[0x20] = 0;

			// 写入flash
			u8 *firm_data = (u8*)0x07fc0000;
			int addr = image_addr[new_id];
			for(int i=0; i<firm_size+64; i+=256){
				if(i){
					memcpy(pbuf, firm_data, 256);
					firm_data += 256;
				}else{
					memcpy(pbuf+64, firm_data, 192);
					firm_data += 192;
				}
				sf_page_write(addr, pbuf, 256);
				sf_wait();
				addr += 256;
			}
			printk("Firm update done.\n\n");
		}

	}else{
		// 从Flash启动。读Boot header。
		sf_read(0, 16, pbuf);
		printk("Boot Header: %08x %08x\n", *(u32*)(pbuf+0), *(u32*)(pbuf+4));
	}
#endif

	fspi_exit();
	return 0;
}

/******************************************************************************/


int ota_state = 0;
static u8  ota_buf[256];
static int firm_addr;
static int firm_size;
static int firm_flag;


int ota_handle(u8 *buf)
{
	u8 *pbuf = ota_buf;
	u32 *p32 = (u32*)pbuf;
	int image_addr[2];
	int image_flag[2];

	if(buf[0]==0xa0){
		// 升级开始
		// 先擦除非活动固件
		ota_state = 1;

		firm_size = *(u16*)(buf+2);
		printk("firm_size: %04x (%d)\n", firm_size, firm_size);

		fspi_init();
		int id = sf_readid();
		printk("flash id: %04x\n", id);

		sf_read(0x38000, 16, pbuf);
		image_addr[0] = p32[1];
		image_addr[1] = p32[2];
		printk("image0: %08x   image1: %08x\n", image_addr[0], image_addr[1]);

		// 读image header
		sf_read(image_addr[0], 32, pbuf+0 );
		sf_read(image_addr[1], 32, pbuf+32);

		// 获取当前使用的image的id
		image_flag[0] = -1;
		image_flag[1] = -1;
		if(pbuf[ 0]==0x70 && pbuf[ 1]==0x51 && pbuf[ 2]==0xaa){
			image_flag[0] = (signed char)pbuf[ 3];
		}
		if(pbuf[32]==0x70 && pbuf[33]==0x51 && pbuf[34]==0xaa){
			image_flag[1] = (signed char)pbuf[35];
		}
		int active = (image_flag[0]>=image_flag[1]) ? 0 : 1;
		firm_flag = image_flag[active]+1;
		int new_id = active^1;

		firm_addr = image_addr[new_id];
		// 擦除flash
		printk("Erase %08x - %08x ...\n", firm_addr, firm_addr+firm_size+64);
		sf_erase(firm_addr, firm_size+64, 1);

		arch_set_sleep_mode(ARCH_SLEEP_OFF);
	}else if(buf[0]==0xa2){
		// 传输page的前128字节
		memcpy(ota_buf, buf+8, 128);
	}else if(buf[0]==0xa3){
		// 传输page的后128字节
		memcpy(ota_buf+128, buf+8, 128);
		if(ota_state==1){
			ota_buf[3] = firm_flag;
			printk("Firm Header: %08x %08x %08x %08x\n",
				*(u32*)(ota_buf+0),
				*(u32*)(ota_buf+4),
				*(u32*)(ota_buf+8),
				*(u32*)(ota_buf+28)
			);
		}

		int addr = firm_addr+(ota_state-1)*256;
		sf_page_write(addr, ota_buf, 256);
		int status = sf_wait();

		ota_state += 1;
	}else if(buf[0]==0xa4){
		ota_state = 0;
		arch_set_sleep_mode(ARCH_EXT_SLEEP_ON);
		// Remap addres 0x00 to ROM and force execution
		SetWord16(SYS_CTRL_REG, (GetWord16(SYS_CTRL_REG) & ~REMAP_ADR0) | SW_RESET );
	}

	return 0;
}


/******************************************************************************/

