// todo: single class to implement all others
// has stuff like name, version, type, init(), probe(), remove(), etc.

#ifndef DRIVER_H
#define DRIVER_H

#include "types.hpp"

using namespace Kernel;

namespace Drivers {
    enum class DriverType {
        HostController, // PCI, xHCI, AHCI
        UsbClass,       // Mass Storage, HID
        Filesystem      // FAT32, Ext2
    };

    class Driver {
    public:
        virtual ~Driver() = default;

        virtual const char* name() const = 0;
        virtual DriverType type() const = 0;

        virtual bool init() = 0;
        virtual void shutdown() = 0;
    };
};

#endif