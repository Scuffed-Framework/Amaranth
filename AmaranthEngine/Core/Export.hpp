#ifdef AMARANTH_Engine_DLL
    #define AMARANTH_Export __declspec(dllexport)
#else
    #define AMARANTH_Export __declspec(dllimport)
#endif