#ifndef USB_H
#define USB_H

#include "../efi.h"

/* xHCI event types we consume. */
#define USB_EVT_CS_COMP     0x00000000u
#define USB_EVT_CS_FAILED   0x00000001u
#define USB_EVT_PCI_ERROR   0x00000002u
#define USB_EVT_HC_STATUS   0x00000003u
#define USB_EVT_URB_INT     0x00000004u

/* xHCI command opcodes (subset). */
#define USB_XHCI_CMD_ENABLE     0x00000001u
#define USB_XHCI_CMD_DISABLE    0x00000002u
#define USB_XHCI_CMD_GET_STATUS 0x00000003u
#define USB_XHCI_CMD_RESET      0x00000004u

/* Ring types. */
#define USB_RING_TYPE_EVENT 0x00000001u
#define USB_RING_TYPE_CMD   0x00000002u

 
void usb_init(void);
int  usb_hcd_init(void);
int  usb_ready(void);    

 
int usb_kbd_poll(void);
int usb_mouse_poll(int *dx, int *dy, int *btn);

int usb_msc_present(void);
int usb_printer_present(void);
int usb_xhci_present(void);
int usb_msc_read(int dev, unsigned int lba, void *buf, unsigned int count);
int usb_msc_write(int dev, unsigned int lba, const void *buf, unsigned int count);

#endif
