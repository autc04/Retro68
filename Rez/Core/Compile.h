#ifndef REZ_CORE_COMPILE_H
#define REZ_CORE_COMPILE_H

#include <cstddef>
#include <functional>
#include <string>

#include "Core/Model.h"
#include "Diagnostic.h"

namespace rez
{

struct CompileResult
{
    bool ok = false;
    std::string data;
    std::string layout;               // human-readable dump, for diagnostics/tests
};

using DiagnosticSink = std::function<void(const Diagnostic&)>;

// Compile one typed resource body using the symbolic core. No fixed number of
// passes: the layout is instantiated once, sizes are forced lazily, and the
// bit stream is emitted in source order.
CompileResult compileResource(const Program& program,
                              const TypeDefinition& type,
                              DataId body,
                              const DiagnosticSink& sink,
                              std::size_t maxBytes = std::size_t(16) * 1024 * 1024);

} // namespace rez

#endif // REZ_CORE_COMPILE_H
