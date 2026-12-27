// SPDX-License-Identifier: GPL-2.0
// RAM-only diagnostic: issue one GDTX active-key READ command (default raw0x4405=0x10100000, optional arg3 hex cmd), poll dtx_sta raw0x4406,
// then read raw0x4407..0x440a even if status timed out, to distinguish "status semantics different but data valid"
// from "engine did not complete / no data". Only raw0x4405 is written (read command then original restore).
// Requires baseline dtx_tx_cfg raw0x4400==0x05 (txen=0). Does not touch TX/AES/laser/key write paths.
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
 uint32_t tx=0,origcmd=0,st=0,d[4]={0}; fd=open(path,O_RDWR|O_CLOEXEC); if(fd<0){perror("open");return 1;}
 uint8_t mode=0,bits=8;uint32_t sp=speed;ioctl(fd,SPI_IOC_WR_MODE,&mode);ioctl(fd,SPI_IOC_WR_BITS_PER_WORD,&bits);ioctl(fd,SPI_IOC_WR_MAX_SPEED_HZ,&sp);
 printf("== GDTX key read timeout diagnostic: read data regs even if status stays 0 ==\n");
 rd(0x4400,&tx);rd(0x4405,&origcmd);rd(0x4406,&st);for(int i=0;i<4;i++)rd(0x4407+i,&d[i]);
 printf("baseline: 0x4400=0x%08x txen=%u cmd0x4405=0x%08x status0x4406=0x%08x DATA_BEFORE=[%08x %08x %08x %08x]\n",tx,(tx>>1)&1,origcmd,st,d[0],d[1],d[2],d[3]);
 if(tx!=0x00000005){printf("ABORT baseline !=0x05, no write\n");close(fd);return 3;}
 uint32_t cmd=argc>3?(uint32_t)strtoul(argv[3],0,0):0x10100000u; printf("WRITE raw0x4405=0x%08x READ command idx0 (bit28=%u auto_incr_en_bit31=%u)\n",cmd,(cmd>>28)&1,(cmd>>31)&1); if(wr(0x4405,cmd)<0){printf("write failed\n");return 2;}
 rd(0x4405,&st); printf("cmd_readback=0x%08x\n",st);
 int tries=0; uint32_t first=0,last=0;
 for(int p=1;p<=5000;p++){tries=p;rd(0x4406,&st);if(p==1)first=st;last=st;if(st!=0)break;usleep(100);}
 printf("poll: tries=%d status_first=0x%08x status_last=0x%08x\n",tries,first,last);
 for(int i=0;i<4;i++)rd(0x4407+i,&d[i]); uint32_t cmdnow=0; rd(0x4405,&cmdnow); rd(0x4406,&st);
 printf("after cmd_now=0x%08x status=0x%08x DATA_AFTER=[%08x %08x %08x %08x]\n",cmdnow,st,d[0],d[1],d[2],d[3]);
 printf("KEY_REVERSED=[%08x %08x %08x %08x]\n",d[3],d[2],d[1],d[0]);
 int r=wr(0x4405,origcmd);usleep(1000);uint32_t f=0;rd(0x4405,&f);printf("restore cmd=0x%08x rc=%d readback=0x%08x %s\n",origcmd,r,f,f==origcmd?"RESTORED_OK":"RESTORE_MISMATCH");
 rd(0x4400,&tx);rd(0x4406,&st);printf("final txcfg=0x%08x txen=%u dtx_sta=0x%08x\n",tx,(tx>>1)&1,st);
 close(fd);return (r||f!=origcmd)?4:0;
}
