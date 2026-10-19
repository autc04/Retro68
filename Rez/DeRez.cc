#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#include "boost/program_options.hpp"

#include "ResType.h"
#include "ResourceFile.h"
#include "ResourceFork.h"

#include "Diagnostic.h"
#include "RezLexer.h"
#include "RezParser.generated.hh"
#include "RezWorld.h"

namespace
{

void printType(std::ostream& out, ResType type)
{
    unsigned int value = static_cast<unsigned int>(static_cast<int>(type));
    unsigned char bytes[4] = {
        static_cast<unsigned char>(value >> 24),
        static_cast<unsigned char>(value >> 16),
        static_cast<unsigned char>(value >> 8),
        static_cast<unsigned char>(value)
    };

    bool printable = true;
    for(unsigned char c : bytes)
        if(c < 0x20 || c > 0x7E || c == '\'' || c == '\\')
            printable = false;

    if(printable)
    {
        out << '\'' << static_cast<char>(bytes[0]) << static_cast<char>(bytes[1])
            << static_cast<char>(bytes[2]) << static_cast<char>(bytes[3]) << '\'';
    }
    else
    {
        std::ios::fmtflags flags = out.flags();
        char fill = out.fill();
        out << "0x" << std::hex << std::uppercase
            << std::setw(8) << std::setfill('0') << value;
        out.flags(flags);
        out.fill(fill);
    }
}

void printStringLiteral(std::ostream& out, const std::string& str)
{
    out << '"';
    for(unsigned char c : str)
    {
        switch(c)
        {
            case '\r': out << "\\r"; break;
            case '\n': out << "\\n"; break;
            case '\t': out << "\\t"; break;
            case '"':  out << "\\\""; break;
            case '\\': out << "\\0x5C"; break;
            default:
                if(c >= 0x20 && c <= 0x7E)
                {
                    out << static_cast<char>(c);
                }
                else
                {
                    std::ios::fmtflags flags = out.flags();
                    char fill = out.fill();
                    out << "\\0x" << std::hex << std::uppercase
                        << std::setw(2) << std::setfill('0') << static_cast<unsigned int>(c);
                    out.flags(flags);
                    out.fill(fill);
                }
                break;
        }
    }
    out << '"';
}

void printData(std::ostream& out, const std::string& data)
{
    if(data.empty())
    {
        out << "{\n};\n";
        return;
    }

    out << "{\n    $\"";
    for(std::size_t i = 0; i < data.size(); ++i)
    {
        if(i > 0 && i % 16 == 0)
            out << "\"\n    $\"";
        else if(i > 0 && i % 2 == 0)
            out << ' ';

        std::ios::fmtflags flags = out.flags();
        char fill = out.fill();
        out << std::hex << std::uppercase
            << std::setw(2) << std::setfill('0')
            << static_cast<unsigned int>(static_cast<unsigned char>(data[i]));
        out.flags(flags);
        out.fill(fill);
    }
    out << "\"\n};\n";
}

void printResource(std::ostream& out, const Resource& resource)
{
    out << "data ";
    printType(out, resource.getType());
    out << " (" << resource.getID();

    if(!resource.getName().empty())
    {
        out << ", ";
        printStringLiteral(out, resource.getName());
    }

    struct AttributeName
    {
        int bit;
        const char *name;
    };
    static const AttributeName attributeNames[] = {
        { 0x40, "sysheap" },
        { 0x20, "purgeable" },
        { 0x10, "locked" },
        { 0x08, "protected" },
        { 0x04, "preload" },
        { 0x02, "changed" },
    };

    int attr = resource.getAttr() & 0xFF;
    int namedBits = 0;
    for(const AttributeName& attribute : attributeNames)
    {
        if(attr & attribute.bit)
        {
            out << ", " << attribute.name;
            namedBits |= attribute.bit;
        }
    }

    int remaining = attr & ~namedBits & 0xFF;
    if(remaining != 0)
    {
        std::ios::fmtflags flags = out.flags();
        char fill = out.fill();
        out << ", 0x" << std::hex << std::uppercase
            << std::setw(2) << std::setfill('0') << remaining;
        out.flags(flags);
        out.fill(fill);
    }

    out << ") ";
    printData(out, resource.getData());
    out << "\n";
}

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

} // namespace

int main(int argc, const char *argv[])
{
    namespace po = boost::program_options;

    bool help = false;
    bool verbose = false;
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
        printResource(*out, entry.second);
        ++written;
    }

    if(verbose)
        std::cerr << "DeRez: wrote " << written << " resource(s)\n";

    return 0;
}
