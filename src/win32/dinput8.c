#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gamepads.h"
#include "win32.h"

// directinput 8 for the pads windows reads through it (sony, nintendo); xinput pads are left to
// xinput, as the game's own check expects
enum {
    DI_OK = 0,
    DI_NOEFFECT = 1,
    DI_BUFFEROVERFLOW = 1,
    DIERR_UNSUPPORTED = 0x80004001,
    DIERR_NOINTERFACE = 0x80004002,
    DIERR_INVALIDPARAM = 0x80070057,
    DIERR_NOTACQUIRED = 0x8007000c,
    DIERR_INPUTLOST = 0x8007001e,
    DIERR_ACQUIRED = 0x800700aa,
    DIERR_OBJECTNOTFOUND = 0x80070002,
    DIERR_DEVICENOTREG = 0x80040154,
    DIERR_UNPLUGGED = 0x80040209,
    DIERR_NOTBUFFERED = 0x80040207,
};

enum {
    DIDFT_ABSAXIS = 0x02,
    DIDFT_PSHBUTTON = 0x04,
    DIDFT_POV = 0x10,
    DIDFT_TYPEMASK = 0xff,
    DIDFT_ANYINSTANCE = 0x00ffff00,
    DIDOI_ASPECTPOSITION = 0x100,
    DIDOI_ASPECTMASK = 0xf00,
    DIPH_DEVICE = 0,
    DIPH_BYOFFSET = 1,
    DIPH_BYID = 2,
    DIPROP_BUFFERSIZE = 1,
    DIPROP_RANGE = 4,
    DIPROP_DEADZONE = 5,
    DI8DEVCLASS_ALL = 0,
    DI8DEVCLASS_GAMECTRL = 4,
    DIEDFL_FORCEFEEDBACK = 0x100,
    DISCL_NONEXCLUSIVE = 2,
    DISCL_BACKGROUND = 8,
    DI8DEVTYPE_GAMEPAD = 0x15,
    DI8DEVTYPEGAMEPAD_STANDARD = 2,
    DIDEVTYPE_HID = 0x10000,
};

typedef struct Guid {
    uint32_t a;
    uint16_t b, c;
    uint8_t d[8];
} Guid;

#define INPUT_GUID(first) {first, 0xc9f3, 0x11cf, {0xbf, 0xc7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}}

static const Guid GUID_XAxis = INPUT_GUID(0xa36d02e0), GUID_YAxis = INPUT_GUID(0xa36d02e1),
                  GUID_ZAxis = INPUT_GUID(0xa36d02e2), GUID_RxAxis = INPUT_GUID(0xa36d02f4),
                  GUID_RyAxis = INPUT_GUID(0xa36d02f5), GUID_RzAxis = INPUT_GUID(0xa36d02e3),
                  GUID_Slider = INPUT_GUID(0xa36d02e4), GUID_Button = INPUT_GUID(0xa36d02f0),
                  GUID_POV = INPUT_GUID(0xa36d02f2), GUID_Unknown = INPUT_GUID(0xa36d02f3);

static const Guid IID_IUnknown = {0, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const Guid IID_IDirectInput8A = {0xbf798030, 0x483a, 0x4da2, {0xaa, 0x99, 0x5d, 0x64, 0xed, 0x36, 0x97, 0x00}};
static const Guid IID_IDirectInputDevice8A = {0x54d41080, 0xdc15, 0x4833, {0xa4, 0x1b, 0x74, 0x8f, 0x73, 0xa3, 0x81, 0x79}};

static bool guid_is(uint32_t guest, const Guid *guid) { return guest && !memcmp(text(guest), guid, sizeof *guid); }

// instance guid stays fixed while connected; product guid in dinput's hid form
static Guid instance_of(const GamepadInfo *info)
{
    return (Guid){info->id, info->vendor, info->product, {0x80, 0x5d, 'H', 'I', 'D', 'I', 'N', 'S'}};
}

static Guid product_of(const GamepadInfo *info)
{
    return (Guid){info->vendor | (uint32_t)info->product << 16, 0, 0, {0, 0, 'P', 'I', 'D', 'V', 'I', 'D'}};
}

static const Guid *type_guid(const GamepadObject *object)
{
    if (object->kind == GAMEPAD_BUTTON)
        return &GUID_Button;
    if (object->kind == GAMEPAD_POV)
        return &GUID_POV;

    switch (object->page << 16 | object->usage) {
    case 0x10030:
    case 0x200c8:
        return &GUID_XAxis;
    case 0x10031:
    case 0x200c4:
        return &GUID_YAxis;
    case 0x10032:
        return &GUID_ZAxis;
    case 0x10033:
        return &GUID_RxAxis;
    case 0x10034:
        return &GUID_RyAxis;
    case 0x10035:
    case 0x200c5:
    case 0x200ba:
        return &GUID_RzAxis;
    case 0x10036:
    case 0x10037:
    case 0x10038:
    case 0x200bb:
        return &GUID_Slider;
    default:
        return &GUID_Unknown;
    }
}

static const char *type_name(const GamepadObject *object)
{
    static const char *const names[] = {"X Axis", "Y Axis", "Z Axis", "X Rotation", "Y Rotation", "Z Rotation",
                                        "Slider", "Dial", "Wheel", "Hat Switch"};

    if (object->page == 1 && object->usage >= 0x30 && object->usage <= 0x39)
        return names[object->usage - 0x30];

    return object->page == 2 ? "Simulation Control" : 0;
}

//

typedef struct Device {
    Gamepad *pad;
    uint32_t object, references;
    size_t count;
    const GamepadObject *objects;
    uint32_t *types;
    int32_t *offsets, *low, *high;
    uint32_t data_size, *povs, pov_count;
    bool formatted, acquired;
    uint32_t buffer_size, read;
} Device;

static Device **g_devices;
static size_t g_device_count;

static Device *device_of(uint32_t object)
{
    uint32_t index = ld32(object + 8);
    return index && index <= g_device_count ? g_devices[index - 1] : 0;
}

static uint32_t guest_object(uint32_t vtable)
{
    uint32_t object = rt_calloc(1, 12);
    st32(object, vtable);
    st32(object + 4, 1);
    return object;
}

// buttons count from 0; axes and hats are numbered separately, in device order
static void describe(Device *device)
{
    uint32_t axes = 0, povs = 0, buttons = 0;

    device->types = calloc(device->count, sizeof *device->types);
    device->offsets = calloc(device->count, sizeof *device->offsets);
    device->low = calloc(device->count, sizeof *device->low);
    device->high = calloc(device->count, sizeof *device->high);

    for (size_t i = 0; i < device->count; i++) {
        const GamepadObject *object = &device->objects[i];

        device->offsets[i] = -1;
        device->high[i] = 0xffff;

        if (object->kind == GAMEPAD_AXIS && type_name(object))
            device->types[i] = DIDFT_ABSAXIS | axes++ << 8;
        else if (object->kind == GAMEPAD_POV)
            device->types[i] = DIDFT_POV | povs++ << 8;
        else if (object->kind == GAMEPAD_BUTTON && object->page == 9)
            device->types[i] = DIDFT_PSHBUTTON | buttons++ << 8;
    }
}

static uint32_t value_of(const Device *device, size_t i, int32_t raw)
{
    const GamepadObject *object = &device->objects[i];

    if (object->kind == GAMEPAD_BUTTON)
        return raw ? 0x80 : 0;

    if (object->kind == GAMEPAD_POV)
        return raw < object->minimum || raw > object->maximum
                   ? 0xffffffff
                   : (uint32_t)((int64_t)(raw - object->minimum) * 36000 / (object->maximum - object->minimum + 1));

    if (object->maximum == object->minimum)
        return (uint32_t)raw;

    int64_t span = (int64_t)object->maximum - object->minimum;
    int64_t scaled = ((int64_t)raw - object->minimum) * ((int64_t)device->high[i] - device->low[i]);
    return (uint32_t)(device->low[i] + (scaled + span / 2) / span);
}

//

#define METHOD(name, ...) \
    static uint32_t name##_(Cpu *c __VA_OPT__(,) __VA_ARGS__); \
    static void name(Cpu *c) { stdcall_return(c, name##_(c ARGS(COUNT(__VA_ARGS__))), COUNT(__VA_ARGS__)); } \
    static uint32_t name##_(__attribute__((unused)) Cpu *c __VA_OPT__(,) __VA_ARGS__)

#define MISSING(interface, name) \
    static void missing_##interface##_##name(Cpu *c) { rt_fatal("dinput8 " #interface "::" #name " is not implemented"); }

static uint32_t g_device_vtable;

METHOD(device_query_interface, uint32_t self, uint32_t iid, uint32_t out)
{
    if (!guid_is(iid, &IID_IDirectInputDevice8A) && !guid_is(iid, &IID_IUnknown)) {
        st32(out, 0);
        return DIERR_NOINTERFACE;
    }

    st32(self + 4, ld32(self + 4) + 1);
    st32(out, self);
    return DI_OK;
}

METHOD(device_add_ref, uint32_t self)
{
    st32(self + 4, ld32(self + 4) + 1);
    return ld32(self + 4);
}

METHOD(device_release, uint32_t self)
{
    uint32_t references = ld32(self + 4) - 1;
    st32(self + 4, references);

    if (!references) {
        Device *device = device_of(self);

        g_devices[ld32(self + 8) - 1] = 0;
        gamepad_close(device->pad);
        free(device->types), free(device->offsets), free(device->low), free(device->high), free(device->povs);
        free(device);
        rt_free(self);
    }

    return references;
}

// DIDEVICEOBJECTINSTANCEA: name at 32, hid usage page and usage at 304 and 306
METHOD(device_enum_objects, uint32_t self, uint32_t callback, uint32_t reference, uint32_t flags)
{
    Device *device = device_of(self);
    uint32_t instance = rt_calloc(1, 316);

    for (size_t i = 0; i < device->count; i++) {
        uint32_t type = device->types[i];

        if (!type || ((flags & DIDFT_TYPEMASK) && !(type & flags & DIDFT_TYPEMASK)))
            continue;

        const GamepadObject *object = &device->objects[i];
        char name[64];

        if (object->kind == GAMEPAD_BUTTON)
            snprintf(name, sizeof name, "Button %u", type >> 8);
        else
            snprintf(name, sizeof name, "%s", type_name(object) ? type_name(object) : "Hat Switch");

        memset(text(instance), 0, 316);
        st32(instance, 316);
        memcpy(text(instance + 4), type_guid(object), 16);
        st32(instance + 20, device->offsets[i] >= 0 ? (uint32_t)device->offsets[i] : 4 * (uint32_t)i);
        st32(instance + 24, type);
        st32(instance + 28, object->kind == GAMEPAD_AXIS ? DIDOI_ASPECTPOSITION : 0);
        strcpy(text(instance + 32), name);
        st16(instance + 304, object->page);
        st16(instance + 306, object->usage);

        const uint32_t args[] = {instance, reference};
        if (!win32_call(c, callback, 0, false, 2, args))
            break;
    }

    rt_free(instance);
    return DI_OK;
}

// DIPROPHEADER: size, header size, object, how
static bool names(const Device *device, size_t i, uint32_t object, uint32_t how)
{
    if (!device->types[i])
        return false;

    return how == DIPH_DEVICE || (how == DIPH_BYID && (object & ~0xff000000u) == device->types[i]) ||
           (how == DIPH_BYOFFSET && device->offsets[i] == (int32_t)object);
}

METHOD(device_set_property, uint32_t self, uint32_t property, uint32_t header)
{
    Device *device = device_of(self);
    uint32_t object = ld32(header + 8), how = ld32(header + 12);

    switch (property) {
    case DIPROP_BUFFERSIZE:
        if (device->acquired)
            return DIERR_ACQUIRED;
        device->buffer_size = ld32(header + 16);
        return DI_OK;

    case DIPROP_RANGE: {
        bool found = false;

        for (size_t i = 0; i < device->count; i++)
            if (device->objects[i].kind == GAMEPAD_AXIS && names(device, i, object, how)) {
                device->low[i] = (int32_t)ld32(header + 16);
                device->high[i] = (int32_t)ld32(header + 20);
                found = true;
            }

        return found ? DI_OK : DIERR_OBJECTNOTFOUND;
    }

    case DIPROP_DEADZONE:
        return ld32(header + 16) ? DIERR_UNSUPPORTED : DI_OK;

    default:
        return DIERR_UNSUPPORTED;
    }
}

METHOD(device_acquire, uint32_t self)
{
    Device *device = device_of(self);

    if (!device->formatted)
        return DIERR_INVALIDPARAM;
    if (!gamepad_connected(device->pad))
        return DIERR_UNPLUGGED;
    if (device->acquired)
        return DI_NOEFFECT;

    device->acquired = true;
    device->read = gamepad_sequence(device->pad);
    return DI_OK;
}

METHOD(device_unacquire, uint32_t self)
{
    Device *device = device_of(self);
    bool acquired = device->acquired;

    device->acquired = false;
    return acquired ? DI_OK : DI_NOEFFECT;
}

static uint32_t usable(Device *device)
{
    if (!device->acquired)
        return DIERR_NOTACQUIRED;

    if (!gamepad_connected(device->pad)) {
        device->acquired = false;
        return DIERR_INPUTLOST;
    }

    return DI_OK;
}

METHOD(device_poll, uint32_t self)
{
    uint32_t error = usable(device_of(self));
    return error ? error : DI_NOEFFECT;
}

METHOD(device_get_device_state, uint32_t self, uint32_t size, uint32_t data)
{
    Device *device = device_of(self);
    uint32_t error = usable(device);

    if (error)
        return error;
    if (size != device->data_size)
        return DIERR_INVALIDPARAM;

    int32_t *values = malloc((device->count + 1) * sizeof *values);
    gamepad_values(device->pad, values);

    memset(text(data), 0, size);
    for (uint32_t i = 0; i < device->pov_count; i++)
        st32(data + device->povs[i], 0xffffffff);

    for (size_t i = 0; i < device->count; i++) {
        if (device->offsets[i] < 0)
            continue;

        uint32_t at = data + (uint32_t)device->offsets[i];
        uint32_t value = value_of(device, i, values[i]);

        if (device->objects[i].kind == GAMEPAD_BUTTON)
            st8(at, (uint8_t)value);
        else
            st32(at, value);
    }

    free(values);
    return DI_OK;
}

// DIDEVICEOBJECTDATA: offset, data, time in ms, sequence, app data (dx > 3). a full buffer drops
// the newest
METHOD(device_get_device_data, uint32_t self, uint32_t size, uint32_t data, uint32_t count, uint32_t flags)
{
    Device *device = device_of(self);
    uint32_t error = usable(device);

    if (error)
        return error;
    if (size != 16 && size != 20)
        return DIERR_INVALIDPARAM;
    if (!device->buffer_size)
        return DIERR_NOTBUFFERED;

    GamepadEvent *events = malloc(256 * sizeof *events);
    bool lost = false, peek = flags & 1;
    size_t available = gamepad_events(device->pad, device->read, events, 256, &lost), kept = 0;
    uint32_t last = available ? events[available - 1].sequence : device->read;

    for (size_t i = 0; i < available; i++)
        if (device->offsets[events[i].object] >= 0) {
            if (kept == device->buffer_size) {
                lost = true;
                break;
            }
            events[kept++] = events[i];
        }

    uint32_t room = ld32(count);
    uint32_t taken = !data && peek ? (uint32_t)kept : kept < room ? (uint32_t)kept : room;

    for (uint32_t i = 0; data && i < taken; i++) {
        const GamepadEvent *event = &events[i];
        uint32_t at = data + i * size;

        st32(at, (uint32_t)device->offsets[event->object]);
        st32(at + 4, value_of(device, event->object, event->value));
        st32(at + 8, event->time);
        st32(at + 12, event->sequence);
        if (size == 20)
            st32(at + 16, 0xffffffff);
    }

    if (!peek && taken == kept)
        device->read = last;
    else if (!peek && taken)
        device->read = events[taken - 1].sequence;

    free(events);
    st32(count, taken);
    return lost ? DI_BUFFEROVERFLOW : DI_OK;
}

// DIDATAFORMAT entries: guid pointer, offset, types, aspect. each takes the first free object that
// fits
METHOD(device_set_data_format, uint32_t self, uint32_t format)
{
    Device *device = device_of(self);

    if (device->acquired)
        return DIERR_ACQUIRED;
    if (ld32(format + 4) != 16)
        return DIERR_INVALIDPARAM;

    uint32_t count = ld32(format + 16), objects = ld32(format + 20);

    device->data_size = ld32(format + 12);
    device->pov_count = 0;
    free(device->povs);
    device->povs = calloc(count + 1, sizeof *device->povs);

    for (size_t i = 0; i < device->count; i++)
        device->offsets[i] = -1;

    for (uint32_t k = 0; k < count; k++) {
        uint32_t entry = objects + 16 * k;
        uint32_t guid = ld32(entry), offset = ld32(entry + 4), type = ld32(entry + 8), aspect = ld32(entry + 12);

        if (type & DIDFT_POV)
            device->povs[device->pov_count++] = offset;

        for (size_t i = 0; i < device->count; i++) {
            uint32_t own = device->types[i];

            if (!own || device->offsets[i] >= 0 || !(own & type & DIDFT_TYPEMASK))
                continue;
            if ((type & DIDFT_ANYINSTANCE) != DIDFT_ANYINSTANCE && (type & DIDFT_ANYINSTANCE) != (own & DIDFT_ANYINSTANCE))
                continue;
            if (guid && memcmp(text(guid), type_guid(&device->objects[i]), 16))
                continue;
            if ((aspect & DIDOI_ASPECTMASK) &&
                (aspect & DIDOI_ASPECTMASK) != (device->objects[i].kind == GAMEPAD_AXIS ? DIDOI_ASPECTPOSITION : 0))
                continue;

            device->offsets[i] = (int32_t)offset;
            break;
        }
    }

    device->formatted = true;
    return DI_OK;
}

METHOD(device_set_cooperative_level, uint32_t self, uint32_t window, uint32_t flags)
{
    if (flags != (DISCL_NONEXCLUSIVE | DISCL_BACKGROUND))
        rt_fatal("dinput8 cooperative level 0x%x is not implemented", flags);

    return DI_OK;
}

MISSING(device, GetCapabilities)
MISSING(device, GetProperty)
MISSING(device, SetEventNotification)
MISSING(device, GetObjectInfo)
MISSING(device, GetDeviceInfo)
MISSING(device, RunControlPanel)
MISSING(device, Initialize)
MISSING(device, CreateEffect)
MISSING(device, EnumEffects)
MISSING(device, GetEffectInfo)
MISSING(device, GetForceFeedbackState)
MISSING(device, SendForceFeedbackCommand)
MISSING(device, EnumCreatedEffectObjects)
MISSING(device, Escape)
MISSING(device, SendDeviceData)
MISSING(device, EnumEffectsInFile)
MISSING(device, WriteEffectToFile)
MISSING(device, BuildActionMap)
MISSING(device, SetActionMap)
MISSING(device, GetImageInfo)

static uint32_t vtable(Lifted *const *methods, size_t count)
{
    uint32_t table = rt_malloc((uint32_t)(4 * count));

    for (size_t i = 0; i < count; i++)
        st32(table + 4 * (uint32_t)i, rt_token(methods[i]));

    return table;
}

static uint32_t device_vtable(void)
{
    static Lifted *const methods[] = {
        device_query_interface,
        device_add_ref,
        device_release,
        missing_device_GetCapabilities,
        device_enum_objects,
        missing_device_GetProperty,
        device_set_property,
        device_acquire,
        device_unacquire,
        device_get_device_state,
        device_get_device_data,
        device_set_data_format,
        missing_device_SetEventNotification,
        device_set_cooperative_level,
        missing_device_GetObjectInfo,
        missing_device_GetDeviceInfo,
        missing_device_RunControlPanel,
        missing_device_Initialize,
        missing_device_CreateEffect,
        missing_device_EnumEffects,
        missing_device_GetEffectInfo,
        missing_device_GetForceFeedbackState,
        missing_device_SendForceFeedbackCommand,
        missing_device_EnumCreatedEffectObjects,
        missing_device_Escape,
        device_poll,
        missing_device_SendDeviceData,
        missing_device_EnumEffectsInFile,
        missing_device_WriteEffectToFile,
        missing_device_BuildActionMap,
        missing_device_SetActionMap,
        missing_device_GetImageInfo,
    };

    if (!g_device_vtable)
        g_device_vtable = vtable(methods, sizeof methods / sizeof *methods);

    return g_device_vtable;
}

//

METHOD(input_query_interface, uint32_t self, uint32_t iid, uint32_t out)
{
    if (!guid_is(iid, &IID_IDirectInput8A) && !guid_is(iid, &IID_IUnknown)) {
        st32(out, 0);
        return DIERR_NOINTERFACE;
    }

    st32(self + 4, ld32(self + 4) + 1);
    st32(out, self);
    return DI_OK;
}

METHOD(input_add_ref, uint32_t self)
{
    st32(self + 4, ld32(self + 4) + 1);
    return ld32(self + 4);
}

METHOD(input_release, uint32_t self)
{
    uint32_t references = ld32(self + 4) - 1;
    st32(self + 4, references);

    if (!references)
        rt_free(self);

    return references;
}

static size_t controllers(GamepadInfo *list, size_t room)
{
    size_t count = gamepads_list(list, room), kept = 0;

    for (size_t i = 0; i < count; i++)
        if (!list[i].xinput)
            list[kept++] = list[i];

    return kept;
}

METHOD(input_create_device, uint32_t self, uint32_t guid, uint32_t out, uint32_t outer)
{
    GamepadInfo list[16];
    size_t count = controllers(list, 16);

    st32(out, 0);

    for (size_t i = 0; i < count; i++) {
        Guid instance = instance_of(&list[i]);

        if (!guid_is(guid, &instance))
            continue;

        Gamepad *pad = gamepad_open(list[i].id);
        if (!pad)
            break;

        Device *device = calloc(1, sizeof *device);
        device->pad = pad;
        device->objects = gamepad_objects(pad, &device->count);
        describe(device);

        g_devices = realloc(g_devices, (g_device_count + 1) * sizeof *g_devices);
        g_devices[g_device_count++] = device;

        device->object = guest_object(device_vtable());
        st32(device->object + 8, (uint32_t)g_device_count);
        st32(out, device->object);
        return DI_OK;
    }

    return DIERR_DEVICENOTREG;
}

// DIDEVICEINSTANCEA: guids, type, two 260-char names, ff driver, hid usage
METHOD(input_enum_devices, uint32_t self, uint32_t type, uint32_t callback, uint32_t reference, uint32_t flags)
{
    if (type != DI8DEVCLASS_GAMECTRL && type != DI8DEVCLASS_ALL)
        rt_fatal("dinput8 enumeration of device class %u is not implemented", type);

    if (flags & DIEDFL_FORCEFEEDBACK)
        return DI_OK;

    GamepadInfo list[16];
    size_t count = controllers(list, 16);
    uint32_t instance = rt_calloc(1, 580);

    for (size_t i = 0; i < count; i++) {
        Guid guid = instance_of(&list[i]), product = product_of(&list[i]);
        memset(text(instance), 0, 580);
        st32(instance, 580);
        memcpy(text(instance + 4), &guid, 16);
        memcpy(text(instance + 20), &product, 16);
        st32(instance + 36, DI8DEVTYPE_GAMEPAD | DI8DEVTYPEGAMEPAD_STANDARD << 8 | DIDEVTYPE_HID);
        snprintf(text(instance + 40), 260, "%s", list[i].name);
        snprintf(text(instance + 300), 260, "%s", list[i].name);
        st16(instance + 576, 1);
        st16(instance + 578, 5);

        const uint32_t args[] = {instance, reference};
        if (!win32_call(c, callback, 0, false, 2, args))
            break;
    }

    rt_free(instance);
    return DI_OK;
}

MISSING(input, GetDeviceStatus)
MISSING(input, RunControlPanel)
MISSING(input, Initialize)
MISSING(input, FindDevice)
MISSING(input, EnumDevicesBySemantics)
MISSING(input, ConfigureDevices)

STDCALL(dinput8, DirectInput8Create, uint32_t instance, uint32_t version, uint32_t iid, uint32_t out, uint32_t outer)
{
    static Lifted *const methods[] = {
        input_query_interface,
        input_add_ref,
        input_release,
        input_create_device,
        input_enum_devices,
        missing_input_GetDeviceStatus,
        missing_input_RunControlPanel,
        missing_input_Initialize,
        missing_input_FindDevice,
        missing_input_EnumDevicesBySemantics,
        missing_input_ConfigureDevices,
    };
    static uint32_t table;

    if (!guid_is(iid, &IID_IDirectInput8A)) {
        st32(out, 0);
        return DIERR_NOINTERFACE;
    }

    if (!table)
        table = vtable(methods, sizeof methods / sizeof *methods);

    st32(out, guest_object(table));
    return DI_OK;
}
