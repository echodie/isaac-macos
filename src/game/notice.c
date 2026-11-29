#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "steam.h"
#include "symbols.h"
#include "win32.h"

enum {
    MANAGER_STATE = 0x8,
    MENUS_MOVING = 0xc,
    MENUS_CURRENT = 0x40,
    STATE_MENUS = 1,
    MENU_TITLE = 1,
    POPUP_SIZE = 0xa8,
    POPUP_WIDTH = 0x2c,
    POPUP_LINES = 0x54,
    POPUP_BACK = 0x84,
    SCRATCH = 0x100,
    TEXT = -1,
};

enum { ENGLISH = 0, JAPANESE = 2, FRENCH = 3, SPANISH = 4, GERMAN = 5, RUSSIAN = 10, KOREAN = 11, CHINESE = 13 };

static const float FIT = -1, WIDTH = 310;
static const uint64_t READ_TIME = 1000000000;

typedef struct Line {
    uint32_t line, text;
    int32_t result, tint;
    float color[5];
    float x, y;
    uint32_t align, font;
} Line;

enum { MESSAGE_LINES = 5 };

typedef struct Text {
    uint32_t language;
    const char *header, *message[MESSAGE_LINES], *ok;
} Text;

// the game wraps only at spaces, so text without them comes in lines that fit WIDTH
static const Text TEXTS[] = {
    {
        ENGLISH,
        "Isaac was updated",
        {"This port is still on v" GAME_VERSION ". Single player works as is. To play online, update and rebuild the "
         "port once it supports the new version."},
        "OK",
    },
    {
        JAPANESE,
        "ゲームが更新されました",
        {
            "この移植版はまだv" GAME_VERSION "用です。",
            "ソロプレイは問題なく遊べます。",
            "オンラインで遊ぶには、移植版が",
            "新バージョンに対応したら、",
            "更新して再ビルドしてください。",
        },
        "OK",
    },
    {
        FRENCH,
        "Isaac a été mis à jour",
        {"Ce portage est encore en version " GAME_VERSION ". Le mode solo fonctionne normalement. Pour jouer en ligne, "
         "mets à jour le portage et recompile-le dès qu'il prendra en charge la nouvelle version."},
        "OK",
    },
    {
        SPANISH,
        "Isaac se ha actualizado",
        {"Este port sigue en la versión " GAME_VERSION ". El modo de un jugador funciona con normalidad. Para jugar en "
         "línea, actualiza y recompila el port cuando sea compatible con la nueva versión."},
        "Aceptar",
    },
    {
        GERMAN,
        "Isaac wurde aktualisiert",
        {"Dieser Port basiert noch auf Version " GAME_VERSION ". Einzelspieler läuft wie gewohnt. Um online zu spielen, "
         "aktualisiere den Port und baue ihn neu, sobald er die neue Version unterstützt."},
        "OK",
    },
    {
        RUSSIAN,
        "Игра обновилась",
        {"Этот порт пока на версии " GAME_VERSION ". Одиночная игра работает как обычно. Чтобы играть онлайн, обновите и "
         "пересоберите порт, когда он поддержит новую версию."},
        "OK",
    },
    {
        KOREAN,
        "게임이 업데이트되었습니다",
        {"이 이식판은 아직 " GAME_VERSION " 버전입니다. 싱글 플레이는 그대로 즐길 수 있습니다. 온라인으로 플레이하려면 "
         "이식판이 새 버전을 지원한 후에 업데이트하고 다시 빌드해 주세요."},
        "확인",
    },
    {
        CHINESE,
        "游戏已更新",
        {
            "此移植版仍停留在 " GAME_VERSION " 版本。",
            "单人模式可照常游玩。",
            "如需联机游玩，请在移植版支持新版本后",
            "更新并重新编译。",
        },
        "确定",
    },
};

static uint32_t g_build;
static uint64_t g_shown;
static bool g_checked;

static uint32_t noticed(void)
{
    Boolean valid;
    CFIndex build = CFPreferencesGetAppIntegerValue(CFSTR("NoticedBuild"), kCFPreferencesCurrentApplication, &valid);
    return valid ? (uint32_t)build : 0;
}

static void notice(uint32_t build)
{
    int64_t value = build;
    CFNumberRef number = CFNumberCreate(0, kCFNumberSInt64Type, &value);

    CFPreferencesSetAppValue(CFSTR("NoticedBuild"), number, kCFPreferencesCurrentApplication);
    CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
    CFRelease(number);
}

static bool at_title(uint32_t manager)
{
    uint32_t menus = ld32(MENUS);

    return ld32(manager + MANAGER_STATE) == STATE_MENUS && menus && ld32(menus + MENUS_CURRENT) == MENU_TITLE &&
           !ld8(menus + MENUS_MOVING);
}

static const Text *translation(uint32_t language)
{
    for (size_t i = 0; i < sizeof TEXTS / sizeof *TEXTS; i++)
        if (TEXTS[i].language == language)
            return &TEXTS[i];

    return &TEXTS[0];
}

static void closed(Cpu *c)
{
    if (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - g_shown >= READ_TIME)
        notice(g_build);

    cdecl_return(c, 0);
}

static void add(Cpu *c, uint32_t popup, uint32_t at, const char *text, int32_t result, float y, uint32_t font)
{
    Line line = {
        .text = rt_strdup(text),
        .result = result,
        .tint = -1,
        .color = {55 / 255.0f, 43 / 255.0f, 45 / 255.0f, 1},
        .y = y,
        .align = 1,
        .font = font,
    };

    memcpy((void *)GUEST(at), &line, sizeof line);
    win32_call(c, POPUP_ADD, popup + POPUP_LINES, false, 1, &at);
}

static void show(Cpu *c, uint32_t manager)
{
    const Text *text = translation(ld32(manager + MANAGER_LANGUAGE));
    uint32_t esp = c->esp;
    c->esp = (esp - SCRATCH) & ~15u;

    uint32_t popup = c->esp, size = popup + POPUP_SIZE, line = size + 8;
    uint32_t header = manager + MANAGER_HEADER_FONT, font = manager + MANAGER_TEXT_FONT;

    stf32(size, FIT);
    stf32(size + 4, FIT);

    const uint32_t args[] = {header, rt_token(closed), 0, size};
    win32_call(c, POPUP, popup, false, 4, args);
    stf32(popup + POPUP_WIDTH, WIDTH / ldf32(SCREEN_WIDTH));

    add(c, popup, line, text->header, TEXT, 0, header);

    for (int i = 0; i < MESSAGE_LINES && text->message[i]; i++)
        add(c, popup, line, text->message[i], TEXT, i ? 0 : 20, font);

    add(c, popup, line, text->ok, 0, 35, header);
    st32(popup + POPUP_BACK, 0);

    win32_call(c, POPUPS_PUSH, manager + MANAGER_POPUPS, false, 1, &popup);
    win32_call(c, POPUP_FREE, popup, false, 0, 0);
    g_shown = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);

    c->esp = esp;
}

void game_frame(Cpu *c)
{
    uint32_t manager = ld32(MANAGER);

    if (g_checked || !manager || !at_title(manager))
        return;

    g_checked = true;
    g_build = steam_public_build();

    if (g_build <= GAME_BUILDID)
        return;

    fprintf(stderr, "isaac: steam has build %u, the port follows %u\n", g_build, GAME_BUILDID);

    if (g_build != noticed())
        show(c, manager);
}
