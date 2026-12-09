#ifdef __SWITCH2__
#include "Switch2Display.hpp"

#include <switch.h>

uint32_t switch2RefreshRate()
{
    Vi2Display* display = nullptr;
    u32 hz              = 0;
    bool vrr            = false;
    if (R_FAILED(nwindowGetVi2Display(nwindowGetDefault(), &display)) || !display ||
        R_FAILED(vi2QueryDisplayRefreshRate(display, &hz, &vrr)))
        return 0;
    return hz;
}
#endif
