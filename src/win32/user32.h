#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct GLFWwindow GLFWwindow;

// the HWND the game gets from glfwGetWin32Window
uint32_t user32_window(GLFWwindow *host, uint32_t thread);
void user32_window_destroyed(uint32_t hwnd);

// how the game wants the window shown (we do it the mac way); these and the window's notifications
// run on main
void user32_window_monitor(uint32_t hwnd, bool monitor, int x, int y, int width, int height);
void user32_window_decorated(uint32_t hwnd, bool decorated);
void user32_window_resizable(uint32_t hwnd, bool resizable);
void user32_window_floating(uint32_t hwnd, bool floating);
void user32_window_place(uint32_t hwnd, int x, int y, int width, int height);
void user32_window_show(uint32_t hwnd, bool show);
void user32_window_framed(uint32_t hwnd);
void user32_window_focus(uint32_t hwnd);

// during a fullscreen move the game hears every size on the way, with reduced motion only the
// destination. the value is the user's system-side change: 1 in, 0 out, -1 none
bool user32_window_moving(uint32_t hwnd);
int user32_window_toggle(uint32_t hwnd);

// after arriving in or out of fullscreen: send the missed key releases and the current place and
// size
void glfw_window_arrived(GLFWwindow *host);
void glfw_window_going(GLFWwindow *host, int x, int y, int width, int height);
void glfw_window_settled(GLFWwindow *host);

// a device interface arrived or left, from any thread, to the windows registered for notifications
void user32_device_changed(bool arrived, const char *path);
