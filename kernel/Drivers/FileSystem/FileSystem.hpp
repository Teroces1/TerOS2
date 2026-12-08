#ifndef FILESYSTEM_H
#define FILESYSTEM_H

#include "Drivers/Driver.hpp"

using namespace Driver;

class Filesystem {
protected:
    BlockDevice* device;

public:
    explicit Filesystem(BlockDevice* dev) : device(dev) {}
    virtual ~Filesystem() = default;

    virtual const char* fsType() const = 0;

    virtual bool fileExists(const char* path) = 0;
    virtual int64_t readFile(const char* path, void* buffer, size_t offset, size_t size) = 0;
    virtual int64_t writeFile(const char* path, const void* buffer, size_t offset, size_t size) = 0;
};


class FileSystemDriver : public Driver {
public:
    DriverType type() const override {
        return DriverType::Filesystem;
    }

    virtual bool probe(BlockDevice* dev) = 0;

    virtual Filesystem* mount(BlockDevice* dev) = 0;
}

#endif


namespace Kernel {
    // Called by SATA/USB drivers when a new physical drive is detected
    void register_block_device(BlockDevice* dev);
    void unregister_block_device(BlockDevice* dev);

    // Called by your FAT32 driver during kernel startup
    void register_filesystem_driver(FilesystemDriver* fs_driver);

    // VFS helpers for your shell or userspace syscalls
    Filesystem* get_mount(const char* mount_path); // e.g., "/mnt/usb0"
    int64_t vfs_read(const char* full_path, void* buf, size_t offset, size_t size);
    int64_t vfs_write(const char* full_path, const void* buf, size_t offset, size_t size);
}