#include "garbage.h"


#if __has_include(<pthread.h>)
#include <pthread.h>
#define BUILD_LINUX 1
#endif

namespace lython {

#if BUILD_LINUX

// The collector is conservative: it does not know where the live references are, so every word
// of the stack and of the writable segments is scanned (mark_stack, mark_globals). The values
// held in registers are not on the stack, they have to be spilled there first.
//
// x86_64 used to spill all 16 general purpose registers with inline assembly (movq %%rax, ...),
// which only assembles on x86_64. The spill is portable now: __builtin_unwind_init() lays the
// callee saved registers of the target out in the frame, no target specific assembly.
//
// A spilled word is only a root if it holds a pointer to one of our objects: the words are
// filtered by is_pointer, exactly like the words of the stack and of the globals.
#if defined(__GNUC__) && !defined(BUILD_WEBASSEMBLY)
// gcc/clang: __builtin_unwind_init() spills the callee saved registers of the target into the
// frame of the function that calls it. The spill is asked for in a separate noinline function
// (so the registers are spilled in the frame of its caller, mark_registers, which is the frame
// that holds the live references) and that frame is returned.
void* lython_spill_registers(void) __attribute__((noinline));
void* lython_spill_registers(void) {
    __builtin_unwind_init();
    return __builtin_frame_address(0);
}
#endif

void** BoehmGarbageCollector::register_spill() {
#if defined(__GNUC__) && !defined(BUILD_WEBASSEMBLY)
    void** spilled = (void**)lython_spill_registers();

    // the words of the spill area, up to the frame pointer of the caller (the frame of
    // mark_registers): a target without a frame pointer does not spill, its values stay in
    // registers and are not roots of this collector
    void** frame = (void**)spilled[0];
    if (frame == nullptr || frame < spilled) {
        return nullptr;
    }
    return spilled;
#else
    return nullptr;
#endif
}

void BoehmGarbageCollector::mark_registers(GCGen gen) {
    void** spilled = register_spill();
    if (spilled == nullptr) {
        // webassembly (the values live on the stack), or a target that does not spill the
        // callee saved registers: nothing to scan
        return;
    }

    // the words of the spill area, up to the frame pointer of the caller
    void** frame = (void**)spilled[0];
    for (void** current = spilled; current < frame; ++current) {
        // relocating registers mean changing their values
        possible_pointer(gen, current, Mark::Register);
    }
}
void BoehmGarbageCollector::mark_stack(GCGen gen) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);

    // Get the thread attributes for the current thread
    pthread_getattr_np(pthread_self(), &attr);

    void *stack_base;
    size_t stack_size;

    // Get the stack base and stack size
    pthread_attr_getstack(&attr, &stack_base, &stack_size);

    // Calculate the stack bounds
    void **stack_pointer = (void**)__builtin_frame_address(0);
    void **stack_end = (void**)((char*)stack_base + stack_size);

    // Iterate over the stack
    for (void **current = stack_pointer; current < stack_end; ++current) {
        possible_pointer(gen, current, Mark::Stack);
    }

    // Clean up
    pthread_attr_destroy(&attr);
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
// the data and bss sections of the executable (GNU ld / lld): the end of the bss is an anonymous
// mapping, /proc/self/maps gives it no path (the loop below skips it)
extern "C" char __data_start[];
extern "C" char _end[];
#endif

void BoehmGarbageCollector::mark_globals(GCGen gen) {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    for (void** current = (void**)__data_start; current < (void**)_end; ++current) {
        possible_pointer(gen, current, Mark::Global);
    }
#endif

    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) {
        kwdebug(outlog(), "could not open file to scan for globals");
        return;
    }

    char line[256];
    while (fgets(line, sizeof(line), maps)) {
        unsigned long start, end;
        char perms[5];
        char pathname[256] = "";

        if (sscanf(line, "%lx-%lx %4s %*s %*s %*s %255s", &start, &end, perms, pathname) < 4) {
            continue;
        }

        // Check if the section is writable and belongs to the main executable or shared libraries
        if (strchr(perms, 'w') != NULL && strstr(pathname, "[heap]") == NULL) {
            // Scan each potential pointer location
            for (void **current = (void **)start; current < (void **)end; ++current) {
                possible_pointer(gen, current, Mark::Global);
            }
        }
    }
    fclose(maps);
}

void BoehmGarbageCollector::get_heap_bounds() {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) {
        perror("fopen");
        exit(EXIT_FAILURE);
    }

    unsigned long lowestAddress = (unsigned long)-1;
    unsigned long highestAddress = 0;
    char line[256];

    while (fgets(line, sizeof(line), maps)) {
        unsigned long start, end;
        char perms[5], path[256];

        // Initialize path to empty string
        path[0] = '\0';

        // Read the memory region line
        if (sscanf(line, "%lx-%lx %4s %*s %*s %*s %255s", &start, &end, perms, path) < 3) {
            continue;
        }

        // Look for heap regions which usually have "[heap]" in their path
        if (strstr(path, "[heap]") != NULL) {
            if (start < lowestAddress) {
                lowestAddress = start;
            }
            if (end > highestAddress) {
                highestAddress = end;
            }
        }
    }

    fclose(maps);

    heap_start = (void*)lowestAddress;
    heap_end = (void*)highestAddress;
}
#endif

}