#pragma once

#include <cstddef>
#include <vector>

struct JSMallocFunctions;

// A QuickJS runtime's own heap (TLSF, app/library/tlsf): chunks taken from
// malloc as the runtime grows, all given back when the pool is destroyed
// (after JS_FreeRuntime). The forest draws a frame with hundreds of small
// allocations; on the app's shared heap they slow down 2-3x once RWKV's
// replay has churned through it, and here they don't.
class JsPool
{
  public:
    // `limit`: the most the pool takes from malloc (the runtime's own memory
    // limit plus TLSF's overhead).
    explicit JsPool(size_t limit);
    ~JsPool();
    JsPool(const JsPool&)            = delete;
    JsPool& operator=(const JsPool&) = delete;

    // For JS_NewRuntime2, with this pool as the opaque pointer.
    static const JSMallocFunctions functions;

    void* allocate(size_t size);
    void* reallocate(void* ptr, size_t size);
    void release(void* ptr);
    // Bytes taken from malloc.
    size_t reserved() const { return taken; }

  private:
    bool grow(size_t size);

    void* tlsf = nullptr;
    std::vector<void*> chunks;
    size_t taken = 0, limit;
};
