#ifndef ADC_H
#define ADC_H

#include <cstddef>
#include <string>

// ADC (Apple Data Compression), as used in NDIF images.

std::string compressADC(const std::string& in);

// Throws std::runtime_error if the data is invalid, or if there are more than
// outSize bytes. If there are fewer, that is up to the caller to check.
std::string decompressADC(const std::string& in, size_t outSize);

#endif // ADC_H
