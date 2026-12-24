#include "DiskCopy42.h"
#include "Ndif.h"
#include "Volume.h"

#include <ResourceFile.h>

#include <boost/filesystem.hpp>
#include <boost/program_options.hpp>

#include <cerrno>
#include <cstring>
#include <exception>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>

namespace fs = boost::filesystem;
namespace po = boost::program_options;
using std::string;

static po::options_description desc("Options");

static const char kInvalidMacFile[] =
    "not a valid MacBinary or AppleSingle file, or an unsupported file type";
static const char kWriteError[] =
    "couldn't write the whole file, the disk may be full";

// To be used right after opening a file failed.
static std::runtime_error openError(const string& purpose)
{
    return std::runtime_error("couldn't open file for " + purpose + ": " + std::strerror(errno));
}

// ResourceFile doesn't report why a file can't be opened, so try it first.
static void checkReadable(const string& path)
{
    if(!std::ifstream(path, std::ios::binary))
        throw openError("reading");
}

// The plain contents of a file on the host. ResourceFile can't be used for
// this: it can't read .dsk files, and when writing one, it would create a new
// volume containing the data as a file.
static string readPlainFile(const string& path)
{
    std::ifstream in(path, std::ios::binary);
    if(!in)
        throw openError("reading");
    string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if(in.bad() || fs::is_directory(path))
        throw std::runtime_error("couldn't read file");
    if(data.empty())
        throw std::runtime_error("the file is empty");
    return data;
}

static void writePlainFile(const string& path, const string& data)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if(!out)
        throw openError("writing");
    out.write(data.data(), data.size());
    out.close();
    if(!out)
        throw std::runtime_error(kWriteError);
}

static string readNdifFile(const string& path)
{
    checkReadable(path);
    ResourceFile file;
    if(!file.read(path))
        throw std::runtime_error(kInvalidMacFile);
    return readNdif(file);
}

static string readDiskCopy42File(const string& path)
{
    // Everything is in the data fork, so a file without a resource fork is
    // fine, whatever its extension.
    checkReadable(path);
    ResourceFile file;
    if(file.read(path))
        return readDiskCopy42(file.data);
    if(ResourceFile::isSingleFork(file.getFormat()))
        throw std::runtime_error(kInvalidMacFile);
    return readDiskCopy42(readPlainFile(path));
}

static bool isMacBinary(const string& path)
{
    return fs::path(path).extension() == ".bin";
}

// The name of the file on the Mac is the name of the output without .bin.
static void writeMacBinary(const string& path, ResourceFile& file)
{
    size_t nameLength = fs::path(path).stem().string().size();
    if(nameLength > 63)
        throw std::runtime_error("the file name is too long for MacBinary: "
            + std::to_string(nameLength) + " bytes without .bin, but the limit is 63");
    // ResourceFile doesn't report why a file can't be opened, so try it first.
    if(!std::ofstream(path, std::ios::binary | std::ios::trunc))
        throw openError("writing");
    if(!file.write(path, ResourceFile::Format::macbin))
        throw std::runtime_error(kWriteError);
}

static void writeNdifImage(const string& path, const string& volume, bool compress)
{
    if(!isMacBinary(path))
        throw std::runtime_error("the name of an NDIF output file must end in .bin "
            "(MacBinary), to keep its resource fork");
    ResourceFile file = writeNdif(volume, compress);
    writeMacBinary(path, file);
}

static void writeNdifFile(const string& path, const string& volume)
{
    writeNdifImage(path, volume, false);
}

static void writeNdifCompressedFile(const string& path, const string& volume)
{
    writeNdifImage(path, volume, true);
}

static void writeDiskCopy42File(const string& path, const string& volume)
{
    string image = writeDiskCopy42(volume);

    if(!isMacBinary(path))
    {
        writePlainFile(path, image);
        return;
    }

    // Disk Copy only opens files with the right type and creator.
    ResourceFile file;
    file.type = "dImg";
    file.creator = "dCpy";
    file.data = image;
    writeMacBinary(path, file);
}

// Every reader returns the raw contents of the volume, and every writer takes them.
static const std::map<string, std::function<string (const string& path)>> readers {
    {"diskcopy42", readDiskCopy42File},
    {"ndif", readNdifFile},
    {"ndifcompressed", readNdifFile},   // the same, ndif reads both kinds
    {"plainvolume", readPlainFile}
};
static const std::map<string, std::function<void (const string& path, const string& volume)>> writers {
    {"diskcopy42", writeDiskCopy42File},
    {"ndif", writeNdifFile},
    {"ndifcompressed", writeNdifCompressedFile},
    {"plainvolume", writePlainFile}
};

static void usage()
{
    std::cerr << "Usage: ConvertDiskImage [options] input output\n";
    std::cerr << desc << std::endl;
    std::cerr << "Available input formats are:\n";
    for(auto& p : readers)
        std::cerr << "    " << p.first << std::endl;
    std::cerr << "Available output formats are:\n";
    for(auto& p : writers)
        std::cerr << "    " << p.first << std::endl;
    std::cerr << "A diskcopy42 output file ending in .bin is written as MacBinary.\n"
        "An ndif or ndifcompressed output file needs to end in .bin.\n";
}

int main(int argc, char* argv[])
{
    string from, to, input, output;

    desc.add_options()
        ("help,h", "show this help message")
        ("from", po::value<string>(&from)->default_value("ndif"), "input format")
        ("to", po::value<string>(&to)->default_value("plainvolume"), "output format")
    ;
    po::options_description hidden, alldesc;
    hidden.add_options()
        ("input", po::value<string>(&input), "input file")
        ("output", po::value<string>(&output), "output file")
    ;
    alldesc.add(desc).add(hidden);

    try
    {
        po::variables_map options;
        po::store(po::command_line_parser(argc, argv)
                .options(alldesc)
                .positional(po::positional_options_description()
                    .add("input", 1).add("output", 1))
                .run(), options);
        po::notify(options);

        if(options.count("help"))
        {
            usage();
            return 0;
        }
    }
    catch(const po::error& e)
    {
        std::cerr << "ERROR: " << e.what() << std::endl << std::endl;
        usage();
        return 1;
    }

    if(input.empty() || output.empty())
    {
        usage();
        return 1;
    }

    auto reader = readers.find(from);
    if(reader == readers.end())
    {
        std::cerr << "ERROR: unknown input format " << from << std::endl << std::endl;
        usage();
        return 1;
    }
    auto writer = writers.find(to);
    if(writer == writers.end())
    {
        std::cerr << "ERROR: unknown output format " << to << std::endl << std::endl;
        usage();
        return 1;
    }

    string currentFile = input;
    try
    {
        // The output file is only touched once the input has been decoded.
        string volume = reader->second(input);
        currentFile = output;
        writer->second(output, volume);
        std::cout << "Converted " << volume.size() << " bytes." << std::endl;
    }
    catch(const VolumeError& e)
    {
        // This is only noticed when writing, but the problem is the input.
        std::cerr << "ERROR: " << input << ": " << e.what() << std::endl;
        return 1;
    }
    catch(const std::exception& e)
    {
        std::cerr << "ERROR: " << currentFile << ": " << e.what() << std::endl;
        return 1;
    }

    return 0;
}
