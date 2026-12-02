/* CREATE_QUEUE bound to the PLAIN 96-byte struct, per the running kernel's own
 * header. The 136-byte compute_aql_args variant was removed from the UAPI, and
 * guessing it is why everything came back EINVAL. */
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

int main(void) {
    int kfd = open("/dev/kfd", O_RDWR);
    (void)open("/dev/dri/renderD128", O_RDWR);
    uint32_t gid = 0;
    FILE *f = fopen("/sys/class/kfd/kfd/topology/nodes/1/gpu_id", "r");
    if (f) { if (fscanf(f, "%u", &gid) != 1) {} fclose(f); }
    printf("gpu_id=%u  sizeof(create_queue_args)=%zu\n", gid,
           sizeof(struct kfd_ioctl_create_queue_args));

    struct kfd_ioctl_create_queue_args a;
    memset(&a, 0, sizeof a);
    a.gpu_id          = gid;
    a.queue_type      = KFD_IOC_QUEUE_TYPE_COMPUTE_AQL;
    a.queue_percentage= 100;
    a.queue_priority  = 0;
    a.ring_size       = 0;          /* 0 = kernel picks the default */

    errno = 0;
    if (ioctl(kfd, AMDKFD_IOC_CREATE_QUEUE, &a) != 0) {
        printf("CREATE_QUEUE -> %s (%d)\n", strerror(errno), errno);
        return 1;
    }
    printf("*** QUEUE CREATED ***\n");
    printf("  queue_id              = %u\n",  a.queue_id);
    printf("  ring_size             = %u bytes = %u packets\n",
            a.ring_size, a.ring_size / 64);
    printf("  ring_base_address     = 0x%016llx\n", (unsigned long long)a.ring_base_address);
    printf("  write_pointer_address = 0x%016llx\n", (unsigned long long)a.write_pointer_address);
    printf("  read_pointer_address  = 0x%016llx\n", (unsigned long long)a.read_pointer_address);
    printf("  doorbell_offset       = 0x%016llx\n", (unsigned long long)a.doorbell_offset);
    printf("  eop_buffer_address    = 0x%016llx  size=%llu\n",
            (unsigned long long)a.eop_buffer_address, (unsigned long long)a.eop_buffer_size);
    printf("  ctx_save_restore      = 0x%016llx  size=%u\n",
            (unsigned long long)a.ctx_save_restore_address, a.ctx_save_restore_size);
    printf("  ctl_stack_size        = %u\n", a.ctl_stack_size);
    return 0;
}
