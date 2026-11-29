#include <string.h>

#include "gamepads.h"
#include "win32.h"

// xinput 1.4 for the pads windows drives with it; a pad keeps its user index until it goes
enum { SLOTS = 4, ERROR_DEVICE_NOT_CONNECTED = 1167, ERROR_BAD_ARGUMENTS = 160, GUIDE = 0x400 };

typedef struct Slot {
    Gamepad *pad;
    uint32_t id, packet;
    GamepadState last;
} Slot;

static Slot g_slots[SLOTS];

static void sync(void)
{
    for (int i = 0; i < SLOTS; i++)
        if (g_slots[i].pad && !gamepad_connected(g_slots[i].pad)) {
            gamepad_close(g_slots[i].pad);
            g_slots[i] = (Slot){0};
        }

    GamepadInfo list[16];
    size_t count = gamepads_list(list, 16);

    for (size_t i = 0; i < count; i++) {
        bool slotted = !list[i].xinput;

        for (int k = 0; k < SLOTS && !slotted; k++)
            slotted = g_slots[k].pad && g_slots[k].id == list[i].id;

        for (int k = 0; k < SLOTS && !slotted; k++)
            if (!g_slots[k].pad && (g_slots[k].pad = gamepad_open(list[i].id))) {
                g_slots[k].id = list[i].id;
                slotted = true;
            }
    }
}

static Slot *slot_of(uint32_t index)
{
    sync();
    return index < SLOTS && g_slots[index].pad ? &g_slots[index] : 0;
}

// XINPUT_STATE: packet number (changes with the state), buttons, triggers, thumbs
static uint32_t get_state(uint32_t index, uint32_t state, bool guide)
{
    Slot *slot = slot_of(index);

    if (!slot)
        return ERROR_DEVICE_NOT_CONNECTED;

    GamepadState gamepad = gamepad_state(slot->pad);

    if (memcmp(&gamepad, &slot->last, sizeof gamepad)) {
        slot->last = gamepad;
        slot->packet++;
    }

    st32(state, slot->packet);
    st16(state + 4, guide ? gamepad.buttons : gamepad.buttons & ~GUIDE);
    st8(state + 6, gamepad.left_trigger);
    st8(state + 7, gamepad.right_trigger);
    for (uint32_t i = 0; i < 4; i++)
        st16(state + 8 + 2 * i, (uint16_t)gamepad.thumbs[i]);

    return 0;
}

STDCALL(xinput, XInputGetState, uint32_t index, uint32_t state) { return get_state(index, state, false); }
STDCALL(xinput, XInputGetStateEx, uint32_t index, uint32_t state) { return get_state(index, state, true); }

STDCALL(xinput, XInputSetState, uint32_t index, uint32_t vibration)
{
    Slot *slot = slot_of(index);

    if (!slot)
        return ERROR_DEVICE_NOT_CONNECTED;

    gamepad_rumble(slot->pad, ld16(vibration), ld16(vibration + 2));
    return 0;
}

// XINPUT_CAPABILITIES: gamepad, flags, resolution of each control and both motors
static uint32_t capabilities(uint32_t index, uint32_t flags, uint32_t out, const Slot **found)
{
    if (flags & ~1u)
        return ERROR_BAD_ARGUMENTS;

    const Slot *slot = slot_of(index);

    if (!slot)
        return ERROR_DEVICE_NOT_CONNECTED;

    memset(text(out), 0, 20);
    st8(out, 1);
    st8(out + 1, 1);
    st16(out + 4, 0xf7ff);
    st8(out + 6, 0xff);
    st8(out + 7, 0xff);
    for (uint32_t i = 0; i < 4; i++)
        st16(out + 8 + 2 * i, 0xffc0);
    st16(out + 16, 0xffff);
    st16(out + 18, 0xffff);

    *found = slot;
    return 0;
}

STDCALL(xinput, XInputGetCapabilities, uint32_t index, uint32_t flags, uint32_t out)
{
    const Slot *slot;
    return capabilities(index, flags, out, &slot);
}

// the _EX version adds vendor, product, version
STDCALL(xinput, XInputGetCapabilitiesEx, uint32_t unknown, uint32_t index, uint32_t flags, uint32_t out)
{
    const Slot *slot;
    uint32_t error = capabilities(index, flags, out, &slot);

    if (error)
        return error;

    const GamepadInfo *info = gamepad_info(slot->pad);
    memset(text(out + 20), 0, 12);
    st16(out + 20, info->vendor);
    st16(out + 22, info->product);
    st16(out + 24, info->version);
    return 0;
}
