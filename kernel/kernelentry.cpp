#include "types.hpp"
#include "Drivers/VBE/VBE.hpp"
#include "Drivers/VBE/FONT.h"
#include "Core/MemoryManager.hpp"
#include "Core/InterruptManager.hpp"
#include "Drivers/BlockDevices/DriveManager.hpp"


// alignas(16) static uint8_t kernelStack[16384]; // 16 KiB stack
// extern "C" {
//     volatile uint64_t initial_stack_top = reinterpret_cast<uint64_t>(kernelStack) + sizeof(kernelStack);
// }

using namespace Kernel;

volatile const uint16_t *BootSettings = (volatile uint16_t*) (0x1000);

// the bootloader puts the info block array at 0x10000
volatile const EntryTypes::VBEModeInfo *VBEInfos = (volatile EntryTypes::VBEModeInfo *) (0x10000);

uint64_t initialFrameBufferStart = 0xFFFFFF8000000000ull; // where it is in virtual memory

VBE::Display *primaryDisplay = nullptr;

const char* ExceptionMessages[32] = {
        "Divide by Zero",               // 0
        "Debug",                        // 1
        "Non-Maskable Interrupt",       // 2
        "Breakpoint",                   // 3
        "Overflow",                     // 4
        "Bound Range Exceeded",         // 5
        "Invalid Opcode",               // 6
        "Device Not Available",         // 7
        "Double Fault",                 // 8
        "Coprocessor Segment Overrun",  // 9 (Legacy)
        "Invalid TSS",                  // 10
        "Segment Not Present",          // 11
        "Stack-Segment Fault",          // 12
        "General Protection Fault",     // 13
        "Page Fault",                   // 14
        "Reserved",                     // 15
        "x87 Floating-Point Exception", // 16
        "Alignment Check",              // 17
        "Machine Check",                // 18
        "SIMD Floating-Point Exception",// 19
        "Virtualization Exception",     // 20
        "Reserved", "Reserved", "Reserved", "Reserved", "Reserved", 
        "Reserved", "Reserved", "Reserved", "Reserved", 
        "Security Exception",           // 30
        "Reserved"                      // 31
    };

void CPU_EXCEPTION(INT::Registers *regs) {
    if (primaryDisplay == nullptr) return;
    VBE::Display &display = *primaryDisplay;

    const VBE::Color back = display.GetRGB(0,0,255);
    const VBE::Color color = display.GetRGB(255,255,255);

    display.ClearFront(back);
    display.PutStringFront(":(", 16, 0, 0, color, back);

    display.PutStringFront("=== CPU EXCEPTION ===", 0, 256, color, back);
    
    // Print the human-readable error!
    if (regs->int_no < 32) {
        display.PutStringFront(ExceptionMessages[regs->int_no], 0, 272, color, back);
    } else {
        display.PutStringFront("Unknown Exception", 0, 272, color, back);
    }

    display.PutStringFront("Interrupt Number: ", 0, 288, color, back);
    display.PutULLFront(regs->int_no, 10, 18*8, 288, color, back);

    // If it's a Page Fault (14), print CR2
    if (regs->int_no == 14) {
        uint64_t faulting_address;
        __asm__ volatile("mov %%cr2, %0" : "=r" (faulting_address));
        
        display.PutStringFront("Faulting Address: 0x", 0, 320, color, back);
        display.PutULLFront(faulting_address, 16, 20*8, 320, color, back);
    }

    // Print Instruction Pointer to know WHERE it crashed
    display.PutStringFront("Instruction Pointer (RIP): 0x", 0, 336, color, back);
    display.PutULLFront(regs->rip, 16, 29*8, 336, color, back);


}

struct __attribute__((packed)) testIDT {
    uint16_t limit;
    uint64_t base;
};


void CRASH() {
    testIDT null_idt;
    null_idt.limit = 0;
    null_idt.base = 0;

    // Load bad IDT and trigger software interrupt 0
    __asm__ volatile (
        "lidt %0\n\t"
        "int3"
        :
        : "m"(null_idt)
    );
}

void InitCPU() {
    // enable SSE
    uint64_t cr0, cr4;
    asm volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1ULL << 2); // clear emulation
    cr0 |= (1ULL << 1);  // set monitor coprocessor
    asm volatile("mov %0, %%cr0" :: "r"(cr0));

    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 9) | (1ULL << 10); // set OSFXSR and OSXMMEXCPT
    asm volatile("mov %0, %%cr4" :: "r"(cr4));

    // reprogram IA32_PAT (MSR 0x277) so "PAT4 (bit 12 on 2MiB pages) = Write-Combining (0x01)"
    uint32_t low, high;
    asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(0x277));
    uint64_t pat = (static_cast<uint64_t>(high) << 32) | low;
    
    pat &= ~(0xFFULL << 32); // clear PAT4
    pat |= (0x01ULL << 32);  // set PAT4 -> write combining (0x01)
    // ^ BLAZINGLY fast screen writes
    
    low = static_cast<uint32_t>(pat);
    high = static_cast<uint32_t>(pat >> 32);
    asm volatile("wrmsr" :: "a"(low), "d"(high), "c"(0x277));
}



extern "C" void kernel_main(const EntryTypes::KernelEntryPacket *kernelEntryPacket) {
    InitCPU(); // makes screen go BLAZINGLY fast

    const volatile EntryTypes::GopModeInfo &gopmode = kernelEntryPacket->ModeTablePtr[kernelEntryPacket->ModeSelected];

    VBE::Display mainDisplay(gopmode, reinterpret_cast<uint8_t *>(initialFrameBufferStart + (kernelEntryPacket->FrameBufferBase & 0x1FFFFFull)));
    primaryDisplay = &mainDisplay;

    mainDisplay.ClearFront(VBE::BLACK);


    MEM::MemoryManager memMgr;

    memMgr.InitializeUsableMemoryMap(kernelEntryPacket);

    memMgr.InitPaging(kernelEntryPacket->FrameBufferBase, kernelEntryPacket->FrameBufferSize);
    mainDisplay.SetFrameBuffer(reinterpret_cast<volatile uint8_t*>(memMgr.getFrameBufferAddress()));


    memMgr.InitHeap(0x4000);    // 16 KiB

    MEM::HeapData heapData;

    memMgr.getTotalHeapUsed(heapData);

    mainDisplay.testPrint("RAM used by heap: ", heapData.HeapStructSize, 10);
    mainDisplay.testPrint("Heap Size: ", heapData.TotalCapacity, 10);
    mainDisplay.testPrint("Heap Used: ", heapData.TotalUsed, 10);
    mainDisplay.testPrint("Num Blocks: ", heapData.TotalBlocks, 10);

    INT::InterruptManager intMgr;
    intMgr.RegisterFallbackHandler(CPU_EXCEPTION);
    for (uint8_t i = 0; i < 32; i++) {
        intMgr.RegisterHandler(i, CPU_EXCEPTION);
    }
    intMgr.enableInterrupts();

    // init done
    mainDisplay.testPrint("Testing reading from sector 2048! ");

    DriveManager::BlockDevices blockDevices;
    
    // uint8_t *sectorReadTest = reinterpret_cast<uint8_t*>(memMgr.kmalloc(512));
    // bool success = blockDevices.readSectors(2048, 1, sectorReadTest);
    // mainDisplay.testPrint("success: ", success, 10);
    // mainDisplay.testPrint("  0: 0x", sectorReadTest[0], 16);
    // mainDisplay.testPrint("  1: 0x", sectorReadTest[1], 16);
    // mainDisplay.testPrint("510: 0x", sectorReadTest[510], 16);
    // mainDisplay.testPrint("511: 0x", sectorReadTest[511], 16);
    // uint8_t *buffer = reinterpret_cast<uint8_t*>(memMgr.kmalloc(512));
    uint8_t buffer[512];

    mainDisplay.testPrint("Success Drives: ", blockDevices.FindDrives(mainDisplay), 10);
    mainDisplay.testPrint("BAR5: 0x", blockDevices.BAR5, 16);

    mainDisplay.testPrint("Success Setup: ", static_cast<int>(blockDevices.setupSata(mainDisplay)), 10);
    mainDisplay.testPrint("Success Read: ", static_cast<int>(blockDevices.sataReadSectors(2048, 1, buffer)), 10);

    mainDisplay.testPrint("[  0]: 0x", buffer[0], 16);
    mainDisplay.testPrint("[  1]: 0x", buffer[1], 16);
    mainDisplay.testPrint("[510]: 0x", buffer[510], 16);
    mainDisplay.testPrint("[511]: 0x", buffer[511], 16);

    DriveManager::Fat32System fat32;
    mainDisplay.testPrint("Success Fat32: ", static_cast<int>(fat32.initFat32()), 10);

    mainDisplay.testPrint("ALL FILES/ DIRECTORIES LIST: ");
    fat32.PrintRoot(mainDisplay);



    DriveManager::Fat32DirEntry file;
    
    mainDisplay.testPrint("Found rand.txt: ", fat32.findEntryInDir(fat32.root(), "RAND    TXT", file), 10);
    
    mainDisplay.testPrint("Found test.txt: ", fat32.findEntryInDir(fat32.root(), "TEST    TXT", file), 10);
    uint8_t* filebuffer = static_cast<uint8_t*>(memMgr.kmalloc(fat32.getReqBufferSize(file.fileSize)));

    mainDisplay.testPrint("test.txt size: ", file.fileSize, 10);
    mainDisplay.testPrint("reading test.txt, bytes left: ", fat32.readFile(file, filebuffer), 10);

    mainDisplay.testPrint(reinterpret_cast<char*>(filebuffer));


    // uint64_t testbytes = memMgr.totalRAMSize / 0x10000;
    // uint64_t count = 0;
    // while (1) {
    //     uint8_t *ptr = reinterpret_cast<uint8_t*>(memMgr.kmalloc(testbytes));
    //     // if (count %50 == 0)
    //         mainDisplay.testPrint("heap  used RAM: ", memMgr.GetOccupiedRamAmount() - memMgr.otherReservedRAM, 10);
    //     if (count %2000 != 0)
    //         mainDisplay.testPrintLine --;
    //     *ptr = 3;
        
    //     count++;
    // }

    while (1) {
        __asm__ volatile("hlt");
    }
}


// extern "C" void kernel_main(const EntryTypes::KernelEntryPacket *kernelEntryPacket) {
//     // CRASH();
//     const volatile EntryTypes::GopModeInfo &gopmode = kernelEntryPacket->ModeTablePtr[kernelEntryPacket->ModeSelected];

//     VBE::Display mainDisplay(gopmode, reinterpret_cast<uint8_t *>(initialFrameBufferStart + (kernelEntryPacket->FrameBufferBase & 0x1FFFFFull)));
//     primaryDisplay = &mainDisplay;

//     mainDisplay.ClearFront(VBE::BLACK);

//     // if (Supports1GBPages()) {
//     //     mainDisplay.ClearFront(mainDisplay.GetRGB(100, 205, 255));
//     // } else {
//     //     mainDisplay.ClearFront(mainDisplay.GetRGB(255, 005, 100));
//     // }

//     MEM::MemoryManager memMgr;

//     memMgr.InitializeUsableMemoryMap(kernelEntryPacket);

//     mainDisplay.testPrint("max usable ram: ", memMgr.totalRAMSize, 10);
//     mainDisplay.testPrint("hardware rsrvd: ", memMgr.hardwareUsedRAM, 10);
//     mainDisplay.testPrint("software rsrvd: ", memMgr.otherReservedRAM, 10);
//     mainDisplay.testPrint("ram usage: (initially its only kernel itself and the ram bitmaps)");
//     mainDisplay.testPrint("init  used RAM: ", memMgr.GetOccupiedRamAmount() - memMgr.otherReservedRAM, 10);
    

//     memMgr.InitPaging(kernelEntryPacket->FrameBufferBase, kernelEntryPacket->FrameBufferSize);
//     mainDisplay.SetFrameBuffer(reinterpret_cast<volatile uint8_t*>(MEM::frameBufferAddressSpace));

//     mainDisplay.testPrint(" <   paging init   >");
    
//     mainDisplay.testPrint("page  used RAM: ", memMgr.GetOccupiedRamAmount() - memMgr.otherReservedRAM, 10);

//     memMgr.InitHeap(0x4000);    // 16 KiB
//     mainDisplay.testPrint(" <   heap init /w 16 KiB   >");

//     mainDisplay.testPrint("heap  used RAM: ", memMgr.GetOccupiedRamAmount() - memMgr.otherReservedRAM, 10);

//     mainDisplay.testPrint(" <   kmalloc(0x3F00)   >");
//     uint8_t *testPtr1 = static_cast<uint8_t*>(memMgr.kmalloc(0x3F00));

//     mainDisplay.testPrint("heap  used RAM: ", memMgr.GetOccupiedRamAmount() - memMgr.otherReservedRAM, 10);

//     mainDisplay.testPrint(" <   kmalloc(0x1000)   >");
//     uint8_t *testPtr2 = static_cast<uint8_t*>(memMgr.kmalloc(0x1000));

//     mainDisplay.testPrint("heap  used RAM: ", memMgr.GetOccupiedRamAmount() - memMgr.otherReservedRAM, 10);

//     mainDisplay.testPrint(" <   kfree(ptr1)   >");
//     memMgr.kfree(testPtr1);
//     mainDisplay.testPrint("heap  used RAM: ", memMgr.GetOccupiedRamAmount() - memMgr.otherReservedRAM, 10);

//     MEM::HeapData heapData;

//     memMgr.getTotalHeapUsed(heapData);

//     mainDisplay.testPrint("RAM used by heap: ", heapData.HeapStructSize, 10);
//     mainDisplay.testPrint("Heap Size: ", heapData.TotalCapacity, 10);
//     mainDisplay.testPrint("Heap Used: ", heapData.TotalUsed, 10);
//     mainDisplay.testPrint("Num Blocks: ", heapData.TotalBlocks, 10);

//     void *ptrsList[100];

//     for (int i = 0; i < 100; i++) {
//         ptrsList[i] = memMgr.kmalloc(4095 - sizeof(MEM::HeapNode));    // allocate one less bytes than page size on purpose
//     }
    
//     mainDisplay.testPrint(" <   malloc (100 pointers)   >");
//     mainDisplay.testPrint("heap  used RAM: ", memMgr.GetOccupiedRamAmount() - memMgr.otherReservedRAM, 10);


//     memMgr.getTotalHeapUsed(heapData);

//     mainDisplay.testPrint("RAM used by heap: ", heapData.HeapStructSize, 10);
//     mainDisplay.testPrint("Heap Size: ", heapData.TotalCapacity, 10);
//     mainDisplay.testPrint("Heap Used: ", heapData.TotalUsed, 10);
//     mainDisplay.testPrint("Num Blocks: ", heapData.TotalBlocks, 10);


//     for (int i = 0; i < 100; i++) {
//         memMgr.kfree(ptrsList[i]);
//     }

//     mainDisplay.testPrint(" <   free (100 pointers)   >");
//     mainDisplay.testPrint("heap  used RAM: ", memMgr.GetOccupiedRamAmount() - memMgr.otherReservedRAM, 10);


//     memMgr.getTotalHeapUsed(heapData);

//     mainDisplay.testPrint("RAM used by heap: ", heapData.HeapStructSize, 10);
//     mainDisplay.testPrint("Heap Size: ", heapData.TotalCapacity, 10);
//     mainDisplay.testPrint("Heap Used: ", heapData.TotalUsed, 10);
//     mainDisplay.testPrint("Num Blocks: ", heapData.TotalBlocks, 10);
        

//     INT::InterruptManager intMgr;
//     intMgr.RegisterFallbackHandler(CPU_EXCEPTION);
//     for (uint8_t i = 0; i < 32; i++) {
//         intMgr.RegisterHandler(i, CPU_EXCEPTION);
//     }
//     intMgr.enableInterrupts();

//     // -- should trigger divide by 0
//     // int test = 5;
//     // int test2 = 0;
//     // int test3 = test / test2;

//     uint64_t testbytes = memMgr.totalRAMSize / 0x10000;

    
//     for (volatile uint64_t i = 0; i < 10000000000ull; i++) { __asm__ volatile("nop"); }


//     int count = 0;
//     mainDisplay.ClearFront();
//     mainDisplay.testPrintLine = 0;


//     // will allocate memory forever, and attempt to write to it. at some point, memory will run out, kmalloc will return nullptr, and writing to it will cause page fault
//     while (1) {
//         uint8_t *ptr = reinterpret_cast<uint8_t*>(memMgr.kmalloc(testbytes));
//         // if (count %50 == 0)
//             mainDisplay.testPrint("heap  used RAM: ", memMgr.GetOccupiedRamAmount() - memMgr.otherReservedRAM, 10);
//         if (count %2000 != 0)
//             mainDisplay.testPrintLine --;
//         *ptr = 3;
        
//         count++;
//     }

//     // -- should trigger page fault
//     // uint64_t testAddr = 0x5238;
//     // *reinterpret_cast<uint8_t *>(testAddr) = 5;


//     while (1) {
//         __asm__ volatile("hlt");
//     }
// }