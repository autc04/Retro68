#ifndef DISKCOPY42_H
#define DISKCOPY42_H

#include <cstdint>
#include <string>

// Convert between the data fork of a Disk Copy 4.2 image and the raw contents
// of the volume. Both throw std::runtime_error if that is not possible.
// A checksum mismatch is only reported as a warning on stderr.
std::string readDiskCopy42(const std::string& image);
std::string writeDiskCopy42(const std::string& volume);

uint32_t diskCopy42Checksum(const std::string& data);

#endif // DISKCOPY42_H
