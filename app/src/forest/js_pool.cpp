#include "forest/js_pool.hpp"

#include <cstdlib>
#include <cstring>
#include <quickjs.h>
#include <tlsf.h>

namespace
{

// A chunk the runtime grows by: the forest's runtime holds 2-4 MB.
constexpr size_t CHUNK = 4u << 20;

void* jsCalloc(void* opaque, size_t count, size_t size)
{
    if (size && count > (size_t)-1 / size)
        return nullptr;
    void* p = ((JsPool*)opaque)->allocate(count * size);
    if (p)
        std::memset(p, 0, count * size);
    return p;
}

void* jsMalloc(void* opaque, size_t size) { return ((JsPool*)opaque)->allocate(size); }

void jsFree(void* opaque, void* ptr) { ((JsPool*)opaque)->release(ptr); }

void* jsRealloc(void* opaque, void* ptr, size_t size) { return ((JsPool*)opaque)->reallocate(ptr, size); }

size_t jsUsableSize(const void* ptr) { return ptr ? tlsf_block_size(const_cast<void*>(ptr)) : 0; }

} // namespace

const JSMallocFunctions JsPool::functions = { jsCalloc, jsMalloc, jsFree, jsRealloc, jsUsableSize };

JsPool::JsPool(size_t limit) : limit(limit)
{
    size_t bytes = tlsf_size() + CHUNK;
    void* mem    = std::malloc(bytes);
    if (!mem)
        return;
    tlsf = tlsf_create_with_pool(mem, bytes);
    if (!tlsf)
    {
        std::free(mem);
        return;
    }
    chunks.push_back(mem);
    taken = bytes;
}

JsPool::~JsPool()
{
    if (tlsf)
        tlsf_destroy(tlsf);
    for (void* c : chunks)
        std::free(c);
}

bool JsPool::grow(size_t size)
{
    if (!tlsf)
        return false;
    // (TLSF looks for a free block one size class up: a little more than asked)
    size_t want  = size + size / 16 + tlsf_pool_overhead() + (64u << 10);
    size_t bytes = want > CHUNK ? want : CHUNK;
    if (taken + bytes > limit)
        return false;
    void* mem = std::malloc(bytes);
    if (!mem)
        return false;
    if (!tlsf_add_pool(tlsf, mem, bytes))
    {
        std::free(mem);
        return false;
    }
    chunks.push_back(mem);
    taken += bytes;
    return true;
}

void* JsPool::allocate(size_t size)
{
    if (!tlsf)
        return nullptr;
    void* p = tlsf_malloc(tlsf, size);
    if (!p && size && grow(size))
        p = tlsf_malloc(tlsf, size);
    return p;
}

void* JsPool::reallocate(void* ptr, size_t size)
{
    if (!tlsf)
        return nullptr;
    void* p = tlsf_realloc(tlsf, ptr, size);
    // (on failure the old block stays as it was)
    if (!p && size && grow(size))
        p = tlsf_realloc(tlsf, ptr, size);
    return p;
}

void JsPool::release(void* ptr)
{
    if (tlsf && ptr)
        tlsf_free(tlsf, ptr);
}
