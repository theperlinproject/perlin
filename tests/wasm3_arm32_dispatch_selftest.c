// Runs the real pinned wasm3 runtime on the host with sibling-call optimisation
// disabled. This deliberately exercises the worst case of the ARM32 fallback.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <pthread.h>
#include "wasm3.h"

static unsigned checks;
static void require(int ok, const char* message) {
    ++checks;
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(1);
    }
}
static void ok(M3Result result, const char* message) {
    if (result)
        fprintf(stderr, "%s: %s\n", message, result);
    require(!result, message);
}
static IM3Function function(IM3Runtime runtime, const char* name) {
    IM3Function f = NULL;
    ok(m3_FindFunction(&f, runtime, name), name);
    return f;
}
static void call_i32(IM3Function f, uint32_t value, uint32_t expected) {
    uint32_t result = 0;
    const void* args[] = {&value};
    const void* rets[] = {&result};
    ok(m3_Call(f, 1, args), "call i32");
    ok(m3_GetResults(f, 1, rets), "get i32 result");
    require(result == expected, "i32 result");
}
static void noarg_i32(IM3Function f, uint32_t expected) {
    uint32_t result = 0;
    const void* rets[] = {&result};
    ok(m3_Call(f, 0, NULL), "call without args");
    ok(m3_GetResults(f, 1, rets), "get i32 result");
    require(result == expected, "noarg i32 result");
}
static void stack_trap(IM3Function f, uint32_t value) {
    const void* args[] = {&value};
    M3Result result = m3_Call(f, 1, args);
    if (result && result != m3Err_trapStackOverflow)
        fprintf(stderr, "Unexpected trap: %s\n", result);
    require(result == m3Err_trapStackOverflow, "native stack budget traps");
}
static void run(const char* path, int memory64) {
    FILE* file = fopen(path, "rb");
    require(file != NULL, "open fixture");
    require(fseek(file, 0, SEEK_END) == 0, "seek");
    long size = ftell(file);
    require(size > 0 && size < 10000000, "fixture size");
    rewind(file);
    uint8_t* bytes = malloc((size_t)size);
    require(bytes != NULL, "fixture allocation");
    require(fread(bytes, 1, (size_t)size, file) == (size_t)size, "read fixture");
    fclose(file);
    IM3Environment env = m3_NewEnvironment();
    require(env != NULL, "environment");
    IM3Runtime runtime = m3_NewRuntime(env, 512 * 1024, NULL);
    require(runtime != NULL, "runtime");
    IM3Module module = NULL;
    ok(m3_ParseModule(env, &module, bytes, (uint32_t)size), "parse");
    ok(m3_LoadModule(runtime, module), "load");
    noarg_i32(function(runtime, "bulk"), 0x12345678u);
    noarg_i32(function(runtime, "global"), 50001);
    if (!memory64) {
        IM3Function inc = function(runtime, "inc");
        IM3Function loop = function(runtime, "loop");
        IM3Function rec = function(runtime, "rec");
        IM3Function chain = function(runtime, "chain");
        for (uint32_t i = 0; i < 1000; ++i) {
            call_i32(inc, i, i + 1);
            call_i32(loop, i % 100, (i % 100) * ((i % 100) + 1) / 2);
        }
        call_i32(rec, 25, 25);
        call_i32(function(runtime, "tail"), 41, 42);
        stack_trap(rec, 100000);
        call_i32(inc, 42, 43);
#ifdef PERLIN_TEST_NATIVE_TAIL_CALL
        call_i32(chain, 3, 120003);
#else
        stack_trap(chain, 3);
#endif
        call_i32(inc, 43, 44);
        IM3Function fp = function(runtime, "float");
        double value = 12.25, result = 0;
        const void* args[] = {&value};
        const void* rets[] = {&result};
        ok(m3_Call(fp, 1, args), "call f64");
        ok(m3_GetResults(fp, 1, rets), "get f64 result");
        require(result == 24.5, "floating point preserved");
        IM3Function wide = function(runtime, "wide");
        uint64_t w = UINT64_C(0x100000000), wr = 0;
        const void* wargs[] = {&w};
        const void* wrets[] = {&wr};
        ok(m3_Call(wide, 1, wargs), "call i64");
        ok(m3_GetResults(wide, 1, wrets), "get i64 result");
        require(wr == w * 2, "i64 preserved");
    }
    m3_FreeRuntime(runtime);
    m3_FreeEnvironment(env);
    free(bytes);
}
static void* worker(void* arg) {
    // Simulate a worker whose real stack is smaller than the configured
    // 512 KiB budget. wasm3 must clip the budget to the actual thread stack.
#ifdef PERLIN_TEST_STACK_PROBE
    extern void* m3_HostStackBase(void);
    char here;
    uintptr_t base = (uintptr_t)m3_HostStackBase();
    require(base && base < (uintptr_t)&here && (uintptr_t)&here - base <= 256 * 1024,
            "native worker stack bounds");
#endif
    run((const char*)arg, 0);
    return NULL;
}
int main(int argc, char** argv) {
    require(argc == 3, "two fixtures required");
    run(argv[1], 0);
    run(argv[2], 1);
    pthread_attr_t attr;
    pthread_t thread;
    require(pthread_attr_init(&attr) == 0, "worker attributes");
    require(pthread_attr_setstacksize(&attr, 256 * 1024) == 0, "worker stack");
    require(pthread_create(&thread, &attr, worker, argv[1]) == 0, "worker start");
    pthread_attr_destroy(&attr);
    require(pthread_join(thread, NULL) == 0, "worker join");
    printf("wasm3 interpreter and stack checks: %u checks passed\n", checks);
    return 0;
}
