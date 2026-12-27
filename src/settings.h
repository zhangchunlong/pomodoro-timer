#ifndef POMODORO_SETTINGS_H
#define POMODORO_SETTINGS_H

#include <stdbool.h>
#include "logic.h"

bool settings_load(Pomodoro *p, const char *today);
bool settings_save(const Pomodoro *p);

#endif
