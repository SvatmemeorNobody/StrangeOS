#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <stdint.h>
#include <linux/kfd_ioctl.h>
int main(void){
  int drm=open("/dev/dri/renderD128",O_RDWR), kfd=open("/dev/kfd",O_RDWR);
  struct kfd_ioctl_acquire_vm_args av={(uint32_t)drm,34919};
  ioctl(kfd,AMDKFD_IOC_ACQUIRE_VM,&av);
  /* write 100 into every 4-byte word in turn; the one that stops being EINVAL
   * is where the kernel actually reads queue_percentage from. */
  for(unsigned o=0;o+4<=136;o+=4){
    unsigned char raw[256]; memset(raw,0,sizeof raw);
    *(uint32_t*)(raw+o)=100;
    *(uint32_t*)(raw+8)=34919;                       /* gpu_id per our layout */
    *(uint32_t*)(raw+24)=KFD_IOC_QUEUE_TYPE_COMPUTE_AQL;
    errno=0;
    int r=ioctl(kfd,AMDKFD_IOWR(0x02,sizeof(struct kfd_ioctl_create_queue_args)),raw);
    if(r==0){ printf("offset %u -> QUEUE CREATED\n",o);
              struct kfd_ioctl_destroy_queue_args d={*(uint32_t*)(raw+40),0};
              ioctl(kfd,AMDKFD_IOC_DESTROY_QUEUE,&d); return 0; }
    if(errno!=EINVAL){ printf("offset %u -> different error: %s (%d)\n",o,strerror(errno),errno); }
  }
  printf("no offset accepted\n"); return 1;
}
