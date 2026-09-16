#include "USB_TASK.h"

void USB_TASK(void const *argument)
{
	(void)argument;
	for (;;)
	{
		osDelay(1000U);
	}
}
