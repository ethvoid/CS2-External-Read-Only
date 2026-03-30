#pragma once
#include "../memory/memory.h"
#include "../sdk/offsets.h"
#include "../sdk/config.h"

namespace Misc {
    static inline void Run(Memory& mem, uintptr_t client) {
        (void)mem;
        (void)client;
    }
}
