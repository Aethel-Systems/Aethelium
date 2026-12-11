// Shared native demo library for the Aethelium project example.
// Built once as a real macOS dylib and once as a real Windows DLL.

#if defined(_WIN32)
#define DEMO_API __declspec(dllexport)
#else
#define DEMO_API __attribute__((visibility("default")))
#endif

DEMO_API int demo_add(int a, int b) {
    return a + b;
}

DEMO_API int demo_scale(int a, int b) {
    return a * b;
}
