#include <exception>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "boost/program_options.hpp"

#include "Format.h"
#include "ResourceFile.h"

#include "Core/Decompile.h"
#include "Diagnostic.h"
#include "TypeSpec.h"
#include "RezLexer.h"
#include "RezParser.generated.hh"
#include "RezWorld.h"

namespace
{

bool parseTypeFiles(RezWorld& world,
                    const std::vector<std::string>& typeFiles,
                    const std::vector<std::string>& defines,
                    const std::vector<std::string>& includePaths)
{
    for(const std::string& filename : typeFiles)
    {
        try
        {
            RezLexer lexer(world, filename, RezLexer::Mode::DeRez);

            for(const std::string& define : defines)
                lexer.addDefine(define);
            for(const std::string& includePath : includePaths)
                lexer.addIncludePath(includePath);

            RezParser parser(lexer, world);
            parser.parse();
        }
        catch(...)
        {
            world.problem(Diagnostic(Diagnostic::fatalError,
                                     "unknown error while reading type file "
                                         + filename,
                                     yy::location()));
        }
    }

    return !world.hadErrors;
}

const TypeDefinition* findTypeDefinition(const Program& program,
                                         const Resource& resource)
{
    auto it = program.types.find(TypeSpec(resource.getType(), resource.getID()));
    if(it == program.types.end())
        it = program.types.find(TypeSpec(resource.getType()));
    return it == program.types.end() ? nullptr : &it->second;
}

} // namespace

int main(int argc, const char *argv[])
{
    namespace po = boost::program_options;

    bool help = false;
    bool verbose = false;
    bool debugComments = false;
    bool forceByteAlignment = false;
    std::string output;
    std::vector<std::string> inputs;
    std::vector<std::string> defines, includePaths;

    po::options_description visible("Usage: DeRez [options] resource-file [type-file...]");
    visible.add_options()
        ("help,h", po::bool_switch(&help), "show this help message")
        ("output,o", po::value(&output), "write to a file instead of standard output")
        ("include,I", po::value(&includePaths), "add include file path")
        ("define,D", po::value(&defines), "predefine preprocessor symbol")
        ("verbose,v", po::bool_switch(&verbose), "verbose type-file parsing")
        ("debug-comments,d", po::bool_switch(&debugComments),
         "embed the reason for a data fallback, and the failed decode, as Rez "
         "comments next to the output")
        ("force-byte-alignment", po::bool_switch(&forceByteAlignment),
         "assume schemas end exactly at the resource end instead of adding an "
         "implicit trailing align byte")
        ;

    po::options_description hidden;
    hidden.add_options()
        ("input", po::value(&inputs), "resource file followed by type files")
        ;

    po::options_description all;
    all.add(visible).add(hidden);

    po::positional_options_description positional;
    positional.add("input", -1);

    po::variables_map options;
    try
    {
        po::store(po::command_line_parser(argc, argv)
                    .options(all)
                    .positional(positional)
                    .run(), options);
        po::notify(options);
    }
    catch(po::error& e)
    {
        std::cerr << "DeRez: " << e.what() << "\n\n" << visible << std::endl;
        return 1;
    }

    if(help)
    {
        std::cout << visible << std::endl;
        return 0;
    }

    if(inputs.empty())
    {
        std::cerr << "DeRez: no input file\n\n" << visible << std::endl;
        return 1;
    }

    const std::string input = inputs.front();
    const std::vector<std::string> typeFiles(inputs.begin() + 1, inputs.end());

    RezWorld typeWorld;
    typeWorld.typesOnly = true;
    typeWorld.verboseFlag = verbose;

    if(!typeFiles.empty())
    {
        if(!parseTypeFiles(typeWorld, typeFiles, defines, includePaths))
            return 1;

        if(verbose)
        {
            std::cerr << "DeRez: read "
                      << typeWorld.getProgram().types.size()
                      << " type definition(s)\n";
        }
    }

    ResourceFile file;
    if(!file.read(input))
    {
        std::cerr << "DeRez: could not read resource file " << input << "\n";
        return 1;
    }

    std::ofstream outFile;
    std::ostream* out = &std::cout;
    if(!output.empty())
    {
        outFile.open(output);
        if(!outFile)
        {
            std::cerr << "DeRez: could not open output file " << output << "\n";
            return 1;
        }
        out = &outFile;
    }

    std::size_t written = 0;
    for(const auto& entry : file.resources.resources)
    {
        const Resource& resource = entry.second;
        bool typed = false;

        if(!typeFiles.empty())
        {
            const TypeDefinition* definition =
                findTypeDefinition(typeWorld.getProgram(), resource);
            if(definition)
            {
                DecodeResult decoded = decodeResource(
                    typeWorld.getProgram(), *definition, resource.getData(),
                    forceByteAlignment);
                if(decoded.ok)
                {
                    try
                    {
                        *out << formatTypedResource(typeWorld.getProgram(),
                                                    *definition,
                                                    decoded.body, resource);
                        typed = true;
                    }
                    catch(const std::exception& e)
                    {
                        if(verbose)
                            std::cerr << "DeRez: "
                                      << formatTypeCode(resource.getType())
                                      << " (" << resource.getID() << "): "
                                      << e.what() << "; using data\n";
                        if(debugComments)
                            *out << formatCommentBlock(
                                "DeRez: " + std::string(e.what())
                                + "; using data");
                    }
                }
                else
                {
                    if(verbose)
                    {
                        std::cerr << "DeRez: "
                                  << formatTypeCode(resource.getType())
                                  << " (" << resource.getID() << "): ";
                        const std::string location =
                            formatLocation(decoded.location);
                        if(!location.empty())
                            std::cerr << location << ": ";
                        std::cerr << decoded.error << "; using data\n";
                    }
                    if(debugComments)
                        *out << formatDecodeComments(typeWorld.getProgram(),
                                                     *definition, resource,
                                                     decoded);
                }
            }
            else
            {
                if(verbose)
                    std::cerr << "DeRez: " << formatTypeCode(resource.getType())
                              << " (" << resource.getID()
                              << "): no type definition; using data\n";
                if(debugComments)
                    *out << formatCommentBlock(
                        "DeRez: no type definition for "
                        + formatTypeCode(resource.getType()) + " ("
                        + std::to_string(resource.getID())
                        + "); using data");
            }
        }

        if(!typed)
            *out << formatDataResource(resource);
        ++written;
    }

    if(verbose)
        std::cerr << "DeRez: wrote " << written << " resource(s)\n";

    return 0;
}
