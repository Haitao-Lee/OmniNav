#include "control_com.h"
#include "control_demo.h"
#include "control_motion.h"
#include "control_hw.h"

_Static_assert(CONTROL_SCREW_PULSES_REV == 1600U && CONTROL_SCREW_LEAD_UM == 4000U &&
               CONTROL_BELT_PULSES_REV == 3200U && CONTROL_BELT_TRAVEL_REV_UM == 60000U,
               "Update host display units before changing the mechanism");
_Static_assert(CONTROL_SCREW_TRAVEL_MM == 150U && CONTROL_BELT_MAX_STEPS == 10666U &&
               CONTROL_MAX_CYCLES == 3U, "Update host plan bounds before changing the firmware");

static ComDecoder rx;
static ComFrame tx, cancel_reply;
static uint32_t tx_offset, last_rx_ms, owner, owner_seq, last_lease_ms;
static uint32_t last_fault, retired_token, retired_seq;
static int started, cancel_reply_pending;
static uint32_t jog_stage, jog_start_ms;
static int jogging, jog_cancelled;

void ControlCom_Init(void)
{
    rx.used = 0;
    tx_offset = COM_WIRE_BYTES;
    last_rx_ms = owner = owner_seq = last_lease_ms = last_fault = 0;
    retired_token = retired_seq = 0;
    started = cancel_reply_pending = 0;
    jogging = jog_cancelled = 0;
    jog_stage = jog_start_ms = 0;
    ControlComUart_Init();
}

static void release(void)
{
    retired_token = owner;
    retired_seq = owner_seq;
    owner = owner_seq = 0;
    started = jogging = 0;
}

static uint32_t command(const ComFrame *f, uint32_t now_ms)
{
    const uint32_t op = ComWire_Get(f, COM_W_OP);
    const uint32_t seq = ComWire_Get(f, COM_W_SEQ);
    const uint32_t token = ComWire_Get(f, COM_W_TOKEN);
    if (op < COM_HELLO || op > COM_JOG || !seq || !token) { return COM_BAD_REQUEST; }
    for (unsigned i = op == COM_START ? 11U : op == COM_JOG ? 7U : 5U; i < COM_W_CRC; ++i) {
        if (ComWire_Get(f, i) != 0U) { return COM_BAD_REQUEST; }
    }
    if (op == COM_HELLO || op == COM_STATUS) { return last_fault; }
    if (op == COM_CAPS) { return COM_CAPS_JOG_V3; }
    // A late stop from the current owner is still useful. It can neither
    // start motion nor extend the lease, and must still have the next sequence.
    const uint32_t fresh = op == COM_JOG || jogging ? COM_JOG_FRESH_MS : COM_FRESH_MS;
    if (op != COM_CANCEL && (uint32_t)(now_ms - ComWire_Get(f, COM_W_TICK)) > fresh) {
        return COM_BAD_REQUEST;
    }
    if (op == COM_CLAIM) {
        if (owner || ControlMotion_Busy() || g_control_status == CONTROL_RUNNING) { return COM_BUSY; }
        if (token == retired_token && (seq == retired_seq || seq - retired_seq > INT32_MAX)) {
            return COM_SEQUENCE_ERROR;
        }
        owner = token;
        owner_seq = seq;
        last_lease_ms = now_ms;
        last_fault = COM_OK;
        return COM_OK;
    }
    if (owner != token) {
        // A poll coinciding with completion or expiry still reports the terminal state.
        if (!owner && token == retired_token && op == COM_KEEPALIVE) { return last_fault; }
        return COM_NOT_OWNER;
    }
    const uint32_t next = ComWire_Next(owner_seq);
    // A stop can supersede one unacknowledged request, including one lost on RX.
    // This exception never applies to starting motion or renewing its lease.
    if (seq != next && !(op == COM_CANCEL && seq == ComWire_Next(next))) { return COM_SEQUENCE_ERROR; }
    owner_seq = seq;
    if (op == COM_CANCEL) {
        if (started || jogging) { g_control_command = 3; jog_cancelled = jogging; }
        release();
        return COM_OK;
    }
    if (op == COM_KEEPALIVE) {
        if (!started && !jogging) { return COM_BAD_REQUEST; }
        last_lease_ms = now_ms;
        return COM_OK;
    }
    if (started || jogging || g_control_status == CONTROL_RUNNING || ControlMotion_Busy()) { return COM_BUSY; }
    if (op == COM_JOG) {
        const uint32_t axis = ComWire_Get(f, 5), direction = ComWire_Get(f, 6);
        if ((axis != COM_JOG_SCREW && axis != COM_JOG_BELT) ||
            (direction != COM_FORWARD && direction != COM_REVERSE)) { return COM_BAD_REQUEST; }
        const uint32_t screw = axis == COM_JOG_SCREW;
        const uint32_t invert = screw ? g_control_screw_dir_invert : g_control_belt_dir_invert;
        const uint32_t hz = screw ? 160U : 40U;
        const ControlProfile profile = {screw ? COM_JOG_SCREW_STEPS : COM_JOG_BELT_STEPS, hz, hz, 100U};
        const uint32_t back = direction == COM_REVERSE;
        if (invert > 1U || !ControlMotion_Start(screw ? CONTROL_AXIS_SCREW : CONTROL_AXIS_BELT,
            back ^ invert, back ? -1 : 1, &profile, ControlHw_NowUs())) { return COM_BAD_REQUEST; }
        // The original sequence engine remains idle. Jogging never establishes an absolute zero.
        g_control_reference_valid = g_control_setup_confirmed = g_control_arm = 0;
        g_control_status = CONTROL_IDLE;
        g_control_stage = CONTROL_STAGE_IDLE;
        g_control_cycle = g_control_error = 0;
        jogging = 1;
        jog_cancelled = 0;
        jog_stage = ComWire_JogStage(axis, direction);
        last_lease_ms = jog_start_ms = now_ms;
        return COM_OK;
    }
    if (op != COM_START) { return COM_BAD_REQUEST; }
    jog_stage = 0;
    g_control_screw_distance_mm = ComWire_Get(f, 5);
    g_control_screw_retract_mm = ComWire_Get(f, 6);
    g_control_belt_first_steps = ComWire_Get(f, 7);
    g_control_cycles = ComWire_Get(f, 8);
    g_control_start_delay_ms = ComWire_Get(f, 9);
    g_control_pause_ms = ComWire_Get(f, 10);
    g_control_setup_confirmed = g_control_arm = 1;
    g_control_command = 1;
    last_lease_ms = now_ms;
    return COM_OK;
}

static void reply(ComFrame *out, const ComFrame *f, uint32_t now_ms, uint32_t result)
{
    ComWire_Set(out, COM_W_OP, COM_WIRE_REPLY | ComWire_Get(f, COM_W_OP));
    ComWire_Set(out, COM_W_SEQ, ComWire_Get(f, COM_W_SEQ));
    ComWire_Set(out, COM_W_TOKEN, ComWire_Get(f, COM_W_TOKEN));
    ComWire_Set(out, COM_W_TICK, now_ms);
    ComWire_Set(out, COM_W_RESULT, result);
    ComWire_Set(out, COM_W_OWNER, owner);
    ComWire_Set(out, COM_W_STATUS, jog_stage ? (jogging ? COM_JOGGING :
        jog_cancelled ? COM_JOG_STOPPED : COM_JOG_COMPLETE) : g_control_status);
    ComWire_Set(out, COM_W_STAGE, jog_stage ? jog_stage : g_control_stage);
    ComWire_Set(out, COM_W_CYCLE, g_control_cycle);
    ComWire_Set(out, COM_W_AXIS, g_control_axis);
    ComWire_Set(out, COM_W_SENT, g_control_sent);
    ComWire_Set(out, COM_W_PLANNED, g_control_planned_steps);
    ComWire_Set(out, COM_W_SCREW, g_control_reference_valid ? (uint32_t)g_control_screw_position_steps : 0U);
    ComWire_Set(out, COM_W_BELT, g_control_reference_valid ? (uint32_t)g_control_belt_position_steps : 0U);
    ComWire_Set(out, COM_W_REFERENCE, g_control_reference_valid);
    ComWire_Set(out, COM_W_CONTROL_ERROR, g_control_error);
    ComWire_Finish(out);
}

void ControlCom_Task(uint32_t now_ms)
{
    // Only this transport can set a command in the COM firmware variant.
    g_control_command = 0;
    int expired = owner && ((uint32_t)(now_ms - last_lease_ms) >= (jogging ? COM_JOG_LEASE_MS : COM_LEASE_MS) ||
        (jogging && (uint32_t)(now_ms - jog_start_ms) >= COM_JOG_MAX_MS));
    if (expired) {
        if (started || jogging) {
            g_control_command = 3;
            jog_cancelled = jogging;
            last_fault = COM_LEASE_EXPIRED;
        }
        release();
    }
    if (tx_offset < COM_WIRE_BYTES && ControlComUart_Write(tx.bytes[tx_offset])) { ++tx_offset; }
    if (tx_offset == COM_WIRE_BYTES && cancel_reply_pending) {
        tx = cancel_reply;
        tx_offset = 0;
        cancel_reply_pending = 0;
    }
    if ((uint32_t)(now_ms - last_rx_ms) >= 50U) { rx.used = 0; }

    ComFrame request;
    int accepted = 0;
    for (unsigned i = 0; i < 4U; ++i) {
        int b = ControlComUart_Read();
        if (b == -2) { rx.used = 0; }
        if (b < 0) { break; }
        last_rx_ms = now_ms;
        if (ComWire_Feed(&rx, (uint8_t)b, &request)) {
            uint32_t op = ComWire_Get(&request, COM_W_OP);
            if (op & COM_WIRE_REPLY) { continue; }
            if (tx_offset == COM_WIRE_BYTES ||
                (op == COM_CANCEL && owner && ComWire_Get(&request, COM_W_TOKEN) == owner)) {
                accepted = 1;
                break;
            }
        }
    }
    uint32_t result = COM_LEASE_EXPIRED;
    if (accepted && !expired) { result = command(&request, now_ms); }
    int requested_start = g_control_command == 1U;
    Control_Task();
    if (requested_start) {
        started = g_control_status == CONTROL_RUNNING;
        if (!started) {
            g_control_setup_confirmed = 0;
            release();
            result = COM_INVALID_PLAN;
        }
    }
    if (started && g_control_status != CONTROL_RUNNING) { release(); }
    if (jogging && !ControlMotion_Busy()) { release(); }
    if (accepted && tx_offset == COM_WIRE_BYTES) {
        reply(&tx, &request, now_ms, result);
        tx_offset = 0;
    } else if (accepted && result == COM_OK) {
        // Finish the previous frame intact, then send the stop acknowledgement.
        reply(&cancel_reply, &request, now_ms, result);
        cancel_reply_pending = 1;
    }
}
