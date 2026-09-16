#ifndef USB_TASK_H
#define USB_TASK_H

#include "main.h"

/* USB protocol processing is owned by CHASSIS_TASK in this build. */
void USB_TASK(void const *argument);

#endif
