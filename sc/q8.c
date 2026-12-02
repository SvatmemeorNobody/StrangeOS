/* DRM fd + ACQUIRE_VM changes the error from ESRCH to EINVAL, so we now get
 * past the device gate and into ARGUMENT validation. The 96-byte struct has no
 * room for queue properties; if the handler reads them anyway it is reading
 * past our buffer. So send the 136-byte compute_aql_args, which has them. */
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

static int kfd, drm;
static uint32_t gpu_id, node_id;

struct qprops { uint32_t node_id, flags, queue_type, queue_percent, priority,
                     signaling_value, dispatch_packet_size, reserved; uint64_t pad; };
struct aqwargs {
    struct kfd_ioctl_create_queue_args create;   /* 96 */
    struct qprops                          props; /* 40 */
};
static unsigned long IOC(unsigned nr, unsigned sz, unsigned d) {
    return ((unsigned long)d<<30) | ((unsigned long)'7'<<8) | nr | ((unsigned long)sz<<16);
}
static void find_gpu(void) {
    char path[160]; unsigned long long simds=0; char key[64]; unsigned long long v;
    for (unsigned n=0;n<16;n++){
        snprintf(path,sizeof path,"/sys/class/kfd/kfd/topology/nodes/%u/properties",n);
        FILE *f=fopen(path,"r"); if(!f) continue;
        while(fscanf(f,"%63s %llu",key,&v)==2) if(!strcmp(key,"simd_count")){simds=v;break;}
        fclose(f);
        if(simds>0){ node_id=n;
            snprintf(path,sizeof path,"/sys/class/kfd/kfd/topology/nodes/%u/gpu_id",n);
            f=fopen(path,"r"); if(f){if(fscanf(f,"%u",&gpu_id)!=1)gpu_id=0;fclose(f);} return; }
    }
}
static void t(const char *tag, uint32_t bufsz, uint32_t use_props,
              uint32_t ring, uint32_t pct, uint32_t pqt, uint32_t pflags,
              uint32_t node, uint32_t dpkt) {
    unsigned char raw[512]; memset(raw,0,sizeof raw);
    struct aqwargs *a = (void*)raw;
    a->create.gpu_id=gpu_id; a->create.queue_type=KFD_IOC_QUEUE_TYPE_COMPUTE_AQL;
    a->create.queue_percentage=pct; a->create.ring_size=ring;
    if (use_props) {
        a->props.node_id=node; a->props.flags=pflags;
        a->props.queue_type=pqt; a->props.queue_percent=pct;
        a->props.priority=0; a->props.dispatch_packet_size=dpkt;
    }
    errno=0;
    if (ioctl(kfd, IOC(0x02, bufsz, 2), raw) == 0) {
        printf("  %-46s OK id=%u ring=%u base=0x%llx db=0x%llx eop=0x%llx/%llu\n", tag,
               a->create.queue_id, a->create.ring_size,
               (unsigned long long)a->create.ring_base_address,
               (unsigned long long)a->create.doorbell_offset,
               (unsigned long long)a->create.eop_buffer_address,
               (unsigned long long)a->create.eop_buffer_size);
        struct kfd_ioctl_destroy_queue_args d = { a->create.queue_id, 0 };
        ioctl(kfd, AMDKFD_IOC_DESTROY_QUEUE, &d);
    } else printf("  %-46s %s (%d)\n", tag, strerror(errno), errno);
}
int main(void){
    find_gpu();
    drm = open("/dev/dri/renderD128", O_RDWR);
    kfd = open("/dev/kfd", O_RDWR);
    struct kfd_ioctl_acquire_vm_args av = { (uint32_t)drm, gpu_id };
    ioctl(kfd, AMDKFD_IOC_ACQUIRE_VM, &av);
    printf("gpu_id=%u node_id=%u  (DRM + ACQUIRE_VM done)\n\n", gpu_id, node_id);
    printf("D. the 136-byte compute_aql_args, with properties populated\n");
    for (uint32_t ring=0; ring<=65536; ring = ring?65536:0)
      for (uint32_t pflags=0; pflags<4; pflags++) {
        char tag[96];
        snprintf(tag,sizeof tag,"136B props node=%u pct=100 ring=%u flags=%u", node_id, ring, pflags);
        t(tag, sizeof(struct aqwargs), 1, ring, 100, KFD_IOC_QUEUE_TYPE_COMPUTE_AQL, pflags, node_id, 0);
      }
    printf("\nE. same buffer, request size 96 (what this kernel's header says)\n");
    t("136 bytes of data, size=96 in the request", 96, 1, 65536, 100, 2, 0, node_id, 0);
    printf("\nF. dispatch_packet_size set (legacy COMPUTE style)\n");
    t("136B dpkt=64", sizeof(struct aqwargs), 1, 65536, 100, 0, 0, node_id, 64);
    t("96B  dpkt=64", 96, 1, 65536, 100, 0, 0, node_id, 64);
    return 0;
}
