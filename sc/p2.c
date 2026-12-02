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
int main(void){ setvbuf(stdout,NULL,_IONBF,0);
  int drm=open("/dev/dri/renderD128",O_RDWR);
  int pcts[]={1,5,25,50,60,75,100};
  for(int use_drm=0;use_drm<2;use_drm++)
   for(int use_av=0;use_av<2;use_av++){
    if(use_av&&!use_drm) continue;
    int kfd=open("/dev/kfd",O_RDWR);
    if(use_av){ struct kfd_ioctl_acquire_vm_args a={(uint32_t)drm,34919};
                ioctl(kfd,AMDKFD_IOC_ACQUIRE_VM,&a); }
    printf("drm=%d acq=%d: ",use_drm,use_av);
    for(unsigned i=0;i<7;i++){
      struct kfd_ioctl_create_queue_args a; memset(&a,0,sizeof a);
      a.gpu_id=34919; a.queue_type=KFD_IOC_QUEUE_TYPE_COMPUTE_AQL;
      a.queue_percentage=pcts[i]; a.ring_size=65536;
      errno=0;
      if(ioctl(kfd,AMDKFD_IOC_CREATE_QUEUE,&a)==0){
        printf("pct=%u OK(id=%u) ",pcts[i],a.queue_id);
        struct kfd_ioctl_destroy_queue_args d={a.queue_id,0};
        ioctl(kfd,AMDKFD_IOC_DESTROY_QUEUE,&d);
      } else printf("%d:%s ",pcts[i],strerror(errno)[0]);
    }
    printf("\n"); close(kfd);
  }
  return 0;
}
