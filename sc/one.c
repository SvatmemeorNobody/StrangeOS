#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <stdint.h>
#include <linux/kfd_ioctl.h>
int main(int argc,char**argv){
  setvbuf(stdout,NULL,_IONBF,0);
  int pct = argc>1?atoi(argv[1]):5;
  int kfd=open("/dev/kfd",O_RDWR);
  printf("pct=%d kfd=%d\n",pct,kfd);
  struct kfd_ioctl_create_queue_args a; memset(&a,0,sizeof a);
  a.gpu_id=34919; a.queue_type=KFD_IOC_QUEUE_TYPE_COMPUTE_AQL;
  a.queue_percentage=pct; a.ring_size=65536;
  errno=0;
  int r=ioctl(kfd,AMDKFD_IOC_CREATE_QUEUE,&a);
  printf("  ret=%d errno=%d (%s)\n",r,errno,r?strerror(errno):"ok");
  if(r==0) printf("  id=%u ring=%u base=0x%llx\n",a.queue_id,a.ring_size,(unsigned long long)a.ring_base_address);
  return 0;
}
