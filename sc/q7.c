/* The one combination never actually tested: the CORRECT 96-byte struct, with a
 * real DRM fd open and ACQUIRE_VM done FIRST -- which is the order ROCm uses.
 *
 * Earlier attempts had one piece wrong each time: the 136-byte struct (which
 * this kernel does not take), or no DRM fd, or the wrong gpu_id because the CPU
 * node also has a gpu_id file. None of them tested the real sequence. */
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

static int kfd, drm;
static uint32_t gpu_id, node_id;

static void find_gpu(void) {
    char path[160];
    for (unsigned n = 0; n < 16; n++) {
        unsigned long long simds = 0; char key[64]; unsigned long long v;
        snprintf(path,sizeof path,"/sys/class/kfd/kfd/topology/nodes/%u/properties",n);
        FILE *f=fopen(path,"r"); if(!f) continue;
        while (fscanf(f,"%63s %llu",key,&v)==2) if(!strcmp(key,"simd_count")){simds=v;break;}
        fclose(f);
        if (simds>0){ node_id=n;
            snprintf(path,sizeof path,"/sys/class/kfd/kfd/topology/nodes/%u/gpu_id",n);
            f=fopen(path,"r"); if(f){if(fscanf(f,"%u",&gpu_id)!=1)gpu_id=0;fclose(f);}
            return; }
    }
}
static const char *try_queue(uint32_t ring, uint32_t pct, uint32_t prio, uint32_t flags,
                             int use_dispatch_packet, const char *tag) {
    static struct kfd_ioctl_create_queue_args a;   /* kept: we want its address */
    memset(&a,0,sizeof a);
    a.gpu_id=gpu_id; a.queue_type=KFD_IOC_QUEUE_TYPE_COMPUTE_AQL;
    a.queue_percentage=pct; a.queue_priority=prio; a.ring_size=ring;
    errno=0;
    if (ioctl(kfd, AMDKFD_IOC_CREATE_QUEUE, &a) != 0) {
        static char buf[128];
        snprintf(buf,sizeof buf,"%s (%d)", strerror(errno), errno);
        printf("  %-38s FAILED %s\n", tag, buf);
        return buf;
    }
    printf("  %-38s OK id=%u ring=%u base=0x%llx doorbell=0x%llx eop=0x%llx/%llu\n", tag,
           a.queue_id, a.ring_size, (unsigned long long)a.ring_base_address,
           (unsigned long long)a.doorbell_offset,
           (unsigned long long)a.eop_buffer_address, (unsigned long long)a.eop_buffer_size);
    struct kfd_ioctl_destroy_queue_args d = { a.queue_id, 0 };
    ioctl(kfd, AMDKFD_IOC_DESTROY_QUEUE, &d);
    return NULL;
}
int main(void) {
    find_gpu();
    printf("gpu_id=%u node_id=%u\n\n", gpu_id, node_id);
    drm = open("/dev/dri/renderD128", O_RDWR);
    printf("DRM fd=%d  (ENODEV means the render node is not ours)\n\n", drm);

    kfd = open("/dev/kfd", O_RDWR);
    printf("A. KFD alone, no DRM\n");
    try_queue(0,100,0,0,0,"no DRM, ring=0 pct=100");
    try_queue(65536,100,0,0,0,"no DRM, ring=64K pct=100");

    printf("\nB. open the DRM node first, then ACQUIRE_VM, then queue\n");
    if (drm >= 0) {
        struct kfd_ioctl_acquire_vm_args av = { (uint32_t)drm, gpu_id };
        errno=0;
        printf("  ACQUIRE_VM -> %s\n",
               ioctl(kfd, AMDKFD_IOC_ACQUIRE_VM, &av)==0 ? "ok" : strerror(errno));
        try_queue(0,100,0,0,0,"after ACQUIRE_VM, ring=0 pct=100");
        try_queue(65536,100,0,0,0,"after ACQUIRE_VM, ring=64K pct=100");
        try_queue(65536,100,0,0,0,"after ACQUIRE_VM, ring=64K again");
        uint32_t pcts[]={1,50,99,100};
        for(unsigned i=0;i<4;i++){ char t[64]; snprintf(t,sizeof t,"after ACQUIRE_VM pct=%u",pcts[i]);
            try_queue(65536,pcts[i],0,0,0,t); }
    }

    printf("\nC. mmap the aperture now (was ENODEV before)\n");
    void *p = mmap(NULL, 1<<20, PROT_READ|PROT_WRITE, MAP_SHARED, kfd, 0);
    printf("  mmap 1MB -> %p  %s\n", p, p==MAP_FAILED?strerror(errno):"OK -- there IS an aperture");
    return 0;
}
