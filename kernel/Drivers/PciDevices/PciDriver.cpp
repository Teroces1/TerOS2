#include "Drivers/Driver.hpp"

constexpr uint16_t PCI_CONFIG_ADDRESS_PORT = 0xCF8;
constexpr uint16_t PCI_CONFIG_DATA_PORT = 0xCFC;

void PciDevice::enableBusMastering() {
    uint32_t addr = 0x80000000 | (info.bus << 16) | (info.device << 11) | (info.function << 8);
    outl(PCI_CONFIG_ADDRESS_PORT, addr | 0x04);
    uint16_t existingCmd = inw(PCI_CONFIG_DATA_PORT);

    existingCmd |= (1U << 1) | (1U << 2);

    outl(PCI_CONFIG_ADDRESS_PORT, addr | 0x04);
    outw(PCI_CONFIG_DATA_PORT, existingCmd);
}

uint32_t PciDevice::readConfig32(uint8_t offset) {
    uint32_t addr = 0x80000000 | (info.bus << 16) | (info.device << 11) | (info.function << 8);
    outl(PCI_CONFIG_ADDRESS_PORT, addr | offset);
    
    return inl(PCI_CONFIG_DATA_PORT);
}
void PciDevice::writeConfig32(uint8_t offset, uint32_t value) {
    uint32_t addr = 0x80000000 | (info.bus << 16) | (info.device << 11) | (info.function << 8);
    outl(PCI_CONFIG_ADDRESS_PORT, addr | offset);
    
    outl(PCI_CONFIG_DATA_PORT, value);
}


void PciDriverManager::registerDriver(PciDriver* driver) {
    driver->next = pciDrivers;
    pciDrivers = driver;
}

int PciDriverManager::scanAndBindAll() {
    int totalMounted = 0;   // just a stat, prob not gonna do anything with it
    for (int bus = 0; bus < 256; bus++) {
        for (int device = 0; device < 32; device++) {
            for (int function = 0; function < 8; function++) {

                // get device
                uint32_t addr = 0x80000000 | (bus << 16) | (device << 11) | (function << 8);
                
                outl(PCI_CONFIG_ADDRESS_PORT, addr | 0x00);
                uint32_t deviceid = inl(PCI_CONFIG_DATA_PORT);

                if ((deviceid & 0xFFFF) == 0xFFFF) {
                    if (function == 0) break;
                    continue;
                };   // no device


                outl(PCI_CONFIG_ADDRESS_PORT, addr | 0x08);
                uint32_t devicetype = inl(PCI_CONFIG_DATA_PORT);

                outl(PCI_CONFIG_ADDRESS_PORT, addr | 0x0C);
                uint32_t otherData = inl(PCI_CONFIG_DATA_PORT);
                uint8_t headerType = (otherData >> 16) & 0xFF;
                
                PciDeviceInfo info = {
                    .bus = bus,
                    .device = device,
                    .function = function,
                    .classCode = (devicetype >> 24) & 0xFF,
                    .subClass = (devicetype >> 16) & 0xFF,
                    .progIf = (devicetype >> 8) & 0xFF,
                    .headerType = headerType,
                    .bist = (otherData >> 24) & 0xFF;
                    .vendorId = deviceid & 0xFFFF,
                    .deviceId = (deviceid >> 16) & 0xFFFF
                };

                // Only read 6 BARs for standard endpoints (Header Type 0x00)
                if ((headerType & 0x7F) == 0x00) {
                    for (int i = 0; i < 6; i++) {
                        outl(PCI_CONFIG_ADDRESS_PORT, addr | (0x10 + 0x04 * i));
                        info.bar[i] = inl(PCI_CONFIG_DATA_PORT);
                    }
                }

                PciDriver *current = pciDrivers;
                
                while (current != nullptr) {
                    if (current->probe(info)) {
                        current->mount(info);

                        totalMounted++;
                        break;
                    }

                    current = current->next;
                }
            }
        }
    }

    return totalMounted;
}