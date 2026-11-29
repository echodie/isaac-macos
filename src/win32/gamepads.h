#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum GamepadKind { GAMEPAD_AXIS, GAMEPAD_POV, GAMEPAD_BUTTON } GamepadKind;

typedef struct GamepadObject {
    GamepadKind kind;
    uint16_t page, usage;
    int32_t minimum, maximum;
} GamepadObject;

typedef struct GamepadInfo {
    uint32_t id;
    uint16_t vendor, product, version;
    bool xinput;
    char name[128];
} GamepadInfo;

typedef struct GamepadEvent {
    uint32_t object, sequence, time;
    int32_t value;
} GamepadEvent;

typedef struct GamepadState {
    uint16_t buttons;
    uint8_t left_trigger, right_trigger;
    int16_t thumbs[4];
} GamepadState;

typedef struct Gamepad Gamepad;

// on main, before the game looks for pads
void gamepads_start(void);
void gamepads_set_active(bool active);

size_t gamepads_list(GamepadInfo *out, size_t room);

Gamepad *gamepad_open(uint32_t id);
void gamepad_close(Gamepad *pad);

const GamepadInfo *gamepad_info(const Gamepad *pad);
const GamepadObject *gamepad_objects(const Gamepad *pad, size_t *count);
bool gamepad_connected(Gamepad *pad);

void gamepad_values(Gamepad *pad, int32_t *values);

uint32_t gamepad_sequence(Gamepad *pad);
size_t gamepad_events(Gamepad *pad, uint32_t after, GamepadEvent *out, size_t room, bool *lost);

GamepadState gamepad_state(Gamepad *pad);

void gamepad_rumble(Gamepad *pad, uint16_t low, uint16_t high);

// IG_ marks xinput devices, like on windows
void gamepad_path(const GamepadInfo *info, char *path, size_t size);
