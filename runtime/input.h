/* SPDX-License-Identifier: GPL-3.0-or-later
 * What the window's input (user32.c) tells DirectInput (dinput.c). */
#pragma once
#include "x86/x86.h"
void dinput_key(int vk, int down);
void dinput_mouse(void);
void dinput_signal(X86 *c);
