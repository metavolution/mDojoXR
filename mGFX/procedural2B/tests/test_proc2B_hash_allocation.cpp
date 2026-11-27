// Hex receipts own their string. Heap exhaustion must reach candidate rollback.
#include <cstdlib>
#include <cstdio>
#include <new>
#include <span>
#include <string_view>

#include "mgfx/procedural2B/core/Proc2BTypes.h"

namespace { bool failNextAllocation = false; }

void* operator new(std::size_t size) {
    if (failNextAllocation) {
        failNextAllocation = false;
        throw std::bad_alloc();
    }
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

template <typename Hash>
bool rejectsAllocation(Hash&& hash) {
    failNextAllocation = true;
    try { (void)hash(); }
    catch (const std::bad_alloc&) { return !failNextAllocation; }
    failNextAllocation = false;
    return false;
}

int main() {
    using namespace mgfx::procedural2B;
    constexpr std::string_view abc = "abc";
    constexpr std::string_view digest = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    const auto bytes = std::span(reinterpret_cast<const std::uint8_t*>(abc.data()), abc.size());
    Sha256Hasher hash;
    hash.updateString(abc);
    if (sha256Hex(abc) != digest || sha256Hex(bytes) != digest || hash.finalizeHex() != digest) return 1;
    hash.reset();
    hash.updateString(abc);
    if (!rejectsAllocation([&] { return hash.finalizeHex(); }) ||
        !rejectsAllocation([&] { return sha256Hex(abc); }) ||
        !rejectsAllocation([&] { return sha256Hex(bytes); })) return 1;
    // A failed candidate does not poison subsequent independent preparations.
    if (sha256Hex(abc) != digest) return 1;
    std::puts("hash allocation propagation and known digests: PASS");
    return 0;
}
