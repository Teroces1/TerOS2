#include "DriveManager.hpp"
#include "Core/MemoryManager.hpp"
#include "Drivers/VBE/VBE.hpp"

using namespace DriveManager;

BlockDevices *BlockDevices::Instance = nullptr;

BlockDevices::BlockDevices() {
    Instance = this;
}

// alignas(1024) volatile HbaCommandHeader CommandList[32];
// alignas(256) volatile uint8_t RecievedFis[256];
// alignas(128) volatile HbaCommandTable CommandTable; // can make array of 32

// port 0x1F3 : LBA low register (bits 0-7)
// port 0x1F4 : LBA mid regsiter (bits 8-15)
// port 0x1F5 : LBA high regsiter (bits 16-23)
// port 0x1F6 : Drive / head register (selects physical drive being accessed, holds top 4 bits of 28 lba address)
//      - bit 7 and 5 must always be 1 for compatibility
//      - bit 6 enables LBA
//      - bit 4 selects master drive (1 for slave, 0 for master)
//
// port 0x1F2 : Sector count register (tells drive how many consecutive sectors to read in this operation)
//      - writing 0 means reading 256 sectors
//
// port 0x1F1 : error register
//
// port 0x1F7 : command (when writing) / status (when reading) register
//      - ATA opcodes:
//          - 0x20: read sectors with retry (256 words)
//          - 0x30: write sectors (256 words). wait for DRQ before writing
//          - 0xEC: identify device (256 words). returns (model string, serial number, total LBA sector count, support for 48 bit LBA) - returns 0 on data read if no drive exists
//          - 0xE7: cache flush. must be sent after writing sectors
//          - 0x24: read sectors extended (256). uses 48 bit LBA. load second half using second pass of same lba registers (high first)
//
//      - reading returns 8 bit status:
//          - bit 7 (busy (BSY): when 1 the drive is preparing data, ignoring commands)
//          - bit 6 (drive ready (DRDY): the drive is ready to accept commands)
//          - bit 5 (drive fault (DF) : hardware write fault occured)
//          - bit 3 (data request (DRQ): when 1 the drive finished loading data into its buffer)
//          - bit 0 (error (ERR): triggers when lba is out of bounds)
//
// port 0x1F0 : data register (16 bits) - reads 2 bytes at a time, 256 times per sector

// works on legacy ide controller
// use qemu flags
/*
-device piix4-ide,id=ide \
  -drive if=none,id=disk,format=raw,file=build/os.img \
  -device ide-hd,drive=disk,bus=ide.0
*/
bool BlockDevices::legacyReadSectors(uint64_t lba, uint8_t count, uint8_t* buffer) {
    // each sector is 512 bytes, so buffer must be count*512 bytes long
    outb(0x1F6, 0xE0 | static_cast<uint8_t>((lba >> 24) & 0x0F));    // write to head register
    outb(0x1F5, static_cast<uint8_t>((lba >> 16) & 0xFF));  // high
    outb(0x1F4, static_cast<uint8_t>((lba >> 8) & 0xFF));   // mid
    outb(0x1F3, static_cast<uint8_t>(lba & 0xFF));          // low

    outb(0x1F2, static_cast<uint8_t>(count));   // sector read count

    
    outb(0x1F7, 0x20);  // read command

    uint16_t sectorsCount = count == 0 ? 256 : count;

    for (uint16_t i = 0; i < sectorsCount; i++) {
        while (true) {
            uint8_t status = inb(0x1F7);
            
            if (!(status & 0x80) && (status & 0x01)) return false; // error

            if (!(status & 0x80) && (status & 0x08)) break;
        }
        

        uint16_t *bufferW = reinterpret_cast<uint16_t*>(buffer);  // usually everything is kept as uint8_t* instead of void*

        for (int j = 0; j < 256; j++) {
            bufferW[i*256 + j] = inw(0x1F0);    // read
        }

    }
    return true;
}


// port 0xCF8 : PCI config address - write 32 bit packed address telling which bus, device, function, and register offset to inspect
//      - bit 31 - enable bit (must be 1)
//      - bit 30-24 - reserved (0)
//      - bit 23-16 - bus number (0-255 - qemu's ICH9 AHCI is on 0)
//      - bit 15-11 - device (slot) (0-31)
//      - bit 10-8 - function (0-7)
//      - bit 7-2 - register offset (byte offset into PCI config header, 4 byte aligned so bit 0-1 = 0)
//
//      - register offsets -> return value
//      - 0x04 (command register, not return): set bit 2 (bus master enable) and bit 1 (memory space enable) so the AHCI can use DMA to write sectors to ram
//      - 0x00 -> vendor id (0-15), device id (16-31); if vendor is 0xFFFF, no device exists         -- test: intel is 0x8086, device 0x2922
//      - 0x08 -> revision id (0-7), prog IF (8-15), subclass (16-23), classcode (24-31)
//      - 0x10 -> BAR0 (modern combines this (low) with 0x14 (high bits) to form 64 address)
//      - 0x14 -> BAR1
//      - 0x18 -> BAR2
//      - 0x1C -> BAR3
//      - 0x20 -> BAR4
//      - 0x24 (ABAR/ BAR5) -> base address register 5 : return val & 0xFFFFFFF0 = 32 bit physical base address of AHCI HBA registers
// port 0xCFC : PCI config data - returns the 32 bit value

// check for AHCI (SATA): class 0x01 (mass storage), subclass 0x06 (sata), prog if 0x01 (AHCI 1.0)
// check for IDE (legacy ATA): class 0x01 (mass storage), subclass 0x01 (ide controller)
//      ^ verify with inb(0x1F7) != 0xFF if using

// subclass 0x08 = NVMe

// check for xHCI (USB): class 0x0C, subclass 0x03, prog if 0x30 : map its BAR0, bios/uefi handoff, setup ring buffers (command ring, event ring, transfer ring)
// ai notes: Once you see an interface with Class 0x08 (Mass Storage), Subclass 0x06 (SCSI), and Protocol 0x50 (Bulk-Only), you communicate over its Bulk-IN and Bulk-OUT endpoints by wrapping commands in a 31-byte CBW (Command Block Wrapper) and reading a 13-byte CSW (Command Status Wrapper).
// ai notes2: Inside those CBW packets, USB flash drives don't speak ATA commands (0x20/0x25)—they speak SCSI commands like INQUIRY (0x12), READ CAPACITY (10) (0x25), and READ (10) (0x28).



bool BlockDevices::FindDrives(VBE::Display &mainDisplay) {
    for (int bus = 0; bus < 256; bus++) {
        for (int device = 0; device < 32; device++) {
            for (int function = 0; function < 8; function++) {

                // get device
                uint32_t addr = 0x80000000 | (bus << 16) | (device << 11) | (function << 8);
                
                outl(0xCF8, addr | 0x00);
                uint32_t deviceid = inl(0xCFC);

                if ((deviceid & 0xFFFF) == 0xFFFF) {
                    if (function == 0) break;
                    continue;
                };   // no device

                outl(0xCF8, addr | 0x08);
                uint32_t devicetype = inl(0xCFC);

                if (bus == 0) {
                    mainDisplay.testPrint("Dev: ", device, 10);
                    mainDisplay.testPrint("Func: ", function, 10);
                    mainDisplay.testPrint("ID: 0x", deviceid, 16);
                    mainDisplay.testPrint("Type: 0x", devicetype, 16);
                }
                
                if (((devicetype >> 24) & 0xFF) == 0x01 &&  // class = mass storage
                    ((devicetype >> 16) & 0xFF) == 0x06 &&  // subclass = sata
                    ((devicetype >> 8 ) & 0xFF) == 0x01     // prog if
                ) {
                    satadrive = addr;
                    outl(0xCF8, addr | 0x24);
                    BAR5 = inl(0xCFC);
                }

                if (((devicetype >> 24) & 0xFF) == 0x01 &&  // class = mass storage
                    ((devicetype >> 16) & 0xFF) == 0x01     // subclass = legacy ide
                ) {
                    backupata = addr;
                }
                
                
                if (satadrive && backupata) {
                    return true;
                }
            }
        }
    }

    return (satadrive || backupata) != 0;
}

ERRORS::SataSetupResult BlockDevices::setupSata(VBE::Display &mainDisplay) {
    static_assert(sizeof(Port) == 0x80);

    if (BAR5 == 0) {
        return ERRORS::SataSetupResult::NO_SATA_DEVICE;
    }

    MEM::MemoryManager &mem = MEM::MemoryManager::GetManager();

    // enable pci bus mastering/ access to ram


    rawSataBuffer = reinterpret_cast<uint8_t*>(mem.kmalloc(8192));
    if (rawSataBuffer == nullptr) {
        return ERRORS::SataSetupResult::FAILED_ALLOCATION;
    }

    mainDisplay.testPrint("raw sata buffer (8192 bytes long): 0x", reinterpret_cast<uint64_t>(rawSataBuffer), 16);

    uint64_t alignedVirt = (reinterpret_cast<uint64_t>(rawSataBuffer) + 0xFFF) & ~0xFFFULL;
    auto [alignedPhys, offsetmask] = mem.WalkPages(alignedVirt);

    alignedPhys |= (alignedVirt & offsetmask);

    mainDisplay.testPrint("aligned virtual : 0x", alignedVirt, 16);
    mainDisplay.testPrint("aligned physical: 0x", alignedPhys, 16);

    
    CommandListPtr = reinterpret_cast<volatile HbaCommandHeader*>(alignedVirt + 0x000);
    RecievedFisPtr = reinterpret_cast<volatile uint8_t*>(alignedVirt + 0x400);
    CommandTablePtr = reinterpret_cast<volatile HbaCommandTable*>(alignedVirt + 0x500);



    for (unsigned int i = 0; i < 256; i++) {
        RecievedFisPtr[i] = 0;
    }

    volatile uint64_t *byteptr = reinterpret_cast<volatile uint64_t *>(CommandListPtr);
    for (unsigned int i = 0; i < 128; i++) {
        byteptr[i] = 0;
    }

    volatile uint8_t *byteptr2 = reinterpret_cast<volatile uint8_t *>(CommandTablePtr);
    for (unsigned int i = 0; i < sizeof(HbaCommandTable); i++) {
        byteptr2[i] = 0;
    }

    MmioBar5 = mem.MapMMIO(BAR5, 0x2000, 0x18, 0);

    volatile GBAControlRegs &controller = *(reinterpret_cast<volatile GBAControlRegs *>(MmioBar5));
    volatile Port *ports = reinterpret_cast<volatile Port *>(MmioBar5 + 0x100);

    controller.GlobalHostControl |= 0x80000000;    // enable AHCI

    primaryPort = -1;
    for (int port = 0; port < 32; port++) {
        if ((1U << port) & controller.PortsImplemented) {
            uint32_t ssts = ports[port].SataStatus;
            uint8_t det = ssts & 0x0F;         // Device Detection (3 = device present & PHY established)
            uint8_t ipm = (ssts >> 8) & 0x0F;  // Interface Power Management (1 = active)
            if (det == 3 && ipm == 1 && ports[port].Signature == 0x00000101) {
                primaryPort = port;
                break;
            }
        }
    }

    if (primaryPort == -1) {
        return ERRORS::SataSetupResult::NO_VALID_PORTS;
    }

    volatile Port &port = ports[primaryPort];

    // stop command engine
    port.CommandAndStatus &= ~(1U << 0);
    while (port.CommandAndStatus & (1U << 15));
    
    // stop fis recieve engine
    port.CommandAndStatus &= ~(1U << 4);
    while (port.CommandAndStatus & (1U << 14));

    uint64_t cmdListPhys = alignedPhys;
    port.CommandListBaseAddressLow = static_cast<uint32_t>(cmdListPhys & 0xFFFFFFFF);
    port.CommandListBaseAddressHigh = static_cast<uint32_t>(cmdListPhys >> 32);
    
    uint64_t fisAddrPhys = alignedPhys + 0x400;
    port.FisBaseAddressLow = static_cast<uint32_t>(fisAddrPhys & 0xFFFFFFFF);
    port.FisBaseAddressHigh = static_cast<uint32_t>(fisAddrPhys >> 32);

    
    // since we are only using a single command, only set the first element
    
    // for (int i = 0; i < 1; i++) {
        uint64_t cmdTablePhys = alignedPhys + 0x500;
        CommandListPtr[0].ctba = static_cast<uint32_t>(cmdTablePhys & 0xFFFFFFFF);
        CommandListPtr[0].ctbau = static_cast<uint32_t>(cmdTablePhys >> 32);
    // }
        
    // clear interrupts
    port.InterruptStatus = 0xFFFFFFFF;
    port.CommandAndStatus |= (1U << 4); // start fis first
    port.CommandAndStatus |= (1U << 0); // start command

    return ERRORS::SataSetupResult::SUCCESS;
}

ERRORS::SataReadResult BlockDevices::sataReadSectors(uint64_t lba, uint32_t count, uint8_t* buffer) {
    if (primaryPort == -1) {
        return ERRORS::SataReadResult::NO_SATA_PORT;
    }
    if (count == 0) return ERRORS::SataReadResult::SUCCESS;


    volatile Port *ports = reinterpret_cast<volatile Port *>(MmioBar5 + 0x100);
    volatile Port &port = ports[primaryPort];

    uint64_t currentVirtAddr = reinterpret_cast<uint64_t>(buffer);
    uint64_t bytesLeft = count * 512ULL;


    while (bytesLeft > 0) {
        while ((port.TaskFileData & (0x80 | 0x08)) != 0);

        port.InterruptStatus = 0xFFFFFFFF;

        CommandListPtr[0].cfl = sizeof(FisRegH2D) / 4; // fis length in dwords
        CommandListPtr[0].a = 0;
        CommandListPtr[0].w = 0; // device to host write
        CommandListPtr[0].p = 0;
        CommandListPtr[0].c = 1;
        CommandListPtr[0].prdbc = 0;
        // pmp, r, and b left untouched?



        volatile uint8_t *byteptr2 = reinterpret_cast<volatile uint8_t *>(CommandTablePtr);
        for (unsigned int i = 0; i < sizeof(HbaCommandTable); i++) {
            byteptr2[i] = 0;
        }

        int numPrdtEntries = 0;
        uint64_t predictedNextPage = 1; // no base can be 1, so first iteration will never equal

        uint64_t batchBytes = 0;

        while (bytesLeft > 0 && numPrdtEntries < 32) {
            auto [physBase, offsetMask] = MEM::MemoryManager::GetManager().WalkPages(currentVirtAddr);
            if (offsetMask == 0) {
                return ERRORS::SataReadResult::UNMAPPED_BUFFER;
            }
            
            uint64_t numBytesLeftInPage = 1 + offsetMask - (offsetMask & currentVirtAddr);

            uint64_t bytesNeededFromPage = bytesLeft > numBytesLeftInPage ? numBytesLeftInPage : bytesLeft;
            bytesLeft -= bytesNeededFromPage;   // minimum 0, no roll over


            if (physBase == predictedNextPage && (CommandTablePtr[0].prdt_entry[numPrdtEntries-1].dbc + bytesNeededFromPage) < 0x400000) {
                // append to previous prdt
                CommandTablePtr[0].prdt_entry[numPrdtEntries-1].dbc += bytesNeededFromPage;
                predictedNextPage = physBase + offsetMask + 1;
                currentVirtAddr += bytesNeededFromPage;
                batchBytes += bytesNeededFromPage;
                continue;
            }

            predictedNextPage = physBase + offsetMask + 1;

            CommandTablePtr[0].prdt_entry[numPrdtEntries].dba = static_cast<uint32_t>((physBase | (offsetMask & currentVirtAddr)) & 0xFFFFFFFF);
            CommandTablePtr[0].prdt_entry[numPrdtEntries].dbau = static_cast<uint32_t>((physBase | (offsetMask & currentVirtAddr)) >> 32);
            CommandTablePtr[0].prdt_entry[numPrdtEntries].dbc = bytesNeededFromPage - 1;
            // CommandTable.prdt_entry[numPrdtEntries].i = 1;

            numPrdtEntries ++;
            currentVirtAddr += bytesNeededFromPage;
            batchBytes += bytesNeededFromPage;
        }
        
        CommandListPtr[0].prdtl = numPrdtEntries; // set entries used

        if (numPrdtEntries == 32) {
            // add protection if max entries reached, and num bytes is not %512
            uint64_t overflow = batchBytes & 0x1FFULL;
            batchBytes &= ~0x1FFULL;
            currentVirtAddr -= overflow;
            bytesLeft += overflow;
            CommandTablePtr[0].prdt_entry[31].dbc -= overflow;
        }

        CommandTablePtr[0].prdt_entry[numPrdtEntries - 1].i = 1;


        uint16_t batchCount = static_cast<uint16_t>(batchBytes >> 9);

        volatile FisRegH2D &fis = *reinterpret_cast<volatile FisRegH2D*>(CommandTablePtr[0].cfis);

        fis.fis_type = 0x27; // FIS_TYPE_REG_H2D
        fis.c = 1;  // command
        fis.command = 0x25; // READ DMA EXT
        fis.device = 0x40;  // LBA mode
        fis.lba0 = static_cast<uint8_t>(lba & 0xFF);
        fis.lba1 = static_cast<uint8_t>((lba >> 8) & 0xFF);
        fis.lba2 = static_cast<uint8_t>((lba >> 16) & 0xFF);
        fis.lba3 = static_cast<uint8_t>((lba >> 24) & 0xFF);
        fis.lba4 = static_cast<uint8_t>((lba >> 32) & 0xFF);
        fis.lba5 = static_cast<uint8_t>((lba >> 40) & 0xFF);
        fis.countl = static_cast<uint8_t>(batchCount & 0xFF);
        fis.counth = static_cast<uint8_t>((batchCount >> 8) & 0xFF);


        port.CommandIssue = (1U << 0); // command at 0
        while (true) {
            if ((port.CommandIssue & (1U << 0)) == 0) break;
            if (port.InterruptStatus & (1U << 30)) { // Task File Error (bit 30)
                return ERRORS::SataReadResult::DISK_ERROR;
            }
        }
        if (port.TaskFileData & 0x01) { // final ATA ERR bit check
            return ERRORS::SataReadResult::DISK_ERROR;
        }

        lba += batchCount;
    }




    return ERRORS::SataReadResult::SUCCESS;
}


constexpr uint8_t ESP_GUID[16] = {
    0x28, 0x73, 0x2A, 0xC1, // C12A7328 (little-endian)
    0x1F, 0xF8,             // F81F (little-endian)
    0xD2, 0x11,             // 11D2 (little-endian)
    0xBA, 0x4B,             // BA4B (big-endian)
    0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B // 00A0C93EC93B (big-endian)
};

bool isEspGuid(const uint8_t *guid) {
    for (int i = 0; i < 16; i++) {
        if (guid[i] != ESP_GUID[i]) return false;
    }
    return true;
}



ERRORS::Fat32InitResult Fat32System::initFat32() {
    static_assert(sizeof(Fat32DirEntry) == 32, "Fat32DirEntry must be 32 bytes");

    BlockDevices &sataReader = BlockDevices::GetManager();
    MEM::MemoryManager &memMgr = MEM::MemoryManager::GetManager();

    
    alignas(16) uint8_t sectorBytes[512*3]; // 3 sectors
    GptHeader &gptHeader = *reinterpret_cast<GptHeader*>(sectorBytes);
    ERRORS::SataReadResult readRes = sataReader.sataReadSectors(1, 1, reinterpret_cast<uint8_t*>(&gptHeader));

    if (readRes != ERRORS::SataReadResult::SUCCESS) {
        // TODO: add better error reporting in the future
        return ERRORS::Fat32InitResult::DRIVE_READ_FAILURE;
    }

    if (gptHeader.signature != 0x5452415020494645) {
        return ERRORS::Fat32InitResult::MISSING_GPT_HEADER;
    }

    

    GptPartitionEntry *partitionEntries = reinterpret_cast<GptPartitionEntry*>(sectorBytes + 512);  // 4 fit into a sector?

    readRes = sataReader.sataReadSectors(gptHeader.partition_entry_lba, 1, reinterpret_cast<uint8_t*>(partitionEntries));

    if (readRes != ERRORS::SataReadResult::SUCCESS) {
        // TODO: add better error reporting in the future
        return ERRORS::Fat32InitResult::DRIVE_READ_FAILURE;
    }

    
    
    // scan the 4 partitions for a valid esp partition
    uint64_t targetPartitionLba = 0;
    for (int i = 0; i < 4; i++) {
        if (partitionEntries[i].starting_lba != 0 && isEspGuid(partitionEntries[i].partition_type_guid)) {
            targetPartitionLba = partitionEntries[i].starting_lba;
            break;
        }
    }

    if (targetPartitionLba == 0) {
        return ERRORS::Fat32InitResult::NO_ESP_PARTITION;
    }



    Fat32BootSector &bootSector = *reinterpret_cast<Fat32BootSector*>(sectorBytes + 1024);

    readRes = sataReader.sataReadSectors(targetPartitionLba, 1, reinterpret_cast<uint8_t*>(&bootSector));

    if (readRes != ERRORS::SataReadResult::SUCCESS) {
        // TODO: add better error reporting in the future
        return ERRORS::Fat32InitResult::DRIVE_READ_FAILURE;
    }


    if (bootSector.bootSectorSignature != 0xAA55) {
        return ERRORS::Fat32InitResult::MISSING_BOOT_SECTOR_SIGNATURE;
    }

    constexpr char EXPECTED_LABEL[11] = {'T', 'E', 'R', 'O', 'S', '_', 'E', 'F', 'I', ' ', ' '};

    for (int i = 0; i < 11; i++) {
        if (bootSector.volumeLabel[i] != EXPECTED_LABEL[i]) {
            return ERRORS::Fat32InitResult::INVALID_VOLUME_LABEL;
        }
    }

    partitionStartLba = targetPartitionLba;
    sectorsPerCluster = bootSector.sectorsPerCluster;
    fatStartLBA = targetPartitionLba + bootSector.reservedSectorCount;
    dataStartLba = fatStartLBA + (static_cast<uint64_t>(bootSector.numFats) * static_cast<uint64_t>(bootSector.fatSize32));
    rootCluster = bootSector.rootCluster;



    

    return ERRORS::Fat32InitResult::SUCCESS;
}


uint32_t Fat32System::GetNextCluster(uint32_t cluster) {
    uint32_t sectorLba = fatStartLBA + cluster / (512/4);

    if (sectorLba != cachedSector) {
        if (BlockDevices::GetManager().sataReadSectors(sectorLba, 1, reinterpret_cast<uint8_t*>(cachedFat)) != ERRORS::SataReadResult::SUCCESS) {
            return 0x0FFFFFFF; // TODO: better error reporting
        }
        cachedSector = sectorLba;
    }

    uint32_t val = cachedFat[cluster % (512/4)];
    return val & 0x0FFFFFFF;
}

void convFileName(bool directory, char *name, char* ext, char* result) {
    int i = 0;
    result[i++] = '[';
    result[i++] = directory ? 'd' : 'f';
    result[i++] = ']';
    result[i++] = ' ';
    
    int lastSpace = 8;
    for (int j = 0; j < 8; j++) {
        if (lastSpace == 8 && name[j] == ' ') lastSpace = j;
        else if (name[j] != ' ') lastSpace = 8;

        result[i++] = name[j];
    }

    i -= (8 - lastSpace);   // cut off the terminating spaces

    if (!directory) {
        result[i++] = '.';
        lastSpace = 3;
        for (int j = 0; j < 3; j++) {
            if (lastSpace == 3 && ext[j] == ' ') lastSpace = j;
            else if (ext[j] != ' ') lastSpace = 3;

            result[i++] = ext[j];
        }

        if (lastSpace == 0) {
            i--;    // so '.' gets subtracted
        }

        i -= (3 - lastSpace);   // cut off the terminating spaces
    }

    for (int j = i; j < 17; j++) {
        result[j] = '\0';
    }
}


void Fat32System::PrintRoot(VBE::Display &mainDisplay) {
    MEM::MemoryManager &mem = MEM::MemoryManager::GetManager();

    uint32_t cluster = rootCluster;

    char finalName[4+8+1+3+1]; // 4 long prefix + 8 long name + dot + 3 ext + \0

    Fat32DirEntry *entries = reinterpret_cast<Fat32DirEntry*>(mem.kmalloc(512*sectorsPerCluster));
    if (entries == nullptr) return;

    
    while (cluster < 0x0FFFFFF8) {
        if (BlockDevices::GetManager().sataReadSectors(clusterToLba(cluster), sectorsPerCluster, reinterpret_cast<uint8_t*>(entries)) != ERRORS::SataReadResult::SUCCESS) return;

        int i = 0;
        while (i < (512/32 * sectorsPerCluster) && entries[i].name[0] != 0x00) {
            if (static_cast<uint8_t>(entries[i].name[0]) == 0xE5) { // deleted file
                i++;
                continue;
            }
            if (entries[i].attributes == 0x0F || (entries[i].attributes & 0x08)) { // long file names or a volume ID
                i++;
                continue;
            }

            bool isDirectory = (entries[i].attributes & 0x10) != 0;

            convFileName(isDirectory, entries[i].name, entries[i].ext, finalName);

            mainDisplay.testPrint(finalName);

            i++;
        }


        cluster = GetNextCluster(cluster);
    }

    mem.kfree(entries);
}

bool Fat32System::findEntryInDir(uint32_t dirCluster, const char* target83, Fat32DirEntry& outEntry) {
    MEM::MemoryManager &mem = MEM::MemoryManager::GetManager();

    Fat32DirEntry *entries = reinterpret_cast<Fat32DirEntry*>(mem.kmalloc(512*sectorsPerCluster));
    if (entries == nullptr) return false;

    
    while (dirCluster < 0x0FFFFFF8) {
        if (BlockDevices::GetManager().sataReadSectors(clusterToLba(dirCluster), sectorsPerCluster, reinterpret_cast<uint8_t*>(entries)) != ERRORS::SataReadResult::SUCCESS) {
            mem.kfree(entries);
            return false;
        }

        int i = 0;
        while (i < (512/32 * sectorsPerCluster) && entries[i].name[0] != 0x00) {
            if (static_cast<uint8_t>(entries[i].name[0]) == 0xE5u) { // deleted file
                i++;
                continue;
            }
            if (entries[i].attributes == 0x0F || (entries[i].attributes & 0x08)) { // long file names or a volume ID
                i++;
                continue;
            }
            bool match = true;
            for (int j = 0; j < 11; j++) {
                if (entries[i].name[j] != target83[j]) {
                    match = false;
                    break;
                }
            }

            if (match) {
                outEntry = entries[i];
                mem.kfree(entries);
                return true;
            }

            i++;
        }


        dirCluster = GetNextCluster(dirCluster);
    }

    mem.kfree(entries);

    return false;
}

long long Fat32System::readFile(const Fat32DirEntry& entry, uint8_t* buffer) {
    uint8_t *start = buffer;

    uint32_t cluster = (static_cast<uint32_t>(entry.firstClusterHigh) << 16) | entry.firstClusterLow;
    long long bytesLeft = static_cast<long long>(entry.fileSize);
    while (cluster < 0x0FFFFFF8 && bytesLeft > 0) {
        int sectorsToRead = bytesLeft >= sectorsPerCluster*512 ? sectorsPerCluster : (bytesLeft - 1) / 512 + 1;
        if (BlockDevices::GetManager().sataReadSectors(clusterToLba(cluster), sectorsToRead, buffer) != ERRORS::SataReadResult::SUCCESS) {
            return bytesLeft;
        }

        bytesLeft -= sectorsToRead * 512;
        buffer = reinterpret_cast<uint8_t*>(reinterpret_cast<uint64_t>(buffer) + sectorsToRead*512);

        cluster = GetNextCluster(cluster);
    }

    start[entry.fileSize] = '\0';

    return bytesLeft;   // should be <= 0 if success
}