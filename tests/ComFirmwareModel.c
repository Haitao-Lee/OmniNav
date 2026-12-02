#include "ComFirmwareModel.h"
#include "control_com.h"
#include "control_demo.h"
#include "control_hw.h"
#include <stdlib.h>

static uint64_t now_us, pulse_at, rx_next, tx_next;
static uint32_t active, segments, counts[16], axes[16], dirs[16];
static uint8_t incoming[512], outgoing[512];
static size_t in_pos, in_end, out_end;
static int tx_blocked;

void ControlHw_Init(void)
{
    now_us = pulse_at = active = segments = 0;
    memset(counts, 0, sizeof(counts));
}
uint32_t ControlHw_NowUs(void) { return (uint32_t)now_us; }
int ControlHw_PulseBusy(uint32_t axis)
{
    if (now_us - pulse_at >= 2U * CONTROL_PULSE_WIDTH_US) { active = 0; }
    return active == axis;
}
void ControlHw_SetDirection(uint32_t axis, uint32_t reverse)
{
    if (ControlHw_PulseBusy(CONTROL_AXIS_SCREW) || ControlHw_PulseBusy(CONTROL_AXIS_BELT) ||
        segments >= sizeof(counts) / sizeof(counts[0])) { abort(); }
    counts[segments] = 0;
    axes[segments] = axis;
    dirs[segments++] = reverse;
}
void ControlHw_StartPulse(uint32_t axis)
{
    if (ControlHw_PulseBusy(CONTROL_AXIS_SCREW) || ControlHw_PulseBusy(CONTROL_AXIS_BELT) ||
        !segments || axes[segments - 1U] != axis) { abort(); }
    pulse_at = now_us;
    active = axis;
    ++counts[segments - 1U];
}

void ControlComUart_Init(void) { in_pos = in_end = out_end = rx_next = tx_next = 0; tx_blocked = 0; }
void ComModel_BlockTx(int blocked) { tx_blocked = blocked; }
int ControlComUart_Read(void)
{
    if (in_pos == in_end || now_us < rx_next) { return -1; }
    rx_next = now_us + (10000000U + COM_WIRE_BAUD - 1U) / COM_WIRE_BAUD;
    return incoming[in_pos++];
}
int ControlComUart_Write(uint8_t byte)
{
    if (tx_blocked || now_us < tx_next) { return 0; }
    if (out_end == sizeof(outgoing)) { abort(); }
    tx_next = now_us + (10000000U + COM_WIRE_BAUD - 1U) / COM_WIRE_BAUD;
    outgoing[out_end++] = byte;
    return 1;
}
void ComModel_Reset(void) { Control_Init(); ControlCom_Init(); }
void ComModel_Advance(uint32_t ms)
{
    for (uint32_t step = 0; step < 10U * ms; ++step) {
        now_us += 100;
        ControlCom_Task((uint32_t)(now_us / 1000U));
    }
}
void ComModel_Push(const uint8_t *bytes, size_t size)
{
    if (in_pos == in_end) { in_pos = in_end = 0; }
    if (size > sizeof(incoming) - in_end) { abort(); }
    memcpy(incoming + in_end, bytes, size);
    in_end += size;
}
size_t ComModel_Read(uint8_t *bytes, size_t capacity)
{
    const size_t count = out_end < capacity ? out_end : capacity;
    memcpy(bytes, outgoing, count);
    out_end -= count;
    memmove(outgoing, outgoing + count, out_end);
    return count;
}
uint32_t ComModel_Segment(uint32_t index, uint32_t field)
{
    if (index >= segments) { return 0; }
    return field == 0 ? counts[index] : field == 1 ? axes[index] : dirs[index];
}
