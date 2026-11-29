#pragma once

#include <stdbool.h>

// guest code never runs on main
int win32_run(int (*game)(void));

void win32_main(void (^work)(void));
void win32_main_later(void (^work)(void));
void win32_game(void (^work)(void));

void win32_game_events(void);
void win32_game_wait(double timeout);
void win32_game_wake(void);

bool glfw_start(void);
