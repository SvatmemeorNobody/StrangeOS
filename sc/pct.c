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
  for(unsigned p=0;p<=100;p++){
    struct kfd_ioctl_create_queue_args a; memset(&a,0,sizeof a);
    a.gpu_id=34919; a.queue_type=KFD_IOC_QUEUE_TYPE_COMPUTE_AQL;
    a.queue_percentage=p; a.ring_size=65536;
    errno=0; int r=ioctl(kfd,AMDKFD_IOC_CREATE_QUEUE,&a); if(p<4||p==50||p==99||p==100) printf("pct=%3u -> %s (%d)\n",p,r?"fail":"OK",errno); if(r==0){
      printf("SUCCESS at queue_percentage=%u  queue_id=%u ring=%u base=0x%llx doorbell=0x%llx\n",
             p,a.queue_id,a.ring_size,(unsigned long long)a.ring_base_address,
             (unsigned long long)a.doorbell_offset);
      struct kfd_ioctl_destroy_queue_args d={a.queue_id,0};
      ioctl(kfd,AMDKFD_IOC_DESTROY_QUEUE,&d); return 0;
    }
  }
  printf("no percentage accepted\n"); return 1;
}
