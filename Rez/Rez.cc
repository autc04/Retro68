#include <iostream>
#include "boost/program_options.hpp"
#include "boost/filesystem.hpp"
#include "boost/filesystem/fstream.hpp"

#include "RezParser.generated.hh"
#include "RezLexer.h"
#include "RezWorld.h"

#include "ResourceFork.h"
#include "BinaryIO.h"
#include "ResourceFile.h"
#include "Diagnostic.h"

namespace po = boost::program_options;
namespace fs = boost::filesystem;

static po::options_description desc;

static void usage()
{
    std::cerr << "Usage: " << "Rez [options] input-file\n";
    std::cerr << desc << std::endl;
}

static void CopyBinaryResources(RezWorld& world, const std::string& fn)
{
    ResourceFile copyRsrc;
    if(!copyRsrc.read(fn))
    {
        world.problem(Diagnostic(Diagnostic::error, "Could not read binary resource file " + fn, yy::location()));
    }
    else if(world.verboseFlag)
    {
        std::cerr << "Read " << copyRsrc.resources.countResources() << " resources from " << fn << "\n";
    }

    world.getResources().addResources(copyRsrc.resources);
}

int main(int argc, const char *argv[])
{
    bool help = false, append = false, debug = false;
    std::string outputFile, typeCode, creatorCode, dataFileName;
    std::size_t maxResourceSize = 0;
    std::vector<std::string> defines, includePaths, copyFiles, ccFiles, inputFiles;

    desc.add_options()
        ("help,h", po::bool_switch(&help), "show this help message")
        ("output,o", po::value(&outputFile)->default_value("rez.output.rsrc"), "output file")
        ("append,a", po::bool_switch(&append), "append to existing output file")
        ("type,t", po::value(&typeCode)->default_value("rsrc"), "output file finder type code")
        ("creator,c", po::value(&creatorCode)->default_value("RSED"), "output file finder creator code")
        ("define,D", po::value(&defines), "predefine preprocessor symbol")
        ("include,I", po::value(&includePaths), "add include file path")
        ("copy", po::value(&copyFiles), "copy resources from other resource file")
        ("cc", po::value(&ccFiles), "also write output to another file")
        ("debug,d", po::bool_switch(&debug), "debug logging")
        ("max-resource-size", po::value(&maxResourceSize)->default_value(std::size_t(16) * 1024 * 1024),
            "maximum resource size in bytes")
        ("data", po::value(&dataFileName), "copy data fork from another file")
    ;
    po::options_description hidden, alldesc;
    hidden.add_options()
        ("input", po::value(&inputFiles), "input file" )
    ;
    alldesc.add(desc).add(hidden);

    po::variables_map options;
    try
    {
        auto parsed = po::command_line_parser(argc, argv)
                .options(alldesc)
                .positional(po::positional_options_description().add("input", -1))
                .style(po::command_line_style::default_style)
                .run();

        po::store(parsed, options);
    }
    catch(po::error& e)
    {
        std::cerr << "ERROR: " << e.what() << std::endl << std::endl;
        usage();
        return 1;
    }

    po::notify(options);

    if(help || (inputFiles.empty() && copyFiles.empty()))
    {
        usage();
        return 0;
    }

    RezWorld world;
    world.maxResourceSize = maxResourceSize;

    if(debug)
        world.verboseFlag = true;

    ResourceFile rsrcFile;

    if(append)
    {
        rsrcFile.read(outputFile);

        world.getResources().addResources(rsrcFile.resources);
    }

    if(!dataFileName.empty())
    {
        ResourceFile dataFile;
        if(!dataFile.read(dataFileName))
            world.problem(Diagnostic(Diagnostic::error, "Could not read dataresource file " + dataFileName, yy::location()));
        rsrcFile.data = dataFile.data;
    }

    for(const std::string& fn : copyFiles)
        CopyBinaryResources(world, fn);

    for(const std::string& fn : inputFiles)
    {
        fs::path path(fn);
        if(path.extension() == ".rsrc" || path.extension() == ".bin")
        {
            CopyBinaryResources(world, fn);
        }
        else
        {
            try
            {
                RezLexer lexer(world, fn);

                for(const std::string& define : defines)
                    lexer.addDefine(define);
                for(const std::string& includePath : includePaths)
                    lexer.addIncludePath(includePath);

                if(const char *path = getenv("REZ_INCLUDE_PATH"))
                {
                    while(const char* end = strchr(path, ':'))
                    {
                        if(end != path)
                            lexer.addIncludePath(std::string(path, end));
                        path = end + 1;
                    }
                    if(*path)
                        lexer.addIncludePath(path);
                }

                if(world.verboseFlag)
                {
                    std::cerr << "Compiling " << fn << "...\n";
                }

                RezParser parser(lexer, world);
                parser.parse();
            }
            catch(...)
            {
                world.problem(Diagnostic(Diagnostic::fatalError,"unknown error",yy::location(&fn)));
            }
        }
    }

    if(world.hadErrors)
        return 1;

    rsrcFile.resources = world.getResources();
    rsrcFile.creator = creatorCode;
    rsrcFile.type = typeCode;

    if(world.verboseFlag)
    {
        std::cerr << "Writing " << rsrcFile.resources.countResources() << " resources.\n";
    }
    rsrcFile.write(outputFile);

    for(const std::string& ccFile : ccFiles)
    {
        rsrcFile.write(ccFile);
    }

    return 0;
}
