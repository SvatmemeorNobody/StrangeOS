#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <stdint.h>
#include <linux/kfd_ioctl.h>
int main(void){
  int drm=open("/dev/dri/renderD128",O_RDWR), kfd=open("/dev/kfd",O_RDWR);
  /* allocate the AQL ring in OUR address space and hand KFD the addresses */
  size_t rs=65536;
  void *rb=mmap(NULL,rs,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  void *wp=calloc(1,rs), *rp=calloc(1,rs);
  struct kfd_ioctl_acquire_vm_args av={(uint32_t)drm,34919};
  ioctl(kfd,AMDKFD_IOC_ACQUIRE_VM,&av);
  for(int withring=0; withring<2; withring++)
    for(unsigned pct=1; pct<=100; pct+=33){
      struct kfd_ioctl_create_queue_args a; memset(&a,0,sizeof a);
      a.gpu_id=34919; a.queue_type=KFD_IOC_QUEUE_TYPE_COMPUTE_AQL;
      a.queue_percentage=pct; a.ring_size=rs;
      if(withring){ a.ring_base_address=(uint64_t)rb;
                   a.write_pointer_address=(uint64_t)wp;
                   a.read_pointer_address=(uint64_t)rp; }
      errno=0;
      if(ioctl(kfd,AMDKFD_IOC_CREATE_QUEUE,&a)==0){
        printf("SUCCESS withring=%d pct=%u id=%u db_off=0x%llx eop=0x%llx/%llu\n",
               withring,pct,a.queue_id,(unsigned long long)a.doorbell_offset,
               (unsigned long long)a.eop_buffer_address,(unsigned long long)a.eop_buffer_size);
        return 0;
      }
      if(pct==1||withring) printf("withring=%d pct=%3u -> %s\n",withring,pct,strerror(errno));
    }
  printf("none accepted\n"); return 1;
}
