#include "types.hpp"
#include "MEM::MemoryManager.hpp"

using namespace Kernel;

void* operator new(size_t size) {
    return MEM::MemoryManager::GetManager().kmalloc(size);
}

void* operator new[](size_t size) {
    return MEM::MemoryManager::GetManager().kmalloc(size);
}

void operator delete(void* ptr) noexcept {
    MEM::MemoryManager::GetManager().kfree(ptr);
}

void operator delete[](void* ptr) noexcept {
    MEM::MemoryManager::GetManager().kfree(ptr);
}

void operator delete(void* ptr, size_t size) noexcept {
    (void)size;
    MEM::MemoryManager::GetManager().kfree(ptr);
}

void operator delete[](void* ptr, size_t size) noexcept {
    (void)size;
    MEM::MemoryManager::GetManager().kfree(ptr);
}
