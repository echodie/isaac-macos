#pragma once

#include <stdbool.h>

// main is appkit's and the game has its own thread. main-only work gets asked for and waited on;
// system events reach the game next time it polls. guest code never runs on main
int win32_run(int (*game)(void));

void win32_main(void (^work)(void));
void win32_main_later(void (^work)(void));
void win32_game(void (^work)(void));

// runs queued work, or waits for some while other guest threads run
void win32_game_events(void);
void win32_game_wait(double timeout);
void win32_game_wake(void);

// the host glfw, started on main before the game needs it
bool glfw_start(void);
