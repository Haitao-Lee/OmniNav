#ifndef CONTROL_COM_WIRE_H
#define CONTROL_COM_WIRE_H

#include <stdint.h>
#include <string.h>

// Version 2 requires prioritised cancellation on the target.
enum {
    COM_WIRE_BYTES = 72, COM_WIRE_BAUD = 57600,
    COM_W_MAGIC = 0, COM_W_OP, COM_W_SEQ, COM_W_TOKEN, COM_W_TICK,
    COM_W_RESULT, COM_W_OWNER, COM_W_STATUS, COM_W_STAGE, COM_W_CYCLE,
    COM_W_AXIS, COM_W_SENT, COM_W_PLANNED, COM_W_SCREW, COM_W_BELT,
    COM_W_REFERENCE, COM_W_CONTROL_ERROR, COM_W_CRC
};
#define COM_WIRE_MAGIC UINT32_C(0x32434d4f)
#define COM_WIRE_REPLY UINT32_C(0x80000000)

enum { COM_HELLO = 1, COM_STATUS, COM_CLAIM, COM_START, COM_KEEPALIVE, COM_CANCEL, COM_CAPS, COM_JOG };
// CAPS is read-only. A v2 board answers BAD_REQUEST; v3 returns the tag only for CAPS.
#define COM_CAPS_JOG_V3 UINT32_C(0x4a4f4703)
enum { COM_JOG_SCREW = 1, COM_JOG_BELT = 2, COM_FORWARD = 1, COM_REVERSE = 2 };
enum { COM_JOGGING = 5, COM_JOG_COMPLETE = 6, COM_JOG_STOPPED = 7, COM_JOG_STAGE_FIRST = 10 };
enum { COM_JOG_SCREW_STEPS = 200, COM_JOG_BELT_STEPS = 40,
       COM_JOG_LEASE_MS = 250, COM_JOG_FRESH_MS = 160, COM_JOG_MAX_MS = 1500 };
static inline uint32_t ComWire_JogStage(uint32_t axis, uint32_t direction) {
    return COM_JOG_STAGE_FIRST + 2U * (axis - 1U) + direction - 1U;
}
enum {
    COM_OK, COM_BAD_REQUEST, COM_BUSY, COM_NOT_OWNER, COM_INVALID_PLAN,
    COM_LEASE_EXPIRED, COM_SEQUENCE_ERROR
};
enum { COM_LEASE_MS = 750, COM_FRESH_MS = 300 };

typedef struct { uint8_t bytes[COM_WIRE_BYTES]; } ComFrame;
typedef struct { ComFrame frame; uint8_t used; } ComDecoder;

static inline uint32_t ComWire_Get(const ComFrame *f, unsigned word)
{
    const uint8_t *p = f->bytes + word * 4U;
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline void ComWire_Set(ComFrame *f, unsigned word, uint32_t value)
{
    uint8_t *p = f->bytes + word * 4U;
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static inline uint32_t ComWire_Crc(const ComFrame *f)
{
    static const uint32_t table[16] = {
        0x00000000U, 0x1db71064U, 0x3b6e20c8U, 0x26d930acU,
        0x76dc4190U, 0x6b6b51f4U, 0x4db26158U, 0x5005713cU,
        0xedb88320U, 0xf00f9344U, 0xd6d6a3e8U, 0xcb61b38cU,
        0x9b64c2b0U, 0x86d3d2d4U, 0xa00ae278U, 0xbdbdf21cU
    };
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < COM_W_CRC * 4U; ++i) {
        crc ^= f->bytes[i];
        crc = (crc >> 4) ^ table[crc & 15U];
        crc = (crc >> 4) ^ table[crc & 15U];
    }
    return ~crc;
}

static inline void ComWire_Finish(ComFrame *f)
{
    ComWire_Set(f, COM_W_MAGIC, COM_WIRE_MAGIC);
    ComWire_Set(f, COM_W_CRC, ComWire_Crc(f));
}

static inline uint32_t ComWire_Next(uint32_t seq)
{
    return seq == UINT32_MAX ? 1U : seq + 1U;
}

static inline int ComWire_Feed(ComDecoder *d, uint8_t byte, ComFrame *out)
{
    static const uint8_t magic[] = {(uint8_t)COM_WIRE_MAGIC, (uint8_t)(COM_WIRE_MAGIC >> 8),
                                    (uint8_t)(COM_WIRE_MAGIC >> 16), (uint8_t)(COM_WIRE_MAGIC >> 24)};
    if (d->used < sizeof(magic) && byte != magic[d->used]) {
        d->used = 0;
        if (byte != magic[0]) { return 0; }
    }
    d->frame.bytes[d->used++] = byte;
    if (d->used < COM_WIRE_BYTES) { return 0; }
    d->used = 0;
    if (ComWire_Get(&d->frame, COM_W_CRC) == ComWire_Crc(&d->frame)) {
        *out = d->frame;
        return 1;
    }
    // Recover a good frame swallowed by a truncated or corrupt prefix.
    for (unsigned i = 1; i < COM_WIRE_BYTES; ++i) {
        unsigned left = COM_WIRE_BYTES - i;
        if (memcmp(d->frame.bytes + i, magic, left < sizeof(magic) ? left : sizeof(magic)) == 0) {
            memmove(d->frame.bytes, d->frame.bytes + i, left);
            d->used = (uint8_t)left;
            break;
        }
    }
    return 0;
}

#endif
