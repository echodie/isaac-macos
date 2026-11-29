#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct GLFWwindow GLFWwindow;

uint32_t user32_window(GLFWwindow *host, uint32_t thread);
void user32_window_destroyed(uint32_t hwnd);

// main thread only
void user32_window_monitor(uint32_t hwnd, bool monitor, int x, int y, int width, int height);
void user32_window_decorated(uint32_t hwnd, bool decorated);
void user32_window_resizable(uint32_t hwnd, bool resizable);
void user32_window_floating(uint32_t hwnd, bool floating);
void user32_window_place(uint32_t hwnd, int x, int y, int width, int height);
void user32_window_show(uint32_t hwnd, bool show);
void user32_window_framed(uint32_t hwnd);
void user32_window_focus(uint32_t hwnd);

bool user32_window_moving(uint32_t hwnd);
// the user's own fullscreen change: 1 in, 0 out, -1 none
int user32_window_toggle(uint32_t hwnd);

void glfw_window_arrived(GLFWwindow *host);
void glfw_window_going(GLFWwindow *host, int x, int y, int width, int height);
void glfw_window_settled(GLFWwindow *host);

// any thread
void user32_device_changed(bool arrived, const char *path);
