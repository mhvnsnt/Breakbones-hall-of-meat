#pragma once
#include "update.h"

int up_check(Release *release);
int up_fetch(const Release *release, const char *path);
void up_progress(int value);
