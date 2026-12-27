// SPDX-License-Identifier: GPL-2.0
// Strictly read-only physical memory word reader via /dev/mem mmap (PROT_READ only).
// Usage: g7615_phys_read <hex_phys_addr> <count_u32>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
int main(int argc,char**argv){
 if(argc<3){fprintf(stderr,"usage: %s <hex_phys_addr> <count_u32>\n",argv[0]);return 2;}
 uint64_t addr=strtoull(argv[1],0,16); uint32_t count=(uint32_t)strtoul(argv[2],0,0); off_t base=(off_t)(addr & ~0xfffULL); size_t off=(size_t)(addr-base); size_t maplen=((off+count*4+0xfff)&~0xfffULL);
 int fd=open("/dev/mem",O_RDONLY|O_SYNC|O_CLOEXEC); if(fd<0){perror("open /dev/mem O_RDONLY");return 1;}
 void *p=mmap(NULL,maplen,PROT_READ,MAP_SHARED,fd,base); if(p==MAP_FAILED){perror("mmap PROT_READ");close(fd);return 1;}
 printf("READONLY /dev/mem phys=0x%llx count=%u\n",(unsigned long long)addr,count);
 for(uint32_t i=0;i<count;i++){volatile uint32_t *q=(volatile uint32_t*)((volatile uint8_t*)p+off+i*4); printf("0x%08llx = 0x%08x\n",(unsigned long long)(addr+i*4),*q);}
 munmap(p,maplen);close(fd);return 0;
}
