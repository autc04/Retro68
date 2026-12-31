#include "Test.h"
#include <locale>
#include <sstream>

/*
 The C++ library's facet ids (std::ctype<char>::id, std::num_put<char>::id, ...)
 are weak zero-initialized objects. If the linker gives them no storage of
 their own, the construction of the classic locale's caches overwrites them,
 and the first stream crashes or finds no facets.
 */

int main()
{
    std::ostringstream out;
    out << 42;
    if (out.str() == "42" && std::has_facet<std::ctype<char> >(std::locale::classic()))
        TestLog("OK");
    else
        TestLog("NO");
}
