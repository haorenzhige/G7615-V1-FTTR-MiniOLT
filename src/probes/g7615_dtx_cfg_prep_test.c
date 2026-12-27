// SPDX-License-Identifier: GPL-2.0
// RAM-only reversible non-TX configuration write test on real PONMAC dtx_tx_cfg raw 0x4400.
// Baseline reset value 0x05 = pondis_soft(bit0)=1, txen(bit1)=0, scren(bit2)=1.
// Test value 0x35 = same bits + aesen(bit4)=1 + tx_bit_order_cfg(bit5)=1, fecen(bit3)=0,
// and critically txen(bit1) stays 0 (transmitter NOT enabled).
// Only raw 0x4400 is written; requires exact baseline 0x05, reads back 10x100ms, then restores 0x05.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>
static int fd; static uint32_t speed=1000000;
static int x7(const uint8_t*t,uint8_t*r){struct spi_ioc_transfer tr;memset(&tr,0,sizeof(tr));tr.tx_buf=(unsigned long)t;tr.rx_buf=(unsigned long)r;tr.len=7;tr.speed_hz=speed;tr.bits_per_word=8;return ioctl(fd,SPI_IOC_MESSAGE(1),&tr);}
static int rd(uint32_t a,uint32_t*v){uint8_t t[7]={(uint8_t)(a>>8),(uint8_t)a,0,0,0,0,0},r[7];memset(r,0,7);if(x7(t,r)!=7)return -1;*v=((uint32_t)r[3]<<24)|((uint32_t)r[4]<<16)|((uint32_t)r[5]<<8)|r[6];return 0;}
static int wr(uint32_t a,uint32_t v){uint8_t t[7]={(uint8_t)(0x80|((a>>8)&0x7f)),(uint8_t)a,(uint8_t)(v>>24),(uint8_t)(v>>16),(uint8_t)(v>>8),(uint8_t)v,0},r[7];memset(r,0,7);return x7(t,r)==7?0:-1;}
static void show(const char*tag,uint32_t a){uint32_t v=0;int r=rd(a,&v);printf("  %-30s raw=0x%04x rc=%d value=0x%08x\n",tag,a,r,v);}
int main(int argc,char**argv){
 const char*path=argc>1?argv[1]:"/dev/spidev1.0"; if(argc>2)speed=(uint32_t)strtoul(argv[2],0,0);
 const uint32_t REG=0x4400,ORIG=0x05,NEW=0x35; uint32_t v=0;
 fd=open(path,O_RDWR|O_CLOEXEC); if(fd<0){perror("open");return 1;}
 uint8_t mode=0,bits=8;uint32_t sp=speed;ioctl(fd,SPI_IOC_WR_MODE,&mode);ioctl(fd,SPI_IOC_WR_BITS_PER_WORD,&bits);ioctl(fd,SPI_IOC_WR_MAX_SPEED_HZ,&sp);
 printf("== PONMAC dtx_tx_cfg[0] non-TX config prep test (txen remains 0) ==\n");
 rd(REG,&v); printf("original 0x4400 = 0x%08x (txen bit1=%u)\n",v,(v>>1)&1);
 if(v!=ORIG){printf("ABORT: baseline 0x4400 != 0x05, no write performed\n");return 3;}
 printf("before:\n");show("dtx_tx_cfg[0]",0x4400);show("psync_cfg[0]",0x4410);show("dtx_idle_insertcnt[0]",0x4412);show("dtx_idle_level[0]",0x4413);
 printf("WRITE raw=0x4400 value=0x%08x -> pondis_soft=1,txen=0,scren=1,fecen=0,aesen=1,tx_bit_order_cfg=1\n",NEW);
 if(wr(REG,NEW)<0){printf("write ioctl failed\n");return 2;}
 int stuck=0;
 for(int i=0;i<10;i++){usleep(100000);uint32_t rb=0;rd(REG,&rb);printf("  t=%4dms 0x4400=0x%08x txen=%u %s\n",(i+1)*100,rb,(rb>>1)&1,rb==NEW?"STUCK_NEW":(rb==ORIG?"reads_original":"other"));if(rb==NEW)stuck=1;}
 show("dtx_idle_insertcnt[0]",0x4412);show("dtx_idle_level[0]",0x4413);show("version_data",0x0000);show("serdes_rst_state",0x0009);show("optical_state",0x000a);
 printf("RESTORE raw=0x4400 value=0x%08x\n",ORIG);int rr=wr(REG,ORIG);usleep(100000);uint32_t fin=0;rd(REG,&fin);
 printf("restore_rc=%d readback=0x%08x %s\n",rr,fin,fin==ORIG?"RESTORED_OK":"RESTORE_MISMATCH");
 printf("after restore:\n");show("dtx_tx_cfg[0]",0x4400);show("dtx_idle_level[0]",0x4413);
 printf("RESULT: %s\n",stuck?"non_tx_cfg_write_was_observable":"write_not_observed");
 close(fd);return fin==ORIG&&rr==0?0:4;
}
