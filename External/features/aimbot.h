#pragma once
#include "../memory/memory.h"

class Aimbot {
public:
    static void Render(Memory& mem, uintptr_t client);
    static void Run(Memory& mem, uintptr_t client);
};
