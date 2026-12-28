#ifndef VOLUME_H
#define VOLUME_H

#include <cstddef>
#include <stdexcept>
#include <string>

// Thrown if a volume can't be stored in the requested image format.
class VolumeError : public std::runtime_error
{
    using std::runtime_error::runtime_error;
};

// Whether this is the raw contents of an HFS or MFS volume.
bool isMacVolume(const std::string& volume);

// The first sector after the volume's header and bitmap. For HFS and MFS only.
size_t firstAllocationBlock(const std::string& volume);

// The name of an HFS or MFS volume, given its raw contents.
// If it can't be found, this is "Untitled".
std::string volumeName(const std::string& volume);

#endif // VOLUME_H
