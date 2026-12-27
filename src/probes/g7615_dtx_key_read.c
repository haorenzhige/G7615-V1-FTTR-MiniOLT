// SPDX-License-Identifier: GPL-2.0
// RAM-only READ-ONLY probe of GDTX DGEMM active-key RAM via PON indirect engine.
// Static derivation (xpondrvARM32.bin):
//   read_gdtx_dgem_active_key(ch0,index) -> hal_fpp_ind_reg_read(0,2470,index,out)
//   convert_linkid_to_device_id_n_offset -> device_id=0, offset=0
//   fpp_reg_get_reg_addr(2470,0,index) = 0x04100000 + index  (desc, count nibble=4, r3=1)
//   fpp_gpon_gdtx_indir_read -> fpp_pon_ind_read(dev0, 8, 0, 1, index, 4, out)
//   fpp_module_pon_baddr_get(8,0,&baddr) -> FPP reg#1436 dtx_cmd base byte 0x11014 -> raw 0x4405
//   cmd = 0x10000000 | (1<<20) | index = 0x10100000 | index  (bit28=1 READ command)
//   write cmd to dtx_cmd raw0x4405; poll dtx_sta raw0x4406 nonzero (vendor max 50 tries);
//   read 4 bus words from raw0x4407..0x440a; callback fills output reversed: key[3-i]=bus[i].
// The ONLY register written is raw0x4405, and ONLY with read commands 0x10100000|index for index 0..max.
// Requires baseline dtx_tx_cfg raw0x4400 == 0x05 (txen=0) before writing any command.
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
 uint32_t tx=0,origcmd=0,sta0=0; fd=open(path,O_RDWR|O_CLOEXEC); if(fd<0){perror("open");return 1;}
 uint8_t mode=0,bits=8;uint32_t sp=speed;ioctl(fd,SPI_IOC_WR_MODE,&mode);ioctl(fd,SPI_IOC_WR_BITS_PER_WORD,&bits);ioctl(fd,SPI_IOC_WR_MAX_SPEED_HZ,&sp);
 printf("== GDTX DGEMM active-key RAM READ-ONLY probe (index 0..%u) ==\n",maxidx);
 rd(0x4400,&tx); rd(0x4405,&origcmd); rd(0x4406,&sta0);
 printf("baseline: dtx_tx_cfg(0x4400)=0x%08x txen=%u ; dtx_cmd(0x4405)=0x%08x ; dtx_sta(0x4406)=0x%08x\n",tx,(tx>>1)&1,origcmd,sta0);
 if(tx!=0x00000005){printf("ABORT: baseline dtx_tx_cfg != 0x05 (txen not confirmed 0); no command written\n");close(fd);return 3;}
 int errors=0,success=0; int nonzero=0;
 for(uint32_t idx=0;idx<=maxidx;idx++){
  uint32_t cmd=0x10100000u|idx, rb=0, st=0, d[4]={0};
  if(wr(0x4405,cmd)<0){printf("idx=%3u WRITE_CMD_ERROR\n",idx);errors++;break;}
  uint32_t cmd_after=0; rd(0x4405,&cmd_after);
  int tries=0, first_nonzero=0; uint32_t st_first=0, st_last=0;
  for(int p=1;p<=2000;p++){ tries=p; if(rd(0x4406,&st)<0){st=0;} if(p==1)st_first=st; st_last=st; if(st!=0){first_nonzero=p;break;} usleep(100); }
  if(st==0){ uint32_t cmd_now=0; rd(0x4405,&cmd_now); printf("idx=%3u cmd=0x%08x cmd_readback_after_write=0x%08x cmd_now=0x%08x TIMEOUT status_first=0x%08x status_last=0x%08x after %d polls (~%dms)\n",idx,cmd,cmd_after,cmd_now,st_first,st_last,tries,tries/10); errors++; break; }
  int rr=0; for(int i=0;i<4;i++){ if(rd(0x4407+i,&d[i])<0){rr=1;break;} }
  if(rr){ printf("idx=%3u READ_DATA_ERROR\n",idx); errors++; break; }
  /* fpp_pon_ind_read stores bus word i at out[3-i]; read_gdtx copies out[0..3] as key_value0..3. */
  uint32_t kv[4]={d[3],d[2],d[1],d[0]};
  success++; if(kv[0]||kv[1]||kv[2]||kv[3])nonzero++;
  rd(0x4405,&rb);
  printf("idx=%3u cmd=0x%08x status_first=0x%08x status_after=0x%08x first_nonzero_poll=%d cmd_readback_after_write=0x%08x cmd_now=0x%08x BUS=[%08x %08x %08x %08x] KEY=[%08x %08x %08x %08x]%s\n",idx,cmd,st_first,st,first_nonzero,cmd_after,rb,d[0],d[1],d[2],d[3],kv[0],kv[1],kv[2],kv[3], (kv[0]||kv[1]||kv[2]||kv[3])?" NONZERO":" all_zero");
 }
 printf("summary: success=%d errors=%d slots_nonzero=%d\n",success,errors,nonzero);
 if(origcmd!=0xffffffffu){ printf("restore original dtx_cmd raw0x4405 = 0x%08x\n",origcmd); int rr=wr(0x4405,origcmd); usleep(1000); uint32_t fin=0; rd(0x4405,&fin); printf("restore_rc=%d readback=0x%08x %s\n",rr,fin,fin==origcmd?"RESTORED_OK":"RESTORE_MISMATCH"); if(rr||fin!=origcmd)errors++; }
 rd(0x4400,&tx); uint32_t done=0; rd(0x0005,&done); printf("after: dtx_tx_cfg(0x4400)=0x%08x txen=%u ; init_sta(0x0005)=0x%08x\n",tx,(tx>>1)&1,done);
 close(fd); return errors?4:0;
}
