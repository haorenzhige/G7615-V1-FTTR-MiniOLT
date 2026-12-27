// SPDX-License-Identifier: GPL-2.0
// RAM-only single-field reversible write test on real PONMAC register raw 0x4412.
// FPP entry #1445 dtx_idle_insertcnt: idle_insert_cnt bits[10:0], reset default 0x3e8 (1000).
// (The same address is also listed as edtx_an_ctrl; live reset values of the whole 0x4400..44ef
// block match the dtx_* register set defaults, so the earlier bit12 attempt was outside this field.)
// This tool ONLY writes 0x3e9 (1001) after requiring original==0x3e8, reads back for 1s, then restores
// 0x3e8 and verifies. It never touches 0x4400 dtx_tx_cfg / txen / pondis / any other register.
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
int main(int argc,char**argv){
 const char*path=argc>1?argv[1]:"/dev/spidev1.0"; if(argc>2)speed=(uint32_t)strtoul(argv[2],0,0);
 const uint32_t REG=0x4412,ORIG=0x3e8,NEW=0x3e9; uint32_t v=0,tx=0,st=0;
 fd=open(path,O_RDWR|O_CLOEXEC); if(fd<0){perror("open");return 1;}
 uint8_t mode=0,bits=8;uint32_t sp=speed;ioctl(fd,SPI_IOC_WR_MODE,&mode);ioctl(fd,SPI_IOC_WR_BITS_PER_WORD,&bits);ioctl(fd,SPI_IOC_WR_MAX_SPEED_HZ,&sp);
 printf("== PONMAC dtx_idle_insertcnt[10:0] single-field reversible test ==\n");
 rd(0x4400,&tx);rd(REG,&v);rd(0x4413,&st);
 printf("before: 0x4400=0x%08x (txen=bit1=%u pondis_soft=bit0=%u), 0x4412=0x%08x, 0x4413=0x%08x\n",tx,(tx>>1)&1,tx&1,v,st);
 if(v!=ORIG||tx!=0x5){printf("ABORT: unexpected baseline, no write performed\n");return 3;}
 printf("WRITE raw=0x4412 value=0x%08x (idle_insert_cnt=1001, valid 11-bit field)\n",NEW);
 if(wr(REG,NEW)<0){printf("write ioctl failed\n");return 2;}
 int stuck=0;
 for(int i=0;i<10;i++){usleep(100000);uint32_t rb=0;rd(REG,&rb);printf("  t=%4dms 0x4412=0x%08x %s\n",(i+1)*100,rb,rb==NEW?"STUCK_NEW":(rb==ORIG?"reads_original":"other"));if(rb==NEW)stuck=1;}
 rd(0x4400,&tx);rd(0x4413,&st);printf("during/end: 0x4400=0x%08x, 0x4413=0x%08x\n",tx,st);
 printf("RESTORE raw=0x4412 value=0x%08x\n",ORIG);int rr=wr(REG,ORIG);usleep(100000);uint32_t fin=0;rd(REG,&fin);rd(0x4400,&tx);rd(0x4413,&st);
 printf("restore_rc=%d readback=0x%08x %s; 0x4400=0x%08x; 0x4413=0x%08x\n",rr,fin,fin==ORIG?"RESTORED_OK":"RESTORE_MISMATCH",tx,st);
 printf("RESULT: %s\n",stuck?"field_write_was_observable":"field_write_not_observed");
 close(fd);return fin==ORIG&&rr==0?0:4;
}
