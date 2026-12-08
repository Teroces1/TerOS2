#ifndef DRIVEMANAGER_H
#define DRIVEMANAGER_H

#include "types.hpp"
#include "Drivers/VBE/VBE.hpp"

using namespace Kernel;

namespace BlockDevices {
    class BlockDevice {
    public:
        virtual ~BlockDevice() = default;

        virtual const char* deviceName() const = 0;
        virtual uint64_t sectorCount() const = 0;
        virtual uint32_t sectorSize() const = 0;

        virtual bool readSectors(uint64_t lba, uint32_t count, void* buffer) = 0;
        virtual bool writeSectors(uint64_t lba, uint32_t count, const void* buffer) = 0;
    };

    // will allow partitions at offsets like 67
    class PartitionBlockDevice {
    private:
        BlockDevice *blockDevice;
        uint64_t startingLba;
        uint64_t sectorCount;
        char name[16];  // padded by space
    public:
        PartitionBlockDevice(BlockDevice* parent, uint64_t startLba, uint64_t count, const char* partName)
            : blockDevice(parent), startingLba(startLba), sectorCount(count) {
            int i = 0;
            while (i < 16 && partName[i] != '\0') {
                name[i] = partName[i];
                i++;
            }

            for (; i < 16; i++) {
                name[i] = ' ';
            }
        }

        const char* deviceName() const override { return name; }
        uint64_t sectorCount() const override { return sectorCount; }
        uint32_t sectorSize() const override { return blockDevice->sectorSize(); }

        bool readSectors(uint64_t lba, uint32_t count, void* buffer) override {
            if (lba + count > sectorCount) return false;
            return parent_->read_sectors(startLba + lba, count, buffer);
        }

        bool writeSectors(uint64_t lba, uint32_t count, const void* buffer) override {
            if (lba + count > sectorCount) return false;
            return parent_->write_sectors(startLba + lba, count, buffer);
        }
    };

    // at ABAR (bar5)
    struct __attribute__((packed)) GBAControlRegs {
        uint32_t HostCapabilities;  // tells how many ports the controller supports (bits 0-4) and command slots per port (8-12)
        uint32_t GlobalHostControl; // bit 31: AHCI enable (set to 1), Bit 0: HBA reset (resets controller, this bit auto gets set back to 0 when done)
        uint32_t __reserved1;
        uint32_t PortsImplemented; // each bit 0-31 represents SATA port. if 1, that port exists

    };

    // FOR EACH PORT:   ABAR + 0x100 + (portidx * 0x80)
    struct __attribute__((packed)) Port {
        uint32_t CommandListBaseAddressLow; // physical base address of command list (up to 32 command headers)
        uint32_t CommandListBaseAddressHigh;
        uint32_t FisBaseAddressLow;         // physical address (256 byte aligned) where incoming status packets are written to
        uint32_t FisBaseAddressHigh;
        uint32_t InterruptStatus;        // status flags for completed commands/ errors. write 0xFFFFFFFF to clear old flags before sending command
        uint32_t InterruptEnable;
        uint32_t CommandAndStatus;
        // bit 0 (start - start processing commands in command list)
        // bit 4 (fis recieve enable - allow port to write recieved fis packets into fisBAddr)
        // bit 14 (fis recieve running - read only, wait for this to be 0 before modifing fisBAddr)
        // bit 15 (command list running - read only, wait for this to be 0 before modifying command list base addr)

        uint32_t reserved1;
        uint32_t TaskFileData;  // uses ATA status/ error registers (busy, drq, err, etc.)
        uint32_t Signature;              // identifies type of SATA plugged in: 0x00000101 = standard sata hard drive (SATA_SIG_ATA), 0xEB140101 = SATAPI (cd/ dvd drive)
        uint32_t SataStatus;             // tells if a drive is plugged into port: bits 0-3 (device detection, 3 = device present and comms established), bits 8-11 (interface power management - value 1 means interface active)
        uint32_t SataControl;
        uint32_t SataError;
        uint32_t SataActive;
        uint32_t CommandIssue;           // each bit (0-31) corresponds to 1 of the 32 command slots in comm list base addr. when command is ready in comm list base addr, set corresponding bit here to 1, and will auto reset to 0 when finished.
        uint32_t SataNotification;
        uint32_t FisBasedSwitchControl;
        uint32_t reserved2[11];  // makes this struct 0x80 bytes long
        uint32_t vendor[4];
    };



    // note from AI: In your SATA/ATA driver: Check the IDENTIFY DEVICE (0xEC) response word 0, bit 7 (Removable Media Device) and block all write commands (0x30 / 0x35) globally in your driver until you've verified everything is 100% safe. (A read-only driver cannot corrupt a drive!).

    struct __attribute__((packed)) HbaCommandHeader {
        uint8_t  cfl : 5;       // Command FIS length in DWORDS (4-byte units). For H2D Register FIS (20 bytes), set to 5.
        uint8_t  a : 1;         // ATAPI (0 for standard SATA hard drive)
        uint8_t  w : 1;         // Write direction (0 = Device to Host / Read, 1 = Host to Device / Write)
        uint8_t  p : 1;         // Prefetchable (set to 0)

        uint8_t  r : 1;         // Reset (0)
        uint8_t  b : 1;         // BIST (0)
        uint8_t  c : 1;         // Clear Busy upon R_OK (set to 1 for automatic cleanup)
        uint8_t  rsv0 : 1;      // Reserved (0)
        uint8_t  pmp : 4;       // Port Multiplier Port (0)

        uint16_t prdtl;         // Physical Region Descriptor Table Length (number of PRDT entries; 1 if reading into a single buffer)
        volatile uint32_t prdbc;// Physical Region Descriptor Byte Count transferred (hardware updates this; zero it before issuing)
        uint32_t ctba;          // Command Table Descriptor Base Address (lower 32 bits — MUST be 128-byte aligned!)
        uint32_t ctbau;         // Command Table Descriptor Base Address (upper 32 bits)
        uint32_t rsv1[4];       // Reserved (set to 0)
    };

    struct __attribute__((packed)) FisRegH2D {
        uint8_t  fis_type;      // Set to 0x27 (FIS_TYPE_REG_H2D)
        uint8_t  pmport : 4;    // Port multiplier (0)
        uint8_t  rsv0 : 3;      // Reserved (0)
        uint8_t  c : 1;         // 1 = Command, 0 = Control (Set to 1!)

        uint8_t  command;       // ATA Command: 0x25 = READ DMA EXT (48-bit LBA), 0x35 = WRITE DMA EXT
        uint8_t  featurel;      // Feature register low byte (0)

        uint8_t  lba0;          // LBA bits 0–7
        uint8_t  lba1;          // LBA bits 8–15
        uint8_t  lba2;          // LBA bits 16–23
        uint8_t  device;        // Set to 0x40 (Bit 6 = LBA mode)

        uint8_t  lba3;          // LBA bits 24–31
        uint8_t  lba4;          // LBA bits 32–39
        uint8_t  lba5;          // LBA bits 40–47
        uint8_t  featureh;      // Feature register high byte (0)

        uint8_t  countl;        // Sector count low byte (bits 0–7)
        uint8_t  counth;        // Sector count high byte (bits 8–15)
        uint8_t  icc;           // Isochronous command completion (0)
        uint8_t  control;       // Control register (0)

        uint8_t  rsv1[4];       // Reserved (0)
    };

    struct __attribute__((packed)) HbaPrdtEntry {
        uint32_t dba;           // Data Base Address (lower 32 bits of destination buffer physical address — must be 2-byte aligned)
        uint32_t dbau;          // Data Base Address (upper 32 bits)
        uint32_t rsv0;          // Reserved (0)
        uint32_t dbc : 22;      // Byte count minus 1! (e.g., for 512 bytes, write 511. Max 4MB per entry, must be odd number)
        uint32_t rsv1 : 9;      // Reserved (0)
        uint32_t i : 1;         // Interrupt on completion (1 = trigger interrupt bit in PxIS when done)
    };

    struct __attribute__((packed)) HbaCommandTable {
        uint8_t      cfis[64];      // Command FIS (copy your 20-byte FisRegH2D into the start of this array)
        uint8_t      acmd[16];      // ATAPI command (unused for SATA hard drives, zero it)
        uint8_t      rsv[48];       // Reserved (zero it)
        HbaPrdtEntry prdt_entry[32]; // Flexible array of 1 or more PRDT entries (starts at offset 0x80)
    };

    class BlockDevice {
    public:
        virtual uint32_t getSectorSize() const = 0; // Usually 512
        virtual bool readSectors(uint64_t lba, uint32_t count, uint8_t* buffer) = 0;
        virtual bool writeSectors(uint64_t lba, uint32_t count, const uint8_t* buffer) = 0;
    };

    class BlockDevices {
    private:
        static BlockDevices *Instance;
        uint32_t satadrive = 0;
        uint32_t backupata = 0;
        int primaryPort = -1;

        uint8_t *rawSataBuffer = nullptr;
        volatile HbaCommandHeader *CommandListPtr = nullptr;
        volatile uint8_t *RecievedFisPtr = nullptr;
        volatile HbaCommandTable *CommandTablePtr = nullptr;

        
    public:
        uint32_t BAR5 = 0;
        uint64_t MmioBar5 = 0;

        static BlockDevices& GetManager() {
            return *Instance;
        }

        BlockDevices();

        bool legacyReadSectors(uint64_t lba, uint8_t count, uint8_t* buffer);
        bool FindDrives(VBE::Display &mainDisplay);
        ERRORS::SataSetupResult setupSata(VBE::Display &mainDisplay);
        ERRORS::SataReadResult sataReadSectors(uint64_t lba, uint32_t count, uint8_t* buffer);
    };

    struct __attribute__((packed)) GptHeader {
        uint64_t signature;                 // should be 0x5452415020494645 : "EFI PART"
        uint32_t revision;                 // ex: 0x00010000 for v1.0
        uint32_t header_size;              // 92 bytes (0x5C)
        uint32_t header_crc32;             // CRC32 of header (with this field set to 0)
        uint32_t reserved;                 // Must be 0
        uint64_t my_lba;                   // LBA of this header (1 for primary)
        uint64_t alternate_lba;            // LBA of the other header (last LBA for primary)
        uint64_t first_usable_lba;         // First usable LBA for partitions (typically 34)
        uint64_t last_usable_lba;          // Last usable LBA for partitions
        uint8_t  disk_guid[16];            // Unique 16-byte disk GUID
        uint64_t partition_entry_lba;      // Starting LBA of partition entry array (typically 2)
        uint32_t num_partition_entries;    // Number of partition entries (typically 128)
        uint32_t size_of_partition_entry;  // Size of each entry in bytes (typically 128)
        uint32_t partition_entry_array_crc32; // CRC32 of the partition entry array
    };

    struct __attribute__((packed)) GptPartitionEntry {
        uint8_t  partition_type_guid[16];   // Identifies the partition type (e.g., EFI System or Basic Data)
        uint8_t  unique_partition_guid[16]; // Unique GUID generated for this specific partition
        uint64_t starting_lba;              // First LBA of the partition (little-endian)
        uint64_t ending_lba;                // Last LBA of the partition, inclusive (little-endian)
        uint64_t attributes;                // Attribute flags (e.g., bit 0 = required, bit 60 = read-only)
        uint16_t partition_name[36];        // Partition name in UTF-16LE (up to 36 code units / 72 bytes)
    };

    #include <stdint.h>

    struct __attribute__((packed)) Fat32BootSector {
        // --- Standard DOS 3.31 BPB (36 bytes) ---
        uint8_t  jmpBoot[3];            // Jump instruction to boot code (e.g., 0xEB 0x58 0x90)
        char     oemName[8];            // OEM identifier string (e.g., "MSWIN4.1" or "mkfs.fat")
        uint16_t bytesPerSector;        // Bytes per sector (typically 512, 1024, 2048, or 4096)
        uint8_t  sectorsPerCluster;     // Sectors per cluster (power of 2: 1, 2, 4, 8, 16, 32, 64, 128)
        uint16_t reservedSectorCount;   // Reserved sectors before the first FAT (typically 32 for FAT32)
        uint8_t  numFats;               // Number of File Allocation Tables (almost always 2)
        uint16_t rootEntryCount;        // Must be 0 for FAT32
        uint16_t totalSectors16;        // Must be 0 for FAT32 (uses totalSectors32 instead)
        uint8_t  mediaType;             // Media descriptor (0xF8 for fixed disk, 0xF0 for removable)
        uint16_t fatSize16;             // Must be 0 for FAT32 (uses fatSize32 instead)
        uint16_t sectorsPerTrack;       // Legacy CHS geometry: sectors per track
        uint16_t numHeads;              // Legacy CHS geometry: number of heads
        uint32_t hiddenSectors;         // LBA offset of this partition (matches startingLba)
        uint32_t totalSectors32;        // Total number of sectors in this FAT32 volume

        // --- FAT32 Extended BPB (54 bytes) ---
        uint32_t fatSize32;             // Size of ONE FAT in sectors
        uint16_t extFlags;              // Mirroring flags (Bits 0-3: active FAT; Bit 7: 0 = mirrored, 1 = single)
        uint16_t fsVersion;             // Filesystem version (must be 0x0000)
        uint32_t rootCluster;           // First cluster of the root directory (usually cluster 2)
        uint16_t fsInfoSector;          // Sector number of the FSInfo structure (usually 1)
        uint16_t backupBootSector;      // Sector number of the backup boot sector (usually 6)
        uint8_t  reserved[12];          // Reserved for future expansion (must be 0)
        uint8_t  driveNumber;           // BIOS drive number (0x80 for hard disk, 0x00 for floppy)
        uint8_t  reserved1;             // Reserved (used by Windows NT; set to 0)
        uint8_t  bootSignature;         // Extended boot signature (0x29 indicates next 3 fields are valid)
        uint32_t volumeId;              // 32-bit Volume Serial Number
        char     volumeLabel[11];       // Volume label padded with spaces (e.g., "NO NAME    ")
        char     fsType[8];             // Filesystem type string, space-padded: "FAT32   "

        // --- Boot Code & Signature (422 bytes) ---
        uint8_t  bootCode[420];         // Machine code for bootloader (or zeroes if non-bootable)
        uint16_t bootSectorSignature;   // Must be 0xAA55 (bytes 0x55, 0xAA on disk)
    };

    struct __attribute__((packed)) Fat32DirEntry {
        char     name[8];            // Offset 0x00 (8B): Short filename, uppercase, space-padded (e.g., "KERNEL  ")
        char     ext[3];             // Offset 0x03 (3B): File extension, uppercase, space-padded (e.g., "BIN")
        uint8_t  attributes;         // Offset 0x0B (1B): Bitmask (0x01=ReadOnly, 0x02=Hidden, 0x04=System, 0x08=VolumeID, 0x10=Directory, 0x20=Archive, 0x0F=LFN)
        uint8_t  reserved;           // Offset 0x0C (1B): Reserved for Windows NT (case flags)
        uint8_t  createTimeTenths;   // Offset 0x0D (1B): Creation time in tenths of a second (0–199)
        uint16_t createTime;         // Offset 0x0E (2B): Creation time (Hours: 15-11, Mins: 10-5, Secs/2: 4-0)
        uint16_t createDate;         // Offset 0x10 (2B): Creation date (Year-1980: 15-9, Month: 8-5, Day: 4-0)
        uint16_t accessDate;         // Offset 0x12 (2B): Last access date
        uint16_t firstClusterHigh;   // Offset 0x14 (2B): High 16 bits of the entry's starting cluster
        uint16_t writeTime;          // Offset 0x16 (2B): Last modification time
        uint16_t writeDate;          // Offset 0x18 (2B): Last modification date
        uint16_t firstClusterLow;    // Offset 0x1A (2B): Low 16 bits of the entry's starting cluster
        uint32_t fileSize;           // Offset 0x1C (4B): File size in bytes (always 0 for directories!)
    };


    class Fat32System {
    private:
        alignas(16) uint32_t cachedFat[512/4];
        uint32_t cachedSector = 0;

        uint64_t partitionStartLba = 0;
        uint64_t fatStartLBA = 0;
        uint64_t dataStartLba = 0;
        uint32_t rootCluster = 0;
        uint8_t sectorsPerCluster = 0;


        inline uint64_t clusterToLba(uint32_t cluster) {
            return dataStartLba + (static_cast<uint64_t>(cluster - 2) * static_cast<uint64_t>(sectorsPerCluster));
        }

        uint32_t GetNextCluster(uint32_t cluster);

        
        public:
        ERRORS::Fat32InitResult initFat32();
        void PrintRoot(VBE::Display &mainDisplay);
        bool findEntryInDir(uint32_t dirCluster, const char* target83, Fat32DirEntry& outEntry);
        long long readFile(const Fat32DirEntry& entry, uint8_t* buffer);

        inline uint64_t getReqBufferSize(uint64_t filesize) {
            return ((filesize + 511) & ~511ULL) + 16*((filesize & 511ULL) == 0); // also includes a 16 byte buffer (kmalloc makes it 16 aligned anyway) for the last \0 character if needed
        }
        inline uint32_t root() {
            return rootCluster;
        } 
    };
}

#endif