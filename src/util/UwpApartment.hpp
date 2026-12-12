#pragma once
#ifdef PERLIN_UWP
#include <roapi.h>
namespace perlin::uwp {
    // WinRT may be accessed by ordinary native engine threads. Balance only
    // successful initializations; RPC_E_CHANGED_MODE means an apartment exists.
    inline void EnsureApartment() {
        struct Apartment {
            HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
            ~Apartment() {
                if (SUCCEEDED(result))
                    RoUninitialize();
            }
        };
        static thread_local Apartment apartment;
        (void)apartment;
    }
}
#endif
