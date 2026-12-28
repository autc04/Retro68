#ifndef NDIF_H
#define NDIF_H

#include <cstdint>
#include <string>

class ResourceFile;

// Decode an NDIF (Disk Copy 6) image into the raw contents of the volume.
// Throws std::runtime_error if the file is not an NDIF image, is damaged, or
// uses an unsupported compression type.
// A checksum mismatch is only reported as a warning on stderr.
std::string readNdif(const ResourceFile& file);

// Make a read-only NDIF image, optionally compressed with ADC. The result needs
// to be written in a format that supports resource forks.
// Throws std::runtime_error if the size of the volume is not supported.
ResourceFile writeNdif(const std::string& volume, bool compress);

// The checksum stored in the 'bcem' resource, calculated on the raw volume.
uint32_t ndifChecksum(const std::string& volume);

#endif // NDIF_H
