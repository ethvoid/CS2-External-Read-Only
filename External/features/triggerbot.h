#pragma once
#include "../memory/memory.h"

class Triggerbot {
public:
    static void Run(Memory& mem, uintptr_t client);
};
