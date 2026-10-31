#ifndef REZ_CORE_NAME_H
#define REZ_CORE_NAME_H

#include <algorithm>
#include <cstddef>
#include <string_view>

// Rez identifiers are ASCII case-insensitive, but their spelling is preserved
// for DeRez output. Comparisons fold ASCII letters only; every other byte is
// exact.

inline char foldNameChar(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool nameEqual(std::string_view a, std::string_view b)
{
    if(a.size() != b.size())
        return false;
    for(std::size_t i = 0; i < a.size(); ++i)
        if(foldNameChar(a[i]) != foldNameChar(b[i]))
            return false;
    return true;
}

// Ordering for identifier-keyed maps. Spellings that differ only in case
// compare equal, so the first spelling inserted stays the key.
struct NameLess
{
    bool operator()(std::string_view a, std::string_view b) const
    {
        return std::lexicographical_compare(
            a.begin(), a.end(), b.begin(), b.end(),
            [](char x, char y) { return foldNameChar(x) < foldNameChar(y); });
    }
};

#endif // REZ_CORE_NAME_H
