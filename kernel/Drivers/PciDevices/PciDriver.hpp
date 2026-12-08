#ifndef PCIDRIVER_H
#define PCIDRIVER_H

#include "Drivers/Driver.hpp"

using namespace Drivers;

struct PciDeviceInfo {
    uint8_t bus;
    uint8_t device;
    uint8_t function;
    uint8_t classCode;
    uint8_t subClass;
    uint8_t progIf;
    uint8_t headerType;
    uint8_t bist;
    uint16_t vendorId;
    uint16_t deviceId;
    uint32_t bar[6];
};

class PciDevice {
protected:
    PciDeviceInfo info;
public:
    explicit PciDevice(const PciDeviceInfo& devinfo) : info(devinfo) {}
    virtual ~PciDevice() = default;

    void enableBusMastering();
    uint32_t readConfig32(uint8_t offset);
    void writeConfig32(uint8_t offset, uint32_t value);
};



class PciDriver : public Driver {
private:
public:
    PciDriver* next = nullptr;

    DriverType type() const override { return DriverType::HostController };
    virtual const char* name() const = 0;

    // each .init() of PciDriver calls "register PciDriver", which adds it to the linked list in PciDriverManager (a direct-kernel-instantiated driver)

    virtual bool init() = 0;
    virtual void shutdown() = 0;

    virtual bool probe(const PciDeviceInfo& dev) = 0;   // pci driver implements this
    virtual PciDevice* mount(const PciDeviceInfo& dev) = 0; // sub classes implement this
};

// gets instantiated once by the kernel
class PciDriverManager : public Driver {
private:
    PciDriver *pciDrivers = nullptr;
public:
    DriverType type() const override { return DriverType::HostController; };
    const char* name() const override { return "PCI Driver Manager"; };

    bool init();
    void shutdown() override {} // no shutdown here, this driver acts as a single time manager that starts all the other pci drivers

    void registerDriver(PciDriver* driver);

    int scanAndBindAll();
    // mount creates a loop, looping over all busses and devices and everything, gets their codes, and calls probe() on each pciDriver in the linked list
    // the first probe() to return true, it calls mount on that pci device and continues the search.
};

#endif