#ifndef USB_TASK_H
#define USB_TASK_H

#include "main.h"
#include "usbd_cdc_if.h"
#include "CHASSIS_TASK.H" 
#include "stdio.h"
#include "string.h"
#include "usb_device.h"
#include <math.h>
#include "usbd_cdc_if.h"
#include "CONTROL_TASK.h"
#include "RC_TASK.h"

extern remoteInput_t last_usb_crl;
extern remoteInput_t usb_crl;
void USB_TASK(void const * argument);
static int floatToFixed3(char *out, int outSize, float value);
void usbCdcSendFirewater3(float v1, float v2, float v3, float p1);
void usbCdcSendCalibDebug(void);
#endif
