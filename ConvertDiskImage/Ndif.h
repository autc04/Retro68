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

// The checksum stored in the 'bcem' resource, calculated on the raw volume.
uint32_t ndifChecksum(const std::string& volume);

#endif // NDIF_H
