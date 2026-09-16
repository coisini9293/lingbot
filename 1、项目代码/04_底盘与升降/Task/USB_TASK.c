#include "USB_TASK.h"
#include "CHASSIS_TASK.H"
remoteInput_t usb_crl;
remoteInput_t last_usb_crl;
void USB_TASK(void const * argument)
{

	for(;;)
  {
		usbCdcProcessRx();
		last_usb_crl.s=usb_crl.s;
		usb_crl = usbCdcGetRemoteInput();
		usbCdcSendCalibDebug();
		
		osDelay(40);
	}
 
}


static int floatToFixed3(char *out, int outSize, float value)
{
    // 把 float 拆成 sign + 整数部分 + 3位小数部分，并处理四舍五入与进位
    int sign = (value < 0.0f) ? -1 : 1;
    float absV = fabsf(value);

    int intPart = (int)absV;
    int fracPart = (int)((absV - (float)intPart) * 1000.0f + 0.5f); // 3位小数四舍五入

    // 处理进位：例如 1.9996 -> fracPart 可能变 1000
    if (fracPart >= 1000)
    {
        intPart += 1;
        fracPart -= 1000;
    }

    // 恢复符号
    if (sign < 0) intPart = -intPart;

    // 输出到 out，返回写入长度
    return snprintf(out, (size_t)outSize, "%d.%03d", intPart, fracPart);
}

void usbCdcSendFirewater3(float v1, float v2, float v3, float v4)
{
    // static: 防止 CDC 异步发送导致局部栈内存被覆盖
    static char txBuf[256];
    char s1[24], s2[24], s3[24], s4[24];

    int n1 = floatToFixed3(s1, sizeof(s1), v1);
    int n2 = floatToFixed3(s2, sizeof(s2), v2);
    int n3 = floatToFixed3(s3, sizeof(s3), v3);
    int n4 = floatToFixed3(s4, sizeof(s4), v4);
	
    if (n1 < 0 || n2 < 0 || n3 < 0 || n4 < 0) return;

    int len = snprintf(txBuf, sizeof(txBuf), "data:%s,%s,%s,%s\n", s1, s2, s3, s4);
    if (len < 0) return;
    if (len > (int)sizeof(txBuf)) len = (int)sizeof(txBuf);

    // 忙就跳过，避免卡死。你也可以做队列重发。
    if (CDC_Transmit_HS((uint8_t*)txBuf, (uint16_t)len) != USBD_OK)
    {
        // USBD_BUSY: 丢这一帧，下一次再发
    }
}

void usbCdcSendCalibDebug(void)
{
    static char txBuf[256];
    int len;

    len = snprintf(txBuf,
                   sizeof(txBuf),
                   "dbg,key8=%u,ry=%u,act=%u,done=%u,spd=%.3f,pos=%.3f,total=%.3f\r\n",
                   (unsigned int)RC_ctrl.KEY8,
                   (unsigned int)RC_ctrl.R_Y,
                   (unsigned int)control_move.lift_calib_active,
                   (unsigned int)control_move.lift_calib_done,
                   (double)control_move.lift_calib_speed,
                   (double)chassis_move.speed_motor[0].Position,
                   (double)control_move.lift_angle_total);
    if (len < 0)
    {
        return;
    }
    if (len > (int)sizeof(txBuf))
    {
        len = (int)sizeof(txBuf);
    }

    if (CDC_Transmit_HS((uint8_t *)txBuf, (uint16_t)len) != USBD_OK)
    {
        return;
    }
}


