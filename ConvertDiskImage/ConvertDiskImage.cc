#include "Ndif.h"

#include <ResourceFile.h>

#include <boost/program_options.hpp>

#include <cerrno>
#include <cstring>
#include <exception>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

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

// ResourceFile can't be used for this: for a .dsk file, it would create a new
// volume containing the data as a file.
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

// Every reader returns the raw contents of the volume, and every writer takes them.
static const std::map<string, std::function<string (const string& path)>> readers {
    {"ndif", readNdifFile}
};
static const std::map<string, std::function<void (const string& path, const string& volume)>> writers {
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
    catch(const std::exception& e)
    {
        std::cerr << "ERROR: " << currentFile << ": " << e.what() << std::endl;
        return 1;
    }

    return 0;
}
