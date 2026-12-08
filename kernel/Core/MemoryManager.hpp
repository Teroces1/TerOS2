#include "types.hpp"

#ifndef MEMORYMANAGER_H
#define MEMORYMANAGER_H

using namespace Kernel;

namespace MEM {
    constexpr uint64_t mmioAddressSpace = 0xFFFF'FF70'0000'0000; // dedicates 64 GiB right before virtual memory
    constexpr uint64_t virtualMemory = 0xFFFF'FF80'0000'0000;
    constexpr uint64_t maxHHDM = 0xFFFF'FFC0'0000'0000;

    constexpr uint64_t kernelHeapStart = 0xFFFF'FFC0'0000'0000;
    constexpr uint64_t kernelHeapEnd = 0xFFFF'FFFF'8000'0000;

    constexpr uint64_t kernelVirtAddr = 0xFFFF'FFFF'8000'0000;
    constexpr uint64_t kernelPhysAddr = 0x000000;   // located at 0x100000, but page starting at 0

    enum EFI_MEMORY_TYPE {
        EfiReservedMemoryType,
        EfiLoaderCode,
        EfiLoaderData,
        EfiBootServicesCode,
        EfiBootServicesData,
        EfiRuntimeServicesCode,
        EfiRuntimeServicesData,
        EfiConventionalMemory,
        EfiUnusableMemory,
        EfiACPIReclaimMemory,
        EfiACPIMemoryNVS,
        EfiMemoryMappedIO,
        EfiMemoryMappedIOPortSpace,
        EfiPalCode,
        EfiPersistentMemory,
        EfiMaxMemoryType
    };

    struct __attribute__((packed)) EFI_MEMORY_DESCRIPTOR {  // bruh these gummy hardcoded structs
        uint32_t type;           // UEFI memory type
        uint32_t padding;
        uint64_t physicalStart;  // physical address of the block
        uint64_t virtualStart;   // only used if SetVirtualAddressMap is called
        uint64_t numberOfPages;  // size in 4KB pages
        uint64_t attribute;      // capabilities of this memory (caching allowed, read-only, etc)
    };


    struct HeapNode {   // should i use packed here? it would reduce the struct size to the minimum so might be useful
        HeapNode *prev; // need to store prev for grouping multiple free nodes, right?
        HeapNode *next;
        uint64_t size;
        bool free;
    };

    struct HeapData {
        uint64_t TotalCapacity;
        uint64_t HeapStructSize;
        int TotalBlocks;
        uint64_t TotalUsed;
    };

    struct WalkPagesRetType {
        uint64_t base;
        uint64_t offsetMask;
    };


    class MemoryManager {
    public:
        MemoryManager();

        // MemoryManager(const MemoryManager) = delete;
        // MemoryManager& operator=(const MemoryManager&) = delete;
        // ~MemoryManager() = default;

        static MemoryManager& GetManager() {
            return *Instance;
        }

        int InitializeUsableMemoryMap(const EntryTypes::KernelEntryPacket *entryPacket);

        uint64_t GetOccupiedRamAmount();

        uint64_t RequestFrame();

        void FreeFrame(uint64_t frameAddr);

        inline uint64_t FormatPageEntry(uint64_t address, bool writeEnabled, bool userLevel, bool massivePage) {
            return address | 1u | static_cast<uint64_t>(writeEnabled) << 1 | static_cast<uint64_t>(userLevel) << 2 | static_cast<uint64_t>(massivePage) << 7;
        }

        int InitPaging(uint64_t realFrameBufferAddr, uint64_t frameBufferSize);

        uint64_t CreateSinglePageMap();

        template <typename T = void>
        inline T* PhysicalAddressToPtr(uint64_t addr) {
            return reinterpret_cast<T*>(pagingEnabled ? virtualMemory + addr : addr);
        }

        template <typename T = void>
        static inline T* Phys2Virt(T *addr) {
            return reinterpret_cast<T*>(reinterpret_cast<uint64_t>(addr) | virtualMemory);
        }
        template <typename T = void>
        static inline T* Virt2Phys(T *addr) {
            return reinterpret_cast<T*>(reinterpret_cast<uint64_t>(addr) & ~virtualMemory);
        }

        static inline uint64_t Phys2Virt(uint64_t addr) {
            return addr | virtualMemory;
        }
        static inline uint64_t Virt2Phys(uint64_t addr) {
            return addr & ~virtualMemory;
        }

        uint64_t* LoadPageEntry(uint64_t entry);

        int MapAddress(uint64_t virtAddr, uint64_t realAddr, bool writeEnabled, bool userLevel, int pageSizeLevel, uint64_t flags = 0);

        int RequestPage(uint64_t virtAddr);

        WalkPagesRetType WalkPages(uint64_t virtAddr);

        uint64_t MapMMIO(uint64_t mmioAddress, uint64_t size, uint64_t flags, int pageSizeLevel);

        int InitHeap(uint64_t startingSizeBytes);

        void * kmalloc(uint64_t bytes);

        void getTotalHeapUsed(HeapData &data);

        inline uint64_t getFrameBufferAddress() {
            return frameBufferMMIO;
        }


        void kfree(void *ptr);

        uint64_t totalRAMSize;
        uint64_t hardwareUsedRAM;
        uint64_t otherReservedRAM;

    private:
        static MemoryManager *Instance;
        uint8_t *usableMemoryMap;
        int memoryMapLength;
        uint64_t maxUsableRealAddr;
        uint64_t pml4RealAddr;
        bool supports1GBPages = false;
        bool pagingEnabled = false;     // bootloader enables basic paging, so use identity mapped addresses until this turns on
        int lastAllocatedFrameIndex = 0;    // points to the last index + 1

        int mmioIndex = 0;  // num 4kib pages mapped so far
        // maxIndex < 0x10'0000'0000 / 0x1000

        uint64_t frameBufferMMIO = 0;

        HeapNode *head;

        inline bool _Supports1GBPages();
    };
}

#endif