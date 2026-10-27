#ifndef REZ_CORE_OVERLOADS_H
#define REZ_CORE_OVERLOADS_H

// Builds one visitor from several lambdas: each variant alternative selects an
// overload, so a missing alternative is a compile error instead of a
// hand-written assertion. Keep the lambdas non-generic; a kind that genuinely
// wants a catch-all can pass a generic lambda last, because an exact match
// wins over it.
template<class... Fns>
struct overloads : Fns...
{
    using Fns::operator()...;
};

// C++20 deduces this for an aggregate, but the guide keeps the helper
// independent of that rule.
template<class... Fns>
overloads(Fns...) -> overloads<Fns...>;

#endif // REZ_CORE_OVERLOADS_H
