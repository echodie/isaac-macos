#pragma once

#include <stdint.h>

typedef struct GLFWwindow GLFWwindow;

uint32_t gl_proc_address(const char *name);
void gl_bind(GLFWwindow *window);
void gl_swap(GLFWwindow *window);
