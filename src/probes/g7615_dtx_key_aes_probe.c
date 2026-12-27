// SPDX-License-Identifier: GPL-2.0
// RAM-only probe: temporarily enable non-TX dtx_tx_cfg.aesen/bit_order (0x05->0x35, txen bit1 stays 0),
// then issue GDTX DGEMM active-key READ commands via dtx_cmd raw0x4405 and poll dtx_sta raw0x4406.
// Always restores dtx_cmd original then dtx_tx_cfg=0x05 before exit. Only raw writes: 0x4400 (0x35 temp, 0x05 restore)
// and 0x4405 (read command 0x10100000|index, original restore). Never sets txen, never touches laser/keys writes.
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
 const char*path=argc>1?argv[1]:"/dev/spidev1.0"; uint32_t maxidx=argc>2?(uint32_t)strtoul(argv[2],0,0):0; if(maxidx>127)maxidx=127; if(argc>3)speed=(uint32_t)strtoul(argv[3],0,0);
 uint32_t tx=0,origcmd=0,origsta=0; fd=open(path,O_RDWR|O_CLOEXEC); if(fd<0){perror("open");return 1;}
 uint8_t mode=0,bits=8;uint32_t sp=speed;ioctl(fd,SPI_IOC_WR_MODE,&mode);ioctl(fd,SPI_IOC_WR_BITS_PER_WORD,&bits);ioctl(fd,SPI_IOC_WR_MAX_SPEED_HZ,&sp);
 printf("== GDTX key RAM read with temporary non-TX AES/bit-order config (txen stays 0) ==\n");
 rd(0x4400,&tx);rd(0x4405,&origcmd);rd(0x4406,&origsta);
 printf("baseline: 0x4400=0x%08x txen=%u ; dtx_cmd=0x%08x ; dtx_sta=0x%08x\n",tx,(tx>>1)&1,origcmd,origsta);
 if(tx!=0x00000005){printf("ABORT: baseline dtx_tx_cfg !=0x05, no write\n");close(fd);return 3;}
 printf("STEP1 non-TX prep: write 0x4400=0x00000035 (aesen=1,bit_order=1,txen=0)\n");
 if(wr(0x4400,0x35)<0){printf("ABORT: prep write failed\n");close(fd);return 2;}
 usleep(100000); uint32_t v=0; rd(0x4400,&v); printf("  readback 0x4400=0x%08x txen=%u %s\n",v,(v>>1)&1,v==0x35?"PREP_OK":"PREP_MISMATCH");
 int errors=0,success=0,nonzero=0;
 if(v!=0x35) errors++;
 for(uint32_t idx=0; idx<=maxidx && !errors; idx++){
  uint32_t cmd=0x10100000u|idx,cmd_rb=0,st=0,d[4]={0};
  if(wr(0x4405,cmd)<0){printf("idx=%u WRITE_CMD_ERROR\n",idx);errors++;break;}
  rd(0x4405,&cmd_rb); int first=0,last=0;
  for(int p=1;p<=5000;p++){ rd(0x4406,&st); if(st!=0){first=p;break;} usleep(100); last=st; }
  if(st==0){uint32_t cmdnow=0;rd(0x4405,&cmdnow);printf("idx=%u cmd=0x%08x cmd_readback=0x%08x cmd_now=0x%08x TIMEOUT status=0 after 5000 polls(~500ms)\n",idx,cmd,cmd_rb,cmdnow);errors++;break;}
  for(int i=0;i<4;i++){ if(rd(0x4407+i,&d[i])<0){errors++;break;} }
  if(errors)break;
  uint32_t kv[4]={d[3],d[2],d[1],d[0]}; success++; if(kv[0]||kv[1]||kv[2]||kv[3])nonzero++;
  uint32_t cmdnow=0; rd(0x4405,&cmdnow);
  printf("idx=%u cmd=0x%08x cmd_readback=0x%08x first_nonzero_poll=%d status=0x%08x cmd_now=0x%08x BUS=[%08x %08x %08x %08x] KEY=[%08x %08x %08x %08x]%s\n",idx,cmd,cmd_rb,first,st,cmdnow,d[0],d[1],d[2],d[3],kv[0],kv[1],kv[2],kv[3],(kv[0]||kv[1]||kv[2]||kv[3])?" NONZERO":" all_zero");
 }
 printf("summary: success=%d errors=%d slots_nonzero=%d\n",success,errors,nonzero);
 printf("RESTORE dtx_cmd raw0x4405=0x%08x\n",origcmd); int r1=wr(0x4405,origcmd); usleep(1000); uint32_t f1=0; rd(0x4405,&f1); printf(" cmd restore_rc=%d readback=0x%08x %s\n",r1,f1,f1==origcmd?"RESTORED_OK":"RESTORE_MISMATCH"); if(r1||f1!=origcmd)errors++;
 printf("RESTORE dtx_tx_cfg raw0x4400=0x00000005\n"); int r2=wr(0x4400,0x05); usleep(100000); uint32_t f2=0; rd(0x4400,&f2); printf(" txcfg restore_rc=%d readback=0x%08x txen=%u %s\n",r2,f2,(f2>>1)&1,f2==0x05?"RESTORED_OK":"RESTORE_MISMATCH"); if(r2||f2!=0x05)errors++;
 uint32_t init=0,sta=0; rd(0x0005,&init); rd(0x4406,&sta); printf("final: init_sta(0x0005)=0x%08x dtx_sta(0x4406)=0x%08x\n",init,sta);
 close(fd);return errors?4:0;
}
