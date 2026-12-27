// ncaafootball14 - ReXGlue Recompiled Project

#ifdef _WIN32
// Request the discrete GPU on NVIDIA Optimus and AMD Switchable Graphics laptops.
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

#include "generated/default/ncaafootball14_init.h"

#include "ncaafootball14_app.h"

REX_DEFINE_APP(ncaafootball14, Ncaafootball14App::Create)
