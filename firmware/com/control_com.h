#ifndef CONTROL_COM_H
#define CONTROL_COM_H

#include "control_com_wire.h"

#ifdef __cplusplus
extern "C" {
#endif

void ControlCom_Init(void);
void ControlCom_Task(uint32_t now_ms);

void ControlComUart_Init(void);
// -1 means no byte available; -2 invalidates the current receive frame.
int ControlComUart_Read(void);
int ControlComUart_Write(uint8_t byte);

#ifdef __cplusplus
}
#endif

#endif
