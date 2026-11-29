#import <CoreHaptics/CoreHaptics.h>
#import <GameController/GameController.h>

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "gamepads.h"
#include "user32.h"

enum { RING = 256, OBJECTS = 24 };

// a pad's state: sticks up-positive, triggers 0..1, buttons by gc name. gc names nintendo face
// buttons by label, everyone else's by position
typedef enum Button {
    NOTHING = -1,
    BUTTON_A,
    BUTTON_B,
    BUTTON_X,
    BUTTON_Y,
    LEFT_SHOULDER,
    RIGHT_SHOULDER,
    LEFT_TRIGGER_BUTTON,
    RIGHT_TRIGGER_BUTTON,
    LEFT_THUMB,
    RIGHT_THUMB,
    MENU,
    OPTIONS,
    HOME,
    TOUCHPAD,
    UP,
    DOWN,
    LEFT,
    RIGHT,
    BUTTONS,
} Button;

typedef struct Reading {
    float sticks[4], triggers[2];
    bool pressed[BUTTONS];
} Reading;

static const Reading REST;

// how windows lists a dinput pad: values in order, axis range, buttons from the first
typedef enum Value { LEFT_X, LEFT_Y, RIGHT_X, RIGHT_Y, LEFT_TRIGGER, RIGHT_TRIGGER, HAT } Value;

typedef struct Layout {
    const char *name;
    uint16_t vendor, product;
    int32_t range;
    size_t value_count, button_count;
    Value values[8];
    Button buttons[16];
} Layout;

static const uint16_t g_usages[] = {
    [LEFT_X] = 0x30,       [LEFT_Y] = 0x31,        [RIGHT_X] = 0x32, [RIGHT_Y] = 0x35,
    [LEFT_TRIGGER] = 0x33, [RIGHT_TRIGGER] = 0x34, [HAT] = 0x39,
};

static const Layout DUALSENSE = {
    "DualSense Wireless Controller", 0x054c, 0x0ce6, 255, 7, 15,
    {RIGHT_TRIGGER, LEFT_TRIGGER, RIGHT_Y, RIGHT_X, LEFT_Y, LEFT_X, HAT},
    {BUTTON_X, BUTTON_A, BUTTON_B, BUTTON_Y, LEFT_SHOULDER, RIGHT_SHOULDER, LEFT_TRIGGER_BUTTON, RIGHT_TRIGGER_BUTTON,
     OPTIONS, MENU, LEFT_THUMB, RIGHT_THUMB, HOME, TOUCHPAD, NOTHING},
};

static const Layout DUALSHOCK = {
    "Wireless Controller", 0x054c, 0x09cc, 255, 7, 14,
    {RIGHT_Y, RIGHT_X, LEFT_Y, LEFT_X, HAT, RIGHT_TRIGGER, LEFT_TRIGGER},
    {BUTTON_X, BUTTON_A, BUTTON_B, BUTTON_Y, LEFT_SHOULDER, RIGHT_SHOULDER, LEFT_TRIGGER_BUTTON, RIGHT_TRIGGER_BUTTON,
     OPTIONS, MENU, LEFT_THUMB, RIGHT_THUMB, HOME, TOUCHPAD},
};

static const Layout SWITCH_PRO = {
    "Pro Controller", 0x057e, 0x2009, 65535, 5, 16,
    {HAT, RIGHT_Y, RIGHT_X, LEFT_Y, LEFT_X},
    {BUTTON_B, BUTTON_A, BUTTON_Y, BUTTON_X, LEFT_SHOULDER, RIGHT_SHOULDER, LEFT_TRIGGER_BUTTON, RIGHT_TRIGGER_BUTTON,
     OPTIONS, MENU, LEFT_THUMB, RIGHT_THUMB, HOME, NOTHING, NOTHING, NOTHING},
};

//

@interface Motor : NSObject {
  @public
    CHHapticEngine *engine;
    id<CHHapticPatternPlayer> player;
    bool running;
}
@end

@implementation Motor
@end

// shown is the live reading while active, rest while not. motors belong to the queue
@interface Pad : NSObject {
  @public
    GCController *controller;
    const Layout *layout;
    GamepadInfo info;
    GamepadObject objects[OBJECTS];
    int sources[OBJECTS];
    size_t count;
    int32_t values[OBJECTS];
    Reading shown;
    bool gone;
    uint32_t sequence;
    GamepadEvent ring[RING];
    float wanted[2];
    Motor *motors[2];
}
@end

@implementation Pad
@end

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static NSMutableArray<Pad *> *g_pads;
static dispatch_queue_t g_queue;
static uint32_t g_next_id = 1;
static bool g_active;

static Pad *of(const Gamepad *pad) { return (__bridge Pad *)(const void *)pad; }

static uint32_t now(void) { return (uint32_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000); }

//

static Reading read_controller(GCController *controller)
{
    GCExtendedGamepad *gamepad = controller.extendedGamepad;
    Reading reading = {
        .sticks = {gamepad.leftThumbstick.xAxis.value, gamepad.leftThumbstick.yAxis.value,
                   gamepad.rightThumbstick.xAxis.value, gamepad.rightThumbstick.yAxis.value},
        .triggers = {gamepad.leftTrigger.value, gamepad.rightTrigger.value},
    };
    GCControllerButtonInput *buttons[BUTTONS] = {
        gamepad.buttonA,
        gamepad.buttonB,
        gamepad.buttonX,
        gamepad.buttonY,
        gamepad.leftShoulder,
        gamepad.rightShoulder,
        gamepad.leftTrigger,
        gamepad.rightTrigger,
        gamepad.leftThumbstickButton,
        gamepad.rightThumbstickButton,
        gamepad.buttonMenu,
        gamepad.buttonOptions,
        gamepad.buttonHome,
        controller.physicalInputProfile.buttons[GCInputDualShockTouchpadButton],
        gamepad.dpad.up,
        gamepad.dpad.down,
        gamepad.dpad.left,
        gamepad.dpad.right,
    };

    for (int i = 0; i < BUTTONS; i++)
        reading.pressed[i] = buttons[i].pressed;

    return reading;
}

static int32_t hat(const Reading *reading)
{
    static const int8_t directions[3][3] = {{7, 0, 1}, {6, -1, 2}, {5, 4, 3}};
    int x = reading->pressed[RIGHT] - reading->pressed[LEFT], y = reading->pressed[DOWN] - reading->pressed[UP];
    return directions[y + 1][x + 1];
}

static int32_t value_of(const Pad *pad, size_t i, const Reading *reading)
{
    int source = pad->sources[i];
    float range = (float)pad->layout->range;

    if (pad->objects[i].kind == GAMEPAD_BUTTON)
        return source != NOTHING && reading->pressed[source];
    if (source == HAT)
        return hat(reading);
    if (source == LEFT_TRIGGER || source == RIGHT_TRIGGER)
        return (int32_t)lroundf(reading->triggers[source - LEFT_TRIGGER] * range);
    if (source == LEFT_Y || source == RIGHT_Y)
        return (int32_t)lroundf((1 - reading->sticks[source]) * range / 2);

    return (int32_t)lroundf((reading->sticks[source] + 1) * range / 2);
}

static void show(Pad *pad, const Reading *reading, uint32_t time)
{
    pad->shown = *reading;

    for (size_t i = 0; i < pad->count; i++) {
        int32_t value = value_of(pad, i, reading);

        if (value != pad->values[i]) {
            pad->values[i] = value;
            pad->ring[++pad->sequence % RING] = (GamepadEvent){(uint32_t)i, pad->sequence, time, value};
        }
    }
}

static void heard(Pad *pad)
{
    Reading reading = read_controller(pad->controller);
    uint32_t time = now();

    pthread_mutex_lock(&g_lock);
    if (g_active && !pad->gone)
        show(pad, &reading, time);
    pthread_mutex_unlock(&g_lock);
}

//

// each core haptics call gets an error to fill: given none, it throws instead of failing
static Motor *make_motor(GCController *controller, GCHapticsLocality locality)
{
    GCDeviceHaptics *haptics = controller.haptics;
    NSError *error;

    if (![haptics.supportedLocalities containsObject:locality])
        return nil;

    CHHapticEventParameter *full = [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity
                                                                                 value:1];
    CHHapticEvent *event = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous
                                                         parameters:@[ full ]
                                                       relativeTime:0
                                                           duration:GCHapticDurationInfinite];
    CHHapticPattern *pattern = [[CHHapticPattern alloc] initWithEvents:@[ event ] parameters:@[] error:&error];
    Motor *motor = [Motor new];

    motor->engine = [haptics createEngineWithLocality:locality];
    if (!pattern || ![motor->engine startAndReturnError:&error])
        return nil;

    motor->player = [motor->engine createPlayerWithPattern:pattern error:&error];
    return motor->player ? motor : nil;
}

static bool drive(Motor *motor, float speed)
{
    NSError *error;

    if (!speed) {
        bool stopped = !motor->running || [motor->player stopAtTime:0 error:&error];
        motor->running = false;
        return stopped;
    }

    CHHapticDynamicParameter *intensity =
        [[CHHapticDynamicParameter alloc] initWithParameterID:CHHapticDynamicParameterIDHapticIntensityControl
                                                        value:speed
                                                 relativeTime:0];

    if (![motor->player sendParameters:@[ intensity ] atTime:0 error:&error])
        return false;
    if (!motor->running)
        motor->running = [motor->player startAtTime:0 error:&error];

    return motor->running;
}

static void stop(Motor *motor)
{
    NSError *error;

    [motor->player cancelAndReturnError:&error];
    [motor->engine stopWithCompletionHandler:nil];
}

// rebuilds the motor once if the system stopped it
static Motor *driven(Motor *motor, GCController *controller, GCHapticsLocality locality, float speed)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!motor && speed)
            motor = make_motor(controller, locality);
        if (!motor || drive(motor, speed))
            return motor;

        stop(motor);
        motor = nil;
    }

    return nil;
}

// runs on the queue; motors follow the game's speeds only while active
static void spin(Pad *pad)
{
    GCHapticsLocality localities[] = {GCHapticsLocalityLeftHandle, GCHapticsLocalityRightHandle};

    pthread_mutex_lock(&g_lock);
    bool gone = pad->gone;
    float speeds[] = {g_active ? pad->wanted[0] : 0, g_active ? pad->wanted[1] : 0};
    pthread_mutex_unlock(&g_lock);

    for (int i = 0; i < 2; i++) {
        if (gone && pad->motors[i])
            stop(pad->motors[i]);
        pad->motors[i] = gone ? nil : driven(pad->motors[i], pad->controller, localities[i], speeds[i]);
    }
}

//

static void notify(const GamepadInfo *info, bool arrived)
{
    char path[256];
    gamepad_path(info, path, sizeof path);
    user32_device_changed(arrived, path);
}

static const Layout *layout_of(GCController *controller)
{
    NSString *category = controller.productCategory;

    if ([controller.extendedGamepad isKindOfClass:GCDualSenseGamepad.class])
        return &DUALSENSE;
    if ([controller.extendedGamepad isKindOfClass:GCDualShockGamepad.class])
        return &DUALSHOCK;
    if ([category isEqualToString:@"Switch Pro Controller"] || [category isEqualToString:@"Nintendo Switch Joy-Con (L/R)"])
        return &SWITCH_PRO;

    return 0;
}

static void lay_out(Pad *pad)
{
    const Layout *layout = pad->layout;

    for (size_t i = 0; i < layout->value_count; i++) {
        Value value = layout->values[i];
        pad->sources[pad->count] = value;
        pad->objects[pad->count++] = (GamepadObject){value == HAT ? GAMEPAD_POV : GAMEPAD_AXIS, 1, g_usages[value], 0,
                                                     value == HAT ? 7 : layout->range};
    }

    for (size_t i = 0; i < layout->button_count; i++) {
        pad->sources[pad->count] = layout->buttons[i];
        pad->objects[pad->count++] = (GamepadObject){GAMEPAD_BUTTON, 9, (uint16_t)(i + 1), 0, 1};
    }

    for (size_t i = 0; i < pad->count; i++)
        pad->values[i] = value_of(pad, i, &REST);
}

// any gamepad the system knows, except a single sideways joy-con
static void add(GCController *controller, bool quietly)
{
    NSString *category = controller.productCategory;

    if (!controller.extendedGamepad || ([category hasPrefix:@"Nintendo Switch Joy-Con"] && ![category hasSuffix:@"(L/R)"]))
        return;

    Pad *pad = [Pad new];
    pad->controller = controller;
    pad->layout = layout_of(controller);

    if (pad->layout) {
        pad->info.vendor = pad->layout->vendor;
        pad->info.product = pad->layout->product;
        snprintf(pad->info.name, sizeof pad->info.name, "%s", pad->layout->name);
        lay_out(pad);
    } else {
        bool xbox = [controller.extendedGamepad isKindOfClass:GCXboxGamepad.class];
        pad->info.vendor = xbox ? 0x045e : 0;
        pad->info.product = xbox ? 0x0b13 : 0;
        pad->info.xinput = true;
        snprintf(pad->info.name, sizeof pad->info.name, "%s",
                 controller.vendorName ? controller.vendorName.UTF8String : "Controller");
    }

    pthread_mutex_lock(&g_lock);
    for (Pad *known in g_pads)
        if (known->controller == controller) {
            pthread_mutex_unlock(&g_lock);
            return;
        }
    pad->info.id = g_next_id++;
    [g_pads addObject:pad];
    pthread_mutex_unlock(&g_lock);

    __weak Pad *weak = pad;
    controller.handlerQueue = g_queue;
    controller.extendedGamepad.valueChangedHandler = ^(GCExtendedGamepad *gamepad, GCControllerElement *element) {
        Pad *alive = weak;
        if (alive)
            heard(alive);
    };

    if (!quietly)
        notify(&pad->info, true);
}

static void removed(GCController *controller)
{
    Pad *pad = nil;

    pthread_mutex_lock(&g_lock);
    for (Pad *known in g_pads)
        if (known->controller == controller)
            pad = known;
    if (pad) {
        pad->gone = true;
        [g_pads removeObject:pad];
    }
    pthread_mutex_unlock(&g_lock);

    if (!pad)
        return;

    controller.extendedGamepad.valueChangedHandler = nil;
    dispatch_async(g_queue, ^{
        spin(pad);
    });
    notify(&pad->info, false);
}

void gamepads_start(void)
{
    NSNotificationCenter *center = NSNotificationCenter.defaultCenter;

    g_pads = [NSMutableArray array];
    g_queue = dispatch_queue_create("gamepads",
                                    dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));

    [center addObserverForName:GCControllerDidConnectNotification
                        object:nil
                         queue:nil
                    usingBlock:^(NSNotification *notification) {
                        add(notification.object, false);
                    }];
    [center addObserverForName:GCControllerDidDisconnectNotification
                        object:nil
                         queue:nil
                    usingBlock:^(NSNotification *notification) {
                        removed(notification.object);
                    }];

    for (GCController *controller in GCController.controllers)
        add(controller, true);
}

void gamepads_set_active(bool active)
{
    uint32_t time = now();

    pthread_mutex_lock(&g_lock);
    bool changed = active != g_active;
    g_active = active;
    NSArray<Pad *> *pads = changed ? [g_pads copy] : nil;
    if (changed && !active)
        for (Pad *pad in pads)
            show(pad, &REST, time);
    pthread_mutex_unlock(&g_lock);

    for (Pad *pad in pads)
        dispatch_async(g_queue, ^{
            spin(pad);
        });
}

//

size_t gamepads_list(GamepadInfo *out, size_t room)
{
    pthread_mutex_lock(&g_lock);

    size_t count = g_pads.count < room ? g_pads.count : room;
    for (size_t i = 0; i < count; i++)
        out[i] = g_pads[i]->info;

    pthread_mutex_unlock(&g_lock);
    return count;
}

Gamepad *gamepad_open(uint32_t id)
{
    Pad *found = nil;

    pthread_mutex_lock(&g_lock);
    for (Pad *pad in g_pads)
        if (pad->info.id == id)
            found = pad;
    pthread_mutex_unlock(&g_lock);

    return found ? (Gamepad *)CFBridgingRetain(found) : 0;
}

void gamepad_close(Gamepad *pad) { CFBridgingRelease((CFTypeRef)pad); }

const GamepadInfo *gamepad_info(const Gamepad *pad) { return &of(pad)->info; }

const GamepadObject *gamepad_objects(const Gamepad *pad, size_t *count)
{
    *count = of(pad)->count;
    return of(pad)->objects;
}

bool gamepad_connected(Gamepad *pad)
{
    pthread_mutex_lock(&g_lock);
    bool connected = !of(pad)->gone;
    pthread_mutex_unlock(&g_lock);
    return connected;
}

void gamepad_values(Gamepad *pad, int32_t *values)
{
    pthread_mutex_lock(&g_lock);
    memcpy(values, of(pad)->values, of(pad)->count * sizeof *values);
    pthread_mutex_unlock(&g_lock);
}

uint32_t gamepad_sequence(Gamepad *pad)
{
    pthread_mutex_lock(&g_lock);
    uint32_t sequence = of(pad)->sequence;
    pthread_mutex_unlock(&g_lock);
    return sequence;
}

size_t gamepad_events(Gamepad *handle, uint32_t after, GamepadEvent *out, size_t room, bool *lost)
{
    Pad *pad = of(handle);

    pthread_mutex_lock(&g_lock);

    uint32_t pending = pad->sequence - after;
    *lost = pending > RING;
    if (*lost)
        after = pad->sequence - RING;

    size_t count = 0;
    for (uint32_t sequence = after + 1; count < room && sequence - after <= pad->sequence - after; sequence++)
        out[count++] = pad->ring[sequence % RING];

    pthread_mutex_unlock(&g_lock);
    return count;
}

GamepadState gamepad_state(Gamepad *pad)
{
    static const uint16_t bits[BUTTONS] = {
        [BUTTON_A] = 0x1000,     [BUTTON_B] = 0x2000,    [BUTTON_X] = 0x4000, [BUTTON_Y] = 0x8000,
        [LEFT_SHOULDER] = 0x100, [RIGHT_SHOULDER] = 0x200, [LEFT_THUMB] = 0x40, [RIGHT_THUMB] = 0x80,
        [MENU] = 0x10,           [OPTIONS] = 0x20,       [HOME] = 0x400,      [UP] = 0x1,
        [DOWN] = 0x2,            [LEFT] = 0x4,           [RIGHT] = 0x8,
    };

    pthread_mutex_lock(&g_lock);
    Reading reading = of(pad)->shown;
    pthread_mutex_unlock(&g_lock);

    GamepadState state = {
        .left_trigger = (uint8_t)lroundf(reading.triggers[0] * 255),
        .right_trigger = (uint8_t)lroundf(reading.triggers[1] * 255),
    };

    for (int i = 0; i < 4; i++)
        state.thumbs[i] = (int16_t)lroundf(reading.sticks[i] * 32767);
    for (int i = 0; i < BUTTONS; i++)
        if (reading.pressed[i])
            state.buttons |= bits[i];

    return state;
}

void gamepad_rumble(Gamepad *handle, uint16_t low, uint16_t high)
{
    Pad *pad = of(handle);
    float speeds[] = {low / 65535.0f, high / 65535.0f};

    pthread_mutex_lock(&g_lock);
    bool changed = speeds[0] != pad->wanted[0] || speeds[1] != pad->wanted[1];
    pad->wanted[0] = speeds[0];
    pad->wanted[1] = speeds[1];
    pthread_mutex_unlock(&g_lock);

    if (changed)
        dispatch_async(g_queue, ^{
            spin(pad);
        });
}

void gamepad_path(const GamepadInfo *info, char *path, size_t size)
{
    snprintf(path, size, "\\\\?\\HID#VID_%04X&PID_%04X%s#%x&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}", info->vendor,
             info->product, info->xinput ? "&IG_00" : "", info->id);
}
